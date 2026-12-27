#pragma once
#include "esp_system.h"
typedef int gpio_num_t;
typedef enum { GPIO_INTR_DISABLE, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_ANYEDGE, GPIO_INTR_LOW_LEVEL, GPIO_INTR_HIGH_LEVEL } gpio_int_type_t;
enum { GPIO_MODE_INPUT = 1, GPIO_PULLUP_ONLY = 0 };
esp_err_t gpio_sleep_set_direction(gpio_num_t, int); esp_err_t gpio_sleep_set_pull_mode(gpio_num_t, int); esp_err_t gpio_wakeup_enable(gpio_num_t, gpio_int_type_t);
