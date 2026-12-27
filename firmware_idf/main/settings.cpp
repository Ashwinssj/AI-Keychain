#include "settings.h"

#include "nvs.h"
#include "nvs_flash.h"

namespace {
nvs_handle_t handle = 0;
}

namespace Settings {

bool begin() {
  esp_err_t e = nvs_flash_init();
  if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {   // unreadable: start clean
    nvs_flash_erase();
    e = nvs_flash_init();
  }
  if (e == ESP_OK) e = nvs_open("aikc", NVS_READWRITE, &handle);
  if (e != ESP_OK) { handle = 0; Serial.printf("[settings] not available: %s\n", esp_err_to_name(e)); }
  return handle != 0;
}

uint8_t getByte(const char* key, uint8_t fallback) {
  uint8_t v = fallback;
  return handle && nvs_get_u8(handle, key, &v) == ESP_OK ? v : fallback;
}

void putByte(const char* key, uint8_t value) {
  if (handle && nvs_set_u8(handle, key, value) == ESP_OK) nvs_commit(handle);
}

String getText(const char* key, const char* fallback) {
  size_t n = 0;
  if (!handle || nvs_get_str(handle, key, nullptr, &n) != ESP_OK || !n) return fallback;
  char* t = (char*)malloc(n);
  if (!t) return fallback;
  String s = nvs_get_str(handle, key, t, &n) == ESP_OK ? String(t) : String(fallback);
  memset(t, 0, n);                                 // may have been a password
  free(t);
  return s;
}

void putText(const char* key, const String& value) {
  if (handle && nvs_set_str(handle, key, value.c_str()) == ESP_OK) nvs_commit(handle);
}

void forget(const char* key) {
  if (handle && nvs_erase_key(handle, key) == ESP_OK) nvs_commit(handle);
}

}  // namespace Settings
