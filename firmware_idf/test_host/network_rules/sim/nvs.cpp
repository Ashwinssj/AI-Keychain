// The settings in flash (ESP-IDF's nvs), as a table. Every change is logged; passwords only by their length.
#include <string.h>

#include <map>
#include <string>

#include "kernel.h"
#include "log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "world.h"

static std::map<std::string, std::string> table;  // "s:key" text, "n:key" number
static bool ready = false;

void nvsInit() {
  for (auto& kv : scenario.nvs) {
    if (kv.second[0] == '#') table["n:" + kv.first] = kv.second.substr(1);
    else table["s:" + kv.first] = kv.second;
  }
}

extern "C" {

esp_err_t nvs_flash_init(void) { ready = true; return ESP_OK; }
esp_err_t nvs_flash_erase(void) { table.clear(); return ESP_OK; }
esp_err_t nvs_open(const char* space, nvs_open_mode_t, nvs_handle_t* h) {
  if (!ready) return ESP_ERR_NVS_NOT_INITIALIZED;
  sim::check(!strcmp(space, "aikc"), "another settings namespace");
  *h = 7;
  return ESP_OK;
}
void nvs_close(nvs_handle_t) {}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }

esp_err_t nvs_get_u8(nvs_handle_t, const char* key, uint8_t* v) {
  auto it = table.find(std::string("n:") + key);
  if (it == table.end()) return table.count(std::string("s:") + key) ? ESP_ERR_NVS_TYPE_MISMATCH : ESP_ERR_NVS_NOT_FOUND;
  *v = atoi(it->second.c_str());
  return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t, const char* key, uint8_t v) {
  std::string& t = table[std::string("n:") + key];
  std::string now = std::to_string(v);
  logLine("N", "%s = %s%s", key, now.c_str(), t == now ? " (same)" : "");
  t = now;
  return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t, const char* key, char* out, size_t* n) {
  auto it = table.find(std::string("s:") + key);
  if (it == table.end()) return ESP_ERR_NVS_NOT_FOUND;
  size_t need = it->second.size() + 1;
  if (!out) { *n = need; return ESP_OK; }
  if (*n < need) { *n = need; return ESP_ERR_NVS_INVALID_LENGTH; }
  memcpy(out, it->second.c_str(), need);
  *n = need;
  return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t, const char* key, const char* v) {
  std::string& t = table[std::string("s:") + key];
  std::string shown = key[0] == 'p' ? "(" + std::to_string(strlen(v)) + " characters)" : v;
  logLine("N", "%s = %s%s", key, shown.c_str(), t == v ? " (same)" : "");
  t = v;
  return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t, const char* key) {
  bool had = table.erase(std::string("s:") + key) + table.erase(std::string("n:") + key);
  if (had) logLine("N", "%s erased", key);
  return had ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

}  // extern "C"

// The final contents, for the comparison.
void nvsReport() {
  for (auto& kv : table) {
    if (kv.first == "s:ssid" || kv.first == "s:pass") continue;
    logLine("F", "%s = %s", kv.first.c_str() + 2, kv.first[2] == 'p' ? ("(" + std::to_string(kv.second.size()) + ")").c_str() : kv.second.c_str());
  }
}
