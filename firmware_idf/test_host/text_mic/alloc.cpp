#include "common.h"

namespace Memory {
int failPercent = 0;
long asked = 0, failed = 0, live = 0;
static Rng dice(99);
static bool refuse() {
  asked++;
  bool no = failPercent > 0 && (failPercent >= 100 || dice.chance(failPercent));
  failed += no;
  return no;
}
}  // namespace Memory

extern "C" {
void* __real_malloc(size_t n);
void* __real_realloc(void* p, size_t n);
void __real_free(void* p);

void* __wrap_malloc(size_t n) {
  if (Memory::refuse()) return nullptr;
  Memory::live++;
  return __real_malloc(n);
}
void* __wrap_realloc(void* p, size_t n) {
  if (Memory::refuse()) return nullptr;            // the old block stays valid, as in C
  if (!p) Memory::live++;
  return __real_realloc(p, n);
}
void __wrap_free(void* p) {
  if (p) Memory::live--;
  __real_free(p);
}
}
