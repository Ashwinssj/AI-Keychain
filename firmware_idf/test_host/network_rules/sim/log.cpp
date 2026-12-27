#include "log.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "kernel.h"

static FILE* out = stdout;
static int debug = -1;

void logOpen(const char* path) {
  out = fopen(path, "w");
  if (!out) { perror(path); exit(2); }
  setvbuf(out, nullptr, _IOFBF, 1 << 16);
}
void logClose() { fclose(out); out = stdout; }

static void line(const char* kind, const char* fmt, va_list a) {
  fprintf(out, "%.3f %s ", sim::now / 1e6, kind);
  vfprintf(out, fmt, a);
  fputc('\n', out);
}
void logLine(const char* kind, const char* fmt, ...) {
  va_list a;
  va_start(a, fmt);
  line(kind, fmt, a);
  va_end(a);
}
void simDebug(const char* fmt, ...) {
  if (debug < 0) debug = getenv("SIM_DEBUG") ? 1 : 0;
  if (!debug) return;
  va_list a;
  va_start(a, fmt);
  line("#", fmt, a);
  va_end(a);
}
