#pragma once
#include "esp_err.h"
#include "esp_log.h"
#define ARDUHAL_LOG_LEVEL_NONE 0
#define ARDUHAL_LOG_LEVEL_ERROR 1
#define ARDUHAL_LOG_LEVEL_WARN 2
#define ARDUHAL_LOG_LEVEL_INFO 3
#define ARDUHAL_LOG_LEVEL_DEBUG 4
#define ARDUHAL_LOG_LEVEL_VERBOSE 5
#define ARDUHAL_LOG_LEVEL ARDUHAL_LOG_LEVEL_ERROR
#define log_e(fmt, ...) simDebug("old E " fmt, ##__VA_ARGS__)
#define log_w(fmt, ...) simDebug("old W " fmt, ##__VA_ARGS__)
#define log_i(fmt, ...) simDebug("old I " fmt, ##__VA_ARGS__)
#define log_d(fmt, ...) simDebug("old D " fmt, ##__VA_ARGS__)
#define log_v(fmt, ...) simDebug("old V " fmt, ##__VA_ARGS__)
#define log_n(fmt, ...) simDebug("old N " fmt, ##__VA_ARGS__)
