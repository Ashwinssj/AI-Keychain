// For the original audio.cpp: Arduino.h also brings FreeRTOS there. The rest is the new firmware's own Arduino.h.
#pragma once
#include_next <Arduino.h>

typedef uint32_t TickType_t;
#define portMAX_DELAY 0xFFFFFFFFu
#define pdMS_TO_TICKS(ms) (ms)
inline void vTaskDelay(TickType_t) {}
inline int xTaskCreate(void (*)(void*), const char*, uint32_t, void*, int, void*) { return 1; }
