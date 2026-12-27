// ESP-IDF's encryption library for tests on this computer: only what claude.cpp uses, in plain C. (On the chip the same
// calls use its AES and SHA hardware.) Put this folder before the library's own include folder.
#pragma once
#define MBEDTLS_AES_C
#define MBEDTLS_GCM_C
#define MBEDTLS_MD_C
#define MBEDTLS_SHA256_C
