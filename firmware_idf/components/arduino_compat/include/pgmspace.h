// Flash-string helpers from AVR days: on this chip constant data is directly readable.
#pragma once
#include <stdint.h>
#include <string.h>
#define PROGMEM
#define PGM_P const char*
#define PSTR(s) (s)
#define pgm_read_byte(a) (*(const unsigned char*)(a))
#define pgm_read_word(a) (*(const unsigned short*)(a))
#define pgm_read_dword(a) (*(const unsigned long*)(a))
#define pgm_read_pointer(a) (*(const void* const*)(a))
#define memcpy_P memcpy
#define strlen_P strlen
#define strcpy_P strcpy
