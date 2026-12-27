#include "link_port.h"

#include "esp_random.h"
#include "esp_timer.h"

uint32_t linkMillis() { return (uint32_t)(esp_timer_get_time() / 1000); }
uint32_t linkRandom() { return esp_random(); }
