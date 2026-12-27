#pragma once
#define PROGMEM
#define PGM_P const char*
#define PSTR(s) (s)
#define pgm_read_byte(a) (*(const unsigned char*)(a))
#define pgm_read_word(a) (*(const unsigned short*)(a))
#define pgm_read_dword(a) (*(const unsigned int*)(a))
#define memcpy_P memcpy
#define strlen_P strlen
#define strcpy_P strcpy
#define strstr_P strstr
#define vsnprintf_P vsnprintf
