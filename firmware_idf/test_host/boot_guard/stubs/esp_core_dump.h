#pragma once
#include "esp_system.h"
struct esp_core_dump_summary_t { char exc_task[16]; uint32_t exc_pc; struct { uint32_t ra, mcause, mtval; } ex_info; };
esp_err_t esp_core_dump_image_check(); esp_err_t esp_core_dump_get_summary(esp_core_dump_summary_t*); esp_err_t esp_core_dump_get_panic_reason(char*, size_t);
