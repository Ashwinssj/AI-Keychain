#include "device.h"

#include <stdio.h>
#include <stdlib.h>

namespace T {
int failed = 0, checks = 0;
const char* current = "";
static bool fail(const char* file, int line, const char* what, const char* more) {
  const char* name = strrchr(file, '/');
  if (failed++ < 200) printf("  FAILED %s:%d %s: %s%s%s\n", name ? name + 1 : file, line, current, what, *more ? "  -> " : "", more);
  if (getenv("FIRST")) _exit(1);                 // FIRST=1 ./tests_linux: stop at the first failure
  return false;
}
bool check(bool ok, const char* file, int line, const char* what) { checks++; return ok || fail(file, line, what, ""); }
bool check(bool ok, const char* file, int line, const char* what, const Bytes& more) { checks++; return ok || fail(file, line, what, more.c_str()); }
bool near(long long v, long long want, long long tolerance, const char* file, int line, const char* what) {
  checks++;
  return llabs(v - want) <= tolerance || fail(file, line, what, std::to_string(v).c_str());
}
}  // namespace T

int Stack::noMemory = 0;
extern "C" void* __real_realloc(void* p, size_t n);
extern "C" void* __wrap_realloc(void* p, size_t n) {
  return Sim::self() == Stack::device && Stack::noMemory && Stack::noMemory-- ? nullptr : __real_realloc(p, n);
}

Device* gDevice = nullptr;

uint32_t linkMillis() { return Sim::clockRead(); }
extern "C" uint32_t esp_random(void);
uint32_t linkRandom() { return esp_random(); }

void onWsEvent(Ev type, const uint8_t* data, size_t n) { gDevice->onEvent(type, data, n); }

// Connected ... Disconnected, never doubled; messages only in between. An attempt that never connected also ends
// with one Disconnected (the original library does the same), but only one.
void Device::onEvent(Ev type, const uint8_t* data, size_t n) {
  log.push_back({Sim::now(), type, data ? Bytes((const char*)data, n) : Bytes()});
  if (strict) switch (type) {
    case Ev::Connected:
      CHECK(!linked);
      CHECK(ws->open());
      linked = true;
      break;
    case Ev::Disconnected:
      CHECK(!ws->open());
      CHECK(Stack::count.sockets > ended);
      ended = Stack::count.sockets;
      linked = false;
      break;
    default:
      CHECK(linked);
      CHECK(ws->open());
      CHECK(data != nullptr);
      if (type == Ev::Text) CHECK(data[n] == 0);
  }
  if (also) also(type, data, n);
}

Device::Device() {
  gDevice = this;
  Stack::count = {};
  task = Sim::spawn("net", 3, [this] {
    for (;;) {
      uint32_t t0 = Sim::now();
      ws->loop();
      if (perPass) perPass();
      for (int i = 0; i < 12 && !jobs.empty(); i++) { auto job = jobs.front(); jobs.pop_front(); job(); }
      if (Sim::now() - t0 > longest) longest = Sim::now() - t0;
      passes++;
      Sim::sleep(2);
    }
  });
  Stack::device = task;
}

Device::~Device() {
  also = nullptr;
  perPass = nullptr;
  Stack::onSend = nullptr; Stack::onRecv = nullptr; Stack::onSelect = nullptr;
  Stack::onSocket = nullptr; Stack::onConnect = nullptr;
  if (!Sim::done(task)) run([this] { ws->stop(); });
  Sim::cancel(task);
  Sim::forget(task);
  Stack::device = nullptr;
  gDevice = nullptr;
}

void Device::begin(uint16_t port, const char* host, const char* path) {
  run([=, this] {
    ws->setReconnectInterval(2500);
    ws->setHeartbeat(10000, 4000, 2);
    ws->begin(host, port, path, onWsEvent);
  });
}

void Device::run(const std::function<void()>& job, uint32_t ms) {
  bool done = false;
  jobs.push_back([&] { job(); done = true; });
  if (Sim::wait([&] { return done; }, ms)) return;
  CHECK(!"the device's task is stuck");           // what it waits for lives in the test: no way to go on
  fflush(stdout);
  _exit(1);
}
