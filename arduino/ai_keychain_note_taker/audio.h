// INMP441 microphone over I2S, read continuously by its own FreeRTOS task.
//
// The old firmware read 256 samples every 20 ms (12.8k samples/s) from a
// 16 kHz stream, silently dropping ~20% of the audio — that is why speech
// recognition returned garbled words. This task drains the DMA continuously,
// removes the DC offset, applies gain and forwards 16 ms chunks to the
// network queue.
#pragma once
#include <Arduino.h>

namespace Audio {
void shutdown();                 // power off: stop the mic task and the I2S clock (mic sleeps)
void begin();
void start();            // begin streaming a new utterance
void stop();             // stop streaming
void setPaused(bool p);
bool active();
bool paused();
uint32_t streamedMs();   // audio actually sent for the current utterance
uint8_t level();         // 0..100 live loudness (decays), for the UI meter
uint32_t drops();        // chunks dropped because the network queue was full
}
