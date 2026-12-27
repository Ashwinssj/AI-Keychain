#pragma once
#include <stdint.h>
void vTaskDelay(uint32_t);
typedef struct { const char* pcTaskName; unsigned uxCurrentPriority; unsigned usStackHighWaterMark; } TaskStatus_t;
unsigned uxTaskGetNumberOfTasks(); unsigned uxTaskGetSystemState(TaskStatus_t*, unsigned, void*);
