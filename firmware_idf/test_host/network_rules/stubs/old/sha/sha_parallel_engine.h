#pragma once
#include <stddef.h>
enum esp_sha_type { SHA1 };
extern "C" void esp_sha(esp_sha_type type, const unsigned char* in, size_t n, unsigned char* out);
