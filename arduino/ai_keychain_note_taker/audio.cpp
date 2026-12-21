#include "audio.h"

#include <driver/i2s.h>
#include "config.h"
#include "net.h"

namespace {
constexpr i2s_port_t kPort = I2S_NUM_0;
constexpr int kFrames = 256;                 // 16 ms at 16 kHz

volatile bool gActive = false;
volatile bool gPaused = false;
volatile uint32_t gSamples = 0;
volatile uint8_t gLevel = 0;
volatile uint32_t gDrops = 0;
volatile bool gHalt = false, gHalted = false;


int32_t gPrevIn = 0, gPrevOut = 0;           // DC-blocking filter state

uint8_t toLevel(int32_t peak) {
  // ~-60 dBFS .. -6 dBFS mapped to 0..100 using integer log2 steps
  if (peak < 32) return 0;
  int bits = 31 - __builtin_clz((uint32_t)peak);   // 5..15
  int frac = (peak >> (bits - 3)) & 7;              // 3 extra bits of resolution
  int v = ((bits - 5) * 8 + frac) * 100 / 80;
  return v > 100 ? 100 : (uint8_t)v;
}

void micTask(void*) {
  static int32_t raw[kFrames];
  static int16_t pcm[kFrames];
  for (;;) {
    if (gHalt) { gHalted = true; vTaskDelay(portMAX_DELAY); continue; }
    size_t bytes = 0;
    if (i2s_read(kPort, raw, sizeof(raw), &bytes, pdMS_TO_TICKS(100)) != ESP_OK || bytes == 0) continue;
    int n = bytes / 4;
    int32_t peak = 0;
    for (int i = 0; i < n; i++) {
      int32_t x = raw[i] >> 8;                          // 24-bit signed sample
      int32_t y = x - gPrevIn + ((gPrevOut * 255) >> 8);  // DC blocker, pole ~0.996
      gPrevIn = x;
      gPrevOut = y;
      int32_t s = y >> MIC_SHIFT;
      if (s > 32767) s = 32767;
      if (s < -32768) s = -32768;
      pcm[i] = (int16_t)s;
      int32_t a = s < 0 ? -s : s;
      if (a > peak) peak = a;
    }
    uint8_t lv = toLevel(peak);
    gLevel = lv > gLevel ? lv : (gLevel > 3 ? gLevel - 3 : 0);   // fast attack, slow release

    if (gActive && !gPaused) {
      if (Net::sendAudio(pcm, n)) gSamples += n;
      else gDrops++;
    }
  }
}
}  // namespace

namespace Audio {

void begin() {
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX);
  cfg.sample_rate = SAMPLE_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  // Same format/clock setup the previous firmware proved on this exact mic.
  cfg.communication_format = (i2s_comm_format_t)(I2S_COMM_FORMAT_I2S | I2S_COMM_FORMAT_I2S_MSB);
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 8;                     // 8 x 256 frames = 128 ms of slack
  cfg.dma_buf_len = kFrames;
  cfg.use_apll = false;

  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = PIN_I2S_SCK;
  pins.ws_io_num = PIN_I2S_WS;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = PIN_I2S_SD;

  i2s_driver_install(kPort, &cfg, 0, nullptr);
  i2s_set_pin(kPort, &pins);
  i2s_set_clk(kPort, SAMPLE_RATE, I2S_BITS_PER_SAMPLE_32BIT, I2S_CHANNEL_MONO);
  xTaskCreate(micTask, "mic", 4096, nullptr, 5, nullptr);
}

void start() {
  gSamples = 0;
  gPaused = false;
  gActive = true;
}
void stop() { gActive = false; gPaused = false; }

void shutdown() {
  gActive = false;
  gHalt = true;
  uint32_t t0 = millis();
  while (!gHalted && millis() - t0 < 400) delay(5);   // the task wakes from i2s_read within 100 ms
  i2s_driver_uninstall(kPort);
  pinMode(PIN_I2S_SCK, OUTPUT);
  digitalWrite(PIN_I2S_SCK, LOW);                     // no clock -> INMP441 sleep mode
  pinMode(PIN_I2S_WS, OUTPUT);
  digitalWrite(PIN_I2S_WS, LOW);
}
void setPaused(bool p) { gPaused = p; }
bool active() { return gActive; }
bool paused() { return gPaused; }
uint32_t streamedMs() { return gSamples / (SAMPLE_RATE / 1000); }
uint8_t level() { return gLevel; }
uint32_t drops() { return gDrops; }

}  // namespace Audio
