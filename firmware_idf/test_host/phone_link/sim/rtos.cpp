#include <string.h>

#include <deque>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "sim.h"

struct RtosQueue {
  std::deque<std::vector<char>> items;
  size_t length, size;
};

extern "C" {

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize) { return new RtosQueue{{}, length, itemSize}; }
void vQueueDelete(QueueHandle_t q) { delete q; }
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return q->items.size(); }

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t wait) {
  if (!Sim::waitHard([q] { return q->items.size() < q->length; }, wait)) return errQUEUE_FULL;
  const char* p = (const char*)item;
  q->items.emplace_back(p, p + q->size);
  Sim::preempt();
  return pdTRUE;
}
BaseType_t xQueueSendFromISR(QueueHandle_t q, const void* item, BaseType_t* woken) {
  if (woken) *woken = pdFALSE;
  return xQueueSend(q, item, 0);
}
BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t wait) {
  if (!Sim::waitHard([q] { return !q->items.empty(); }, wait)) return errQUEUE_EMPTY;
  if (q->size) memcpy(item, q->items.front().data(), q->size);
  q->items.pop_front();
  Sim::preempt();
  return pdTRUE;
}

SemaphoreHandle_t xSemaphoreCreateBinary() { return xQueueCreate(1, 0); }
SemaphoreHandle_t xSemaphoreCreateMutex() { SemaphoreHandle_t s = xQueueCreate(1, 0); xSemaphoreGive(s); return s; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait) { char none; return xQueueReceive(s, &none, wait); }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { return xQueueSend(s, "", 0); }
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t* woken) { return xQueueSendFromISR(s, "", woken); }

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t, void* arg, UBaseType_t prio,
                                   TaskHandle_t* out, BaseType_t) {
  Sim::Task* t = Sim::spawn(name, prio, [fn, arg] { fn(arg); });
  if (out) *out = t;
  return pdTRUE;
}
TaskHandle_t xTaskGetCurrentTaskHandle() { return Sim::self(); }
TickType_t xTaskGetTickCount() { return Sim::now(); }
void vTaskDelay(TickType_t ticks) { Sim::sleep(ticks); }

}  // extern "C"
