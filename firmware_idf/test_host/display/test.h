// Shared by the test programs: loading a side, random numbers, reporting.
#pragma once
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "host.h"

struct Random {                                     // splitmix64: small, fast, the same everywhere
  uint64_t s;
  explicit Random(uint64_t seed) : s(seed) {}
  uint32_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return (uint32_t)((z ^ (z >> 31)) >> 32);
  }
  int in(int from, int to) { return from + (int)(next() % (uint32_t)(to - from + 1)); }   // both included
  bool chance(int percent) { return in(1, 100) <= percent; }
  template <class T, size_t N> const T& of(const T (&list)[N]) { return list[next() % N]; }
};

// Every call loads a fresh copy: ui.cpp keeps its state in static variables, so a restart is a new load.
inline void* openSide(const char* file) {
  void* lib = dlopen(file, RTLD_NOW | RTLD_LOCAL);
  if (!lib) { fprintf(stderr, "%s\n", dlerror()); exit(2); }
  return lib;
}
inline const DriverApi* loadDriver(const char* file) { return ((const DriverApi* (*)())dlsym(openSide(file), "driverApi"))(); }
inline const UiApi* loadUi(void* lib) { return ((const UiApi* (*)())dlsym(lib, "uiApi"))(); }

inline int gFailures = 0;
__attribute__((format(printf, 1, 2))) inline void fail(const char* format, ...) {
  if (++gFailures > 12) return;                     // the first few tell the story
  va_list a;
  va_start(a, format);
  printf("  FAIL ");
  vprintf(format, a);
  printf("\n");
  va_end(a);
  fflush(stdout);
}
inline int finish(const char* name) {
  if (gFailures) printf("%s: %d FAILURES\n", name, gFailures);
  else printf("%s: ok\n", name);
  return gFailures ? 1 : 0;
}

inline void printBuffer(const uint8_t* b, const uint8_t* other = nullptr) {   // '#' both, '1'/'2' only one of them
  for (int y = 0; y < 64; y++) {
    char line[129] = {};
    for (int x = 0; x < 128; x++) {
      int m = b[x + (y >> 3) * 128] >> (y & 7) & 1, o = other ? other[x + (y >> 3) * 128] >> (y & 7) & 1 : m;
      line[x] = m && o ? '#' : m ? '1' : o ? '2' : '.';
    }
    printf("    %s\n", line);
  }
}
