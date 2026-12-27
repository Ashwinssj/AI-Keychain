// Arduino's own String and Print: the unchanged files of the installed esp32 core, in namespace ref.
#pragma once
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <initializer_list>

#include <pgmspace.h>

#define Arduino_h                                  // the rest of the core is not needed (and needs the chip)
#define __ARDUHAL_LOG_H__
#define STDLIB_NONISO_H                            // declared here once, outside the namespace
extern "C" {
char* itoa(int v, char* s, int base);
char* utoa(unsigned int v, char* s, int base);
char* ltoa(long v, char* s, int base);
char* ultoa(unsigned long v, char* s, int base);
char* lltoa(long long v, char* s, int base);
char* ulltoa(unsigned long long v, char* s, int base);
char* dtostrf(double v, signed int width, unsigned int decimals, char* s);
}

namespace ref {
#include CORE_WSTRING_H
#include CORE_PRINT_H
}
#undef F
#undef FPSTR
#undef DEC
#undef HEX
#undef OCT
#undef BIN
