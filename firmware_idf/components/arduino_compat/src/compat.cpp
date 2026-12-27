// Time, random numbers and pins behind the Arduino names, straight on ESP-IDF.
#include "Arduino.h"
#include "Wire.h"

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

uint32_t millis() { return (uint32_t)(esp_timer_get_time() / 1000); }
uint32_t micros() { return (uint32_t)esp_timer_get_time(); }
void delay(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

long random(long below) {
  if (below == 0) return 0;
  if (below < 0) return random(0, -below);
  return esp_random() % (uint32_t)below;
}
long random(long from, long below) { return from >= below ? from : random(below - from) + from; }

void pinMode(int pin, int mode) {
  if (pin < 0) return;
  gpio_config_t c = {};
  c.pin_bit_mask = 1ULL << pin;
  c.mode = mode == OUTPUT ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT;
  c.pull_up_en = mode == INPUT_PULLUP ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
  gpio_config(&c);
}
int digitalRead(int pin) { return pin < 0 ? HIGH : gpio_get_level((gpio_num_t)pin); }
void digitalWrite(int pin, int level) { if (pin >= 0) gpio_set_level((gpio_num_t)pin, level); }

uint32_t EspChip::getFreeHeap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
void EspChip::restart() { esp_restart(); }

EspChip ESP;
TwoWire Wire;
