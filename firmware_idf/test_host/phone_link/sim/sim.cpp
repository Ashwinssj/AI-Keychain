#include "sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <ucontext.h>

#include <list>
#include <string>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/common_interface_defs.h>
#define SWITCH_START(save, bottom, size) __sanitizer_start_switch_fiber(save, bottom, size)
#define SWITCH_END(save, bottom, size) __sanitizer_finish_switch_fiber(save, bottom, size)
#else
#define SWITCH_START(save, bottom, size) (void)0
#define SWITCH_END(save, bottom, size) (void)0
#endif

namespace Sim {

struct Task {
  std::string name;
  int prio = 0;
  std::function<void()> fn;
  ucontext_t ctx = {};
  void* stack = nullptr;
  const void* bottom = nullptr;                  // stack bounds for the address sanitizer
  size_t size = 0;
  void* fake = nullptr;
  bool waiting = false, timed = false, finished = false, cancelled = false, hard = false;
  uint32_t wake = 0;
  const std::function<bool()>* ready = nullptr;
  uint64_t lastRun = 0;
  void* slots[4] = {};
};

void (*beforeJump)(uint32_t ms) = nullptr;

namespace {
constexpr size_t kStack = 512 * 1024;
uint32_t clock_ = 1000000;                       // like a device that has been on for a while
uint64_t turn = 0;
uint32_t reads = 0, spins_ = 0;
Task main_;
Task* cur = &main_;
std::list<Task*> all = {&main_};

bool runnable(Task* t) {
  if (t->finished) return false;
  if (!t->waiting || (t->cancelled && !t->hard)) return true;
  if (t->timed && (int32_t)(clock_ - t->wake) >= 0) return true;
  return t->ready && *t->ready && (*t->ready)();
}

void switchTo(Task* to) {
  if (to == cur) return;
  Task* from = cur;
  cur = to;
  SWITCH_START(from->finished ? nullptr : &from->fake, to->bottom, to->size);
  swapcontext(&from->ctx, &to->ctx);
  SWITCH_END(from->fake, nullptr, nullptr);
}

void trampoline() {
  const void* b = nullptr;
  size_t n = 0;
  SWITCH_END(nullptr, &b, &n);
  if (!main_.bottom) { main_.bottom = b; main_.size = n; }     // the first switch always comes from main
  try { cur->fn(); } catch (Stopped&) { }
  cur->finished = true;
  sleep(kForever);                               // never comes back
}

void schedule() {
  for (;;) {
    Task* best = nullptr;
    for (Task* t : all)
      if (runnable(t) && (!best || t->prio > best->prio || (t->prio == best->prio && t->lastRun < best->lastRun))) best = t;
    if (best) {
      best->lastRun = ++turn;
      switchTo(best);
      return;
    }
    bool any = false;
    uint32_t left = 0;
    for (Task* t : all) {
      if (t->finished || !t->timed) continue;
      uint32_t d = t->wake - clock_;
      if (!any || d < left) left = d;
      any = true;
    }
    if (!any) {
      fprintf(stderr, "sim: all tasks wait forever:");
      for (Task* t : all) if (!t->finished) fprintf(stderr, " %s", t->name.c_str());
      fprintf(stderr, "\n");
      abort();
    }
    if (beforeJump) beforeJump(left);
    clock_ += left;
    reads = 0;
  }
}
}  // namespace

uint32_t now() { return clock_; }
void setNow(uint32_t ms) { clock_ = ms; }
Task* self() { return cur; }
bool done(Task* t) { return t->finished; }
void*& local(int slot) { return cur->slots[slot]; }

Task* spawn(const char* name, int prio, std::function<void()> fn) {
  if (main_.name.empty()) { main_.name = "main"; main_.prio = 3; }
  Task* t = new Task;
  t->name = name;
  t->prio = prio;
  t->fn = std::move(fn);
  t->stack = mmap(nullptr, kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (t->stack == MAP_FAILED) abort();
  t->bottom = t->stack;
  t->size = kStack;
  getcontext(&t->ctx);
  t->ctx.uc_stack.ss_sp = t->stack;
  t->ctx.uc_stack.ss_size = kStack;
  makecontext(&t->ctx, trampoline, 0);
  t->ctx.uc_stack.ss_size = 0;                   // or the sanitizer wipes its map of the whole stack at every switch
  all.push_back(t);
  preempt();
  return t;
}

void forget(Task* t) {
  if (!t->finished) abort();
  all.remove(t);
  munmap(t->stack, kStack);
  delete t;
}

void cancel(Task* t) {
  if (t->finished) return;
  t->cancelled = true;
  wait([t] { return t->finished; });
}

bool waitHard(const std::function<bool()>& ready, uint32_t ms) {
  if (!cur->finished && ready && ready()) return true;
  if (ms == 0) return false;
  Task* me = cur;
  me->waiting = me->hard = true;
  me->ready = &ready;
  me->timed = ms != kForever;
  me->wake = clock_ + ms;
  schedule();
  me->waiting = me->timed = me->hard = false;
  me->ready = nullptr;
  return ready && ready();
}

bool wait(const std::function<bool()>& ready, uint32_t ms) {
  if (cur->cancelled && !cur->finished) throw Stopped();
  if (!cur->finished && ready && ready()) return true;
  if (ms == 0) return false;
  Task* me = cur;
  me->waiting = true;
  me->ready = &ready;
  me->timed = ms != kForever;
  me->wake = clock_ + ms;
  schedule();
  me->waiting = me->timed = false;
  me->ready = nullptr;
  if (me->cancelled) throw Stopped();
  return ready && ready();
}

void sleep(uint32_t ms) {
  static const std::function<bool()> never;
  if (ms == 0) {                                 // give way to tasks of the same rank
    if (cur->cancelled) throw Stopped();
    schedule();
    if (cur->cancelled) throw Stopped();
    return;
  }
  wait(never, ms);
}

void preempt() {
  for (Task* t : all)
    if (t != cur && t->prio > cur->prio && runnable(t)) { schedule(); return; }
}

uint32_t clockRead() {
  if (++reads > 10000) {
    reads = 0;
    spins_++;
    clock_++;
  }
  return clock_;
}
uint32_t spins() { return spins_; }

}  // namespace Sim
