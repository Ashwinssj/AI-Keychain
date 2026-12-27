// FreeRTOS names, implemented by sim/kernel.cpp on a virtual clock (1 tick = 1 ms, as in both firmwares).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "sdkconfig.h"

typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef uint32_t TickType_t;
typedef uint32_t EventBits_t;
typedef uint8_t StackType_t;
typedef struct SimTask* TaskHandle_t;
typedef struct SimQueue* QueueHandle_t;
typedef struct SimQueue* SemaphoreHandle_t;
typedef struct SimBits* EventGroupHandle_t;
typedef void (*TaskFunction_t)(void*);
typedef struct { int unused; } StaticTask_t;

#define pdFALSE 0
#define pdTRUE 1
#define pdFAIL 0
#define pdPASS 1
#define configTICK_RATE_HZ 1000
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMAX_DELAY 0xffffffffUL
#define configMAX_PRIORITIES 25
#define tskNO_AFFINITY 0x7FFFFFFF
#define tskIDLE_PRIORITY 0
