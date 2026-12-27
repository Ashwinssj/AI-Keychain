// The microphone task of the Arduino version, from its real audio.cpp, fed by hand.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace OldMic {
extern const int kShift;                           // MIC_SHIFT of config.h
void start();
int feed(const void* raw, size_t bytes, int16_t* pcm);   // one read from the driver; returns the samples sent to the phone
uint8_t level();                                   // what the screen shows, falling slowly
uint8_t toLevel(int32_t peak);
}
