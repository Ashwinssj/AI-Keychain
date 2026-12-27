// Driver messages: shown only with SIM_DEBUG=1.
#pragma once
#ifdef __cplusplus
extern "C"
#endif
void simDebug(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#define ESP_LOGE(tag, fmt, ...) simDebug("E %s: " fmt, tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) simDebug("W %s: " fmt, tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) simDebug("I %s: " fmt, tag, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) do { } while (0)
#define ESP_LOGV(tag, fmt, ...) do { } while (0)
