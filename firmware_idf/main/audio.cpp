// INMP441 microphone on the native I2S driver: same clocks, same filter, same chunks as the Arduino version.
//
// Differences on purpose: if the driver fails, the task waits and tries again instead of spinning (a spinning
// high-priority task would freeze the keychain).
#include "audio.h"

#include "config.h"
#include "mic_filter.h"
#include "net.h"
#include "power.h"
#include "supervisor.h"

#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
constexpr int kFrames = 256;                 // 16 ms at 16 kHz

i2s_chan_handle_t rx = nullptr;
volatile bool gActive = false, gPaused = false;
volatile uint32_t gSamples = 0, gDrops = 0;
volatile uint8_t gLevel = 0;
volatile bool gHalt = false, gHalted = false;
bool gStarted = false;

void closeMic() {
  if (!rx) return;
  i2s_channel_disable(rx);
  i2s_del_channel(rx);
  rx = nullptr;
}

bool openMic() {
  i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  channel.dma_desc_num = 8;                  // 8 x 256 frames = 128 ms of slack
  channel.dma_frame_num = kFrames;
  esp_err_t e = i2s_new_channel(&channel, nullptr, &rx);
  if (e == ESP_OK) {
    i2s_std_config_t c = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),        // MCLK = 256 x 16 kHz, BCLK = 1.024 MHz
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED,
                     .bclk = (gpio_num_t)PIN_I2S_SCK,
                     .ws = (gpio_num_t)PIN_I2S_WS,
                     .dout = I2S_GPIO_UNUSED,
                     .din = (gpio_num_t)PIN_I2S_SD,
                     .invert_flags = {}},
    };
    c.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;                      // L/R pin -> GND
    e = i2s_channel_init_std_mode(rx, &c);
    if (e == ESP_OK) e = i2s_channel_enable(rx);
  }
  if (e == ESP_OK) return true;
  Serial.printf("[mic] did not start: %s\n", esp_err_to_name(e));
  if (rx) i2s_del_channel(rx);
  rx = nullptr;
  return false;
}

void micTask(void*) {
  static int32_t raw[kFrames];
  static int16_t pcm[kFrames];
  MicFilter filter;
  int failures = 0;
  Supervisor::watchThisTask();
  for (;;) {
    Supervisor::feedThisTask();
    if (gHalt) {
      closeMic();
      Supervisor::releaseThisTask();
      gHalted = true;
      for (;;) vTaskDelay(portMAX_DELAY);
    }
    size_t bytes = 0;
    if (rx) i2s_channel_read(rx, raw, sizeof(raw), &bytes, 100);
    if (!bytes) {                                                  // never expected: the clock always runs
      gLevel = 0;
      vTaskDelay(pdMS_TO_TICKS(20));
      if (++failures >= 25) {                                      // silent for seconds: start the driver again
        failures = 0;
        closeMic();
        openMic();
      }
      continue;
    }
    failures = 0;
    int n = bytes / 4;
    uint8_t level = MicFilter::level(filter.run(raw, pcm, n, MIC_SHIFT));
    gLevel = level > gLevel ? level : (gLevel > 3 ? gLevel - 3 : 0);   // fast attack, slow release

    if (gActive && !gPaused) {
      if (Net::sendAudio(pcm, n)) gSamples = gSamples + n;
      else gDrops = gDrops + 1;
    }
  }
}
}  // namespace

namespace Audio {

void begin() {
  openMic();
  gStarted = xTaskCreate(micTask, "mic", 4096, nullptr, 5, nullptr) == pdPASS;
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
  for (uint32_t t0 = millis(); gStarted && !gHalted && millis() - t0 < 400;) delay(5);   // the task wakes within 100 ms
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
