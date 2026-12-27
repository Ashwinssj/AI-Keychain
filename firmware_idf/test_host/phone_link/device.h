// The keychain's side of a test: a task that runs the real WsClient as net.cpp does (loop(), queued sends,
// 2 ms pause), writes down every event and checks the order of the events.
#pragma once
#include <deque>
#include <map>
#include <memory>

#include "link_port.h"
#include "peer.h"
#include "ws_client.h"

using Ev = WsClient::Event;

namespace T {                                     // out of line, without strings: hundreds of checks compile faster
extern int failed, checks;
extern const char* current;
bool check(bool ok, const char* file, int line, const char* what);
bool near(long long v, long long want, long long tolerance, const char* file, int line, const char* what);
bool check(bool ok, const char* file, int line, const char* what, const Bytes& more);
struct Reg { Reg(const char* name, void (*fn)()); };
}
#define CHECK(c) T::check(!!(c), __FILE__, __LINE__, #c)
#define NEAR(v, want, tol) T::near(v, want, tol, __FILE__, __LINE__, #v " ~ " #want)
#define EQ(v, want) T::near(v, want, 0, __FILE__, __LINE__, #v " == " #want)
#define TEST(name) static void name(); static T::Reg reg_##name(#name, name); static void name()

struct Device {
  struct Event { uint32_t at; Ev type; Bytes data; };
  std::vector<Event> log;
  std::function<void(Ev, const uint8_t*, size_t)> also;      // what the application does in the handler
  std::function<void()> perPass;                             // and in every pass, after loop()
  std::unique_ptr<WsClient> ws{new WsClient};                // on the heap: the address sanitizer guards its edges
  uint32_t longest = 0;                                      // longest pass of loop() + queued sends
  bool strict = true;                                        // check the order of the events
  int passes = 0;

  Device();
  ~Device();
  void begin(uint16_t port, const char* host = Stack::kPhone, const char* path = "/");
  void run(const std::function<void()>& job, uint32_t ms = 60000);    // do something in the device's task, wait for it
  void post(const std::function<void()>& job) { jobs.push_back(job); }
  bool open() { return ws->open(); }
  bool openWithin(uint32_t ms = 3000) { return Sim::wait([this] { return ws->open(); }, ms); }
  bool closedWithin(uint32_t ms = 3000) { return Sim::wait([this] { return !ws->open(); }, ms); }
  bool eventsWithin(size_t n, uint32_t ms = 3000) { return Sim::wait([=, this] { return log.size() >= n; }, ms); }
  int number(Ev t) const { int n = 0; for (auto& e : log) n += e.type == t; return n; }
  Bytes order() const { Bytes s; for (auto& e : log) s += "CDTB"[(int)e.type]; return s; }
  uint32_t at(size_t i) const { return i < log.size() ? log[i].at : 0; }
  void onEvent(Ev type, const uint8_t* data, size_t n);

 private:
  Sim::Task* task = nullptr;
  std::deque<std::function<void()>> jobs;
  bool linked = false;
  int ended = 0;                                             // attempt that reported its end last
};
extern Device* gDevice;
void onWsEvent(Ev type, const uint8_t* data, size_t n);
