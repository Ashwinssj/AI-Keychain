#include "kernel.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include <algorithm>
#include <deque>
#include <map>
#include <queue>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "log.h"

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/common_interface_defs.h>
#define ASAN 1
#else
#define ASAN 0
#endif

// Puts the running task's registers on its stack and goes on with those on another one. (swapcontext() does the
// same with two system calls more, and the address sanitizer clears a whole stack at each of its calls.)
#ifndef __x86_64__
#error "simSwitch() is written for x86-64"
#endif
extern "C" void simSwitch(void** from, void* to);
asm(R"(
.text
.globl simSwitch
.type simSwitch, @function
simSwitch:
  pushq %rbp
  pushq %rbx
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  movq %rsp, (%rdi)
  movq %rsi, %rsp
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %rbx
  popq %rbp
  ret
.size simSwitch, .-simSwitch
)");

struct SimTask {
  void* sp = nullptr;                             // while it doesn't run
  char* stack = nullptr;
  size_t size = 0;
  void* fake = nullptr;
  std::string name;
  int prio = 0;
  enum { Ready, Waiting, Dead } state = Ready;
  const void* on = nullptr;
  uint64_t until = sim::kForever;
  bool woken = false;
  uint64_t order = 0;                             // first come, first served among equals
  std::function<void()> body;
};

namespace sim {

uint64_t now = 0;
uint32_t clockOffsetMs = 0;
uint32_t netStepMs = 2;
uint64_t switches = 0;

namespace {

struct Event {
  uint64_t at, seq;
  std::function<void()> f;
};
struct Later { bool operator()(const Event& a, const Event& b) const { return a.at != b.at ? a.at > b.at : a.seq > b.seq; } };
std::vector<Event> events;                        // heap
uint64_t seq = 0, order = 0;
uint64_t limit = 0;                               // run() ends here

std::vector<SimTask*> tasks;
SimTask* current = nullptr;
bool stopping = false;

void* home = nullptr;                             // the scheduler's stack

// The address sanitizer has to know about every change of stack.
#if ASAN
const void* homeStack = nullptr;
size_t homeSize = 0;
void leaving(void** fake, const void* stack, size_t size) { __sanitizer_start_switch_fiber(fake, stack, size); }
void arrived(void* fake, bool first = false) { __sanitizer_finish_switch_fiber(fake, first ? &homeStack : nullptr, first ? &homeSize : nullptr); }
#else
const void* homeStack = nullptr;
size_t homeSize = 0;
void leaving(void**, const void*, size_t) {}
void arrived(void*, bool = false) {}
#endif

void enter() {                                    // first function on a new stack
  arrived(nullptr, true);
  SimTask* t = current;
  t->body();
  t->state = SimTask::Dead;
  leaving(nullptr, homeStack, homeSize);
  simSwitch(&t->sp, home);
  abort();
}

void switchTo(SimTask* t) {
  current = t;
  switches++;
  void* fake = nullptr;
  leaving(&fake, t->stack, t->size);
  simSwitch(&home, t->sp);
  arrived(fake);
  current = nullptr;
}

void toHome() {                                   // from a task back to the scheduler
  SimTask* t = current;
  leaving(&t->fake, homeStack, homeSize);
  simSwitch(&t->sp, home);
  arrived(t->fake);
}

SimTask* best() {
  SimTask* b = nullptr;
  for (SimTask* t : tasks)
    if (t->state == SimTask::Ready && (!b || t->prio > b->prio || (t->prio == b->prio && t->order < b->order))) b = t;
  return b;
}

uint64_t nextDeadline() {
  uint64_t d = kForever;
  for (SimTask* t : tasks) if (t->state == SimTask::Waiting) d = std::min(d, t->until);
  return d;
}
uint64_t nextEvent() { return events.empty() ? kForever : events.front().at; }

void ready(SimTask* t, bool woken) {
  t->state = SimTask::Ready;
  t->woken = woken;
  t->on = nullptr;
  t->until = kForever;
  t->order = ++order;
}

void runDue() {                                   // events first, then tasks whose time is over
  while (!events.empty() && events.front().at <= now) {
    std::pop_heap(events.begin(), events.end(), Later());
    std::function<void()> f = std::move(events.back().f);
    events.pop_back();
    f();
  }
  for (SimTask* t : tasks) if (t->state == SimTask::Waiting && t->until <= now) ready(t, false);
}

void maybeYield() {                               // something more important can run now
  SimTask* t = current;
  if (!t) return;
  SimTask* b = best();
  if (b && b->prio > t->prio) { t->state = SimTask::Ready; t->order = 0; toHome(); }
}

}  // namespace

void at(uint64_t us, std::function<void()> f) {
  events.push_back({std::max(us, now), ++seq, std::move(f)});
  std::push_heap(events.begin(), events.end(), Later());
}

bool inTask() { return current; }
const char* taskName() { return current ? current->name.c_str() : "-"; }
void stop() { stopping = true; if (current) { current->state = SimTask::Ready; toHome(); } }

void run(uint64_t until) {
  stopping = false;
  limit = until;
  while (!stopping) {
    if (SimTask* t = best()) { switchTo(t); continue; }
    uint64_t next = std::min(nextEvent(), nextDeadline());
    if (next > until) { now = until; return; }
    now = std::max(now, next);
    runDue();
  }
}

bool wait(const void* on, uint64_t until) {
  assert(current);
  SimTask* t = current;
  // Nothing else to do before that time? Then just move the clock (most naps end this way).
  if (until != kForever && until > now && until <= limit && !best() && nextEvent() > until && nextDeadline() > until) {
    now = until;
    return false;
  }
  t->state = SimTask::Waiting;
  t->on = on;
  t->until = until;
  t->woken = false;
  toHome();
  return t->woken;
}

void wake(const void* on) {
  bool any = false;
  for (SimTask* t : tasks) if (t->state == SimTask::Waiting && t->on == on && on) { ready(t, true); any = true; }
  if (any) maybeYield();
}

void sleepUntil(uint64_t us) { static char nobody; while (now < us) wait(&nobody, us); }

void burn(uint32_t us) {
  if (!current) { now += us; return; }
  uint64_t left = us;
  while (left) {
    uint64_t next = std::min(nextEvent(), nextDeadline());
    if (next > now + left) { now += left; return; }
    uint64_t step = next > now ? next - now : 0;
    now += step;
    left -= std::min(left, step);
    runDue();
    maybeYield();
  }
}

void check(bool ok, const char* what) { if (!ok) logLine("X", "%s (task %s)", what, taskName()); }

}  // namespace sim

// ---------------------------------------------------------------- tasks
using namespace sim;

extern "C" {

BaseType_t xTaskCreate(TaskFunction_t code, const char* name, uint32_t, void* arg, UBaseType_t prio, TaskHandle_t* out) {
  SimTask* t = new SimTask;
  t->name = name;
  t->prio = prio;
  t->order = ++order;
  t->body = [code, arg] { code(arg); };
  t->size = 512 * 1024;
  t->stack = (char*)mmap(nullptr, t->size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  assert(t->stack != MAP_FAILED);
  void** top = (void**)(t->stack + t->size);      // what simSwitch() expects: six registers, where to go on
  top[-1] = nullptr;
  top[-2] = (void*)enter;
  t->sp = top - 8;
  tasks.push_back(t);
  if (out) *out = t;
  maybeYield();
  return pdPASS;
}
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t code, const char* name, uint32_t stack, void* arg, UBaseType_t prio, TaskHandle_t* out, int) {
  return xTaskCreate(code, name, stack, arg, prio, out);
}
void vTaskDelete(TaskHandle_t t) {
  if (!t) t = current;
  t->state = SimTask::Dead;
  if (t == current) toHome();
}
TickType_t xTaskGetTickCount(void) { return ms(); }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return current; }

void vTaskDelay(TickType_t ticks) {
  if (ticks == portMAX_DELAY) { static char never; for (;;) wait(&never, kForever); }
  if (ticks == 2 && netStepMs != 2 && current && current->name == "net") ticks = netStepMs;
  if (!ticks) { maybeYield(); return; }
  sleepUntil((now / 1000 + ticks) * 1000);        // wakes up on a tick, so the first one is shorter
}

}  // extern "C"

// ---------------------------------------------------------------- queues, semaphores
struct SimQueue {
  size_t slots = 0, itemSize = 0;
  std::deque<std::vector<uint8_t>> items;
  bool mutex = false;
  SimTask* owner = nullptr;
  int depth = 0;
};

static uint64_t deadline(TickType_t wait) { return wait == portMAX_DELAY ? kForever : (now / 1000 + wait) * 1000; }

extern "C" {

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize) {
  SimQueue* q = new SimQueue;
  q->slots = length;
  q->itemSize = itemSize;
  return q;
}
void vQueueDelete(QueueHandle_t q) { delete q; }
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return q->items.size(); }
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t q) { return q->slots - q->items.size(); }

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t wait_) {
  uint64_t until = deadline(wait_);
  while (q->items.size() >= q->slots) {
    if (!wait_ || now >= until) return pdFALSE;
    wait(q, until);
  }
  q->items.emplace_back((const uint8_t*)item, (const uint8_t*)item + q->itemSize);
  wake(q);
  return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t wait_) {
  uint64_t until = deadline(wait_);
  while (q->items.empty()) {
    if (!wait_ || now >= until) return pdFALSE;
    wait(q, until);
  }
  memcpy(item, q->items.front().data(), q->itemSize);
  q->items.pop_front();
  wake(q);
  return pdTRUE;
}
BaseType_t xQueueReset(QueueHandle_t q) { q->items.clear(); wake(q); return pdPASS; }

static SimQueue* mutex() { SimQueue* q = new SimQueue; q->mutex = true; return q; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return mutex(); }
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) { return mutex(); }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return xQueueCreate(1, 1); }
void vSemaphoreDelete(SemaphoreHandle_t s) { delete s; }

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait_) {
  if (!s->mutex) { uint8_t b; return xQueueReceive(s, &b, wait_); }
  static SimTask boot;                            // before the first task runs
  SimTask* me = current ? current : &boot;
  uint64_t until = deadline(wait_);
  check(s->owner != me, "a task takes a plain mutex twice (deadlock)");
  while (s->depth) {
    if (!wait_ || now >= until) return pdFALSE;
    wait(s, until);
  }
  s->owner = me;
  s->depth = 1;
  return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) {
  if (!s->mutex) { uint8_t b = 0; return xQueueSend(s, &b, 0); }
  check(s->depth == 1, "a mutex is given back that was not taken");
  s->depth = 0;
  s->owner = nullptr;
  wake(s);
  return pdTRUE;
}
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t wait_) {
  static SimTask boot;
  SimTask* me = current ? current : &boot;
  if (s->depth && s->owner == me) { s->depth++; return pdTRUE; }
  uint64_t until = deadline(wait_);
  while (s->depth) {
    if (!wait_ || now >= until) return pdFALSE;
    wait(s, until);
  }
  s->owner = me;
  s->depth = 1;
  return pdTRUE;
}
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s) {
  check(s->depth > 0, "a recursive mutex is given back that was not taken");
  if (--s->depth) return pdTRUE;
  s->owner = nullptr;
  wake(s);
  return pdTRUE;
}

}  // extern "C"

// ---------------------------------------------------------------- event groups
struct SimBits { EventBits_t bits = 0; };

extern "C" {

EventGroupHandle_t xEventGroupCreate(void) { return new SimBits; }
void vEventGroupDelete(EventGroupHandle_t g) { delete g; }
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t b) { g->bits |= b; EventBits_t r = g->bits; wake(g); return r; }
EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t b) { EventBits_t r = g->bits; g->bits &= ~b; return r; }
EventBits_t xEventGroupGetBits(EventGroupHandle_t g) { return g->bits; }
EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t b, BaseType_t clear, BaseType_t all, TickType_t wait_) {
  uint64_t until = deadline(wait_);
  for (;;) {
    EventBits_t have = g->bits;
    if (all ? (have & b) == b : (have & b) != 0) { if (clear) g->bits &= ~b; return have; }
    if (!wait_ || now >= until) return have;
    wait(g, until);
  }
}

}  // extern "C"
