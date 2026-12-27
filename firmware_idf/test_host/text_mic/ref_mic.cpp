#include "ref_mic.h"

#include ORIGINAL_AUDIO_CPP                        // with its own config.h, net.h and audio.h beside it

namespace {
struct Enough {};                                  // thrown to leave the task's endless loop
const void* nextRead = nullptr;
size_t nextBytes = 0;
int16_t* sentTo = nullptr;
int sentCount = 0;
}

esp_err_t i2s_read(i2s_port_t, void* to, size_t size, size_t* got, uint32_t) {
  if (!nextRead || nextBytes > size) throw Enough();
  memcpy(to, nextRead, nextBytes);
  *got = nextBytes;
  nextRead = nullptr;
  return ESP_OK;
}

bool Net::sendAudio(const int16_t* pcm, size_t samples) {
  memcpy(sentTo, pcm, samples * sizeof(*pcm));
  sentCount = samples;
  return true;
}

uint32_t millis() { return 0; }
void delay(uint32_t) {}
void pinMode(int, int) {}
void digitalWrite(int, int) {}

namespace OldMic {
const int kShift = MIC_SHIFT;
void start() { Audio::start(); }
int feed(const void* raw, size_t bytes, int16_t* pcm) {
  nextRead = raw;
  nextBytes = bytes;
  sentTo = pcm;
  sentCount = -1;
  try { micTask(nullptr); } catch (Enough&) {}
  return sentCount;
}
uint8_t level() { return Audio::level(); }
uint8_t toLevel(int32_t peak) { return ::toLevel(peak); }
}
