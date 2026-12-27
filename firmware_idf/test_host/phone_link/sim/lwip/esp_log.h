#pragma once
#include <stdio.h>
#define ESP_LOGE(tag, ...) (printf("E %s: ", tag), printf(__VA_ARGS__), printf("\n"))
#define ESP_LOGW(tag, ...) (void)(tag)
#define ESP_LOGI(tag, ...) (void)(tag)
#define ESP_LOGD(tag, ...) (void)(tag)
