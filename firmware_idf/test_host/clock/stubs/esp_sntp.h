#pragma once
#include <sys/time.h>
#define ESP_SNTP_OPMODE_POLL 0
typedef void (*sntp_sync_time_cb_t)(struct timeval*);
bool esp_sntp_enabled();
bool esp_sntp_restart();
void esp_sntp_setoperatingmode(int);
void esp_sntp_setservername(int, const char*);
void esp_sntp_set_time_sync_notification_cb(sntp_sync_time_cb_t);
void esp_sntp_init();
