#include "supervisor.h"

#include "esp_task_wdt.h"

namespace Supervisor {

void begin() {
  esp_task_wdt_config_t c = {};
  c.timeout_ms = 15000;
  c.idle_core_mask = 0;
  c.trigger_panic = true;                        // panic -> crash record -> restart
  if (esp_task_wdt_reconfigure(&c) != ESP_OK) esp_task_wdt_init(&c);
}

void watchThisTask() { if (esp_task_wdt_status(nullptr) != ESP_OK) esp_task_wdt_add(nullptr); }
void feedThisTask() { if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset(); }
void releaseThisTask() { if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_delete(nullptr); }

}  // namespace Supervisor
