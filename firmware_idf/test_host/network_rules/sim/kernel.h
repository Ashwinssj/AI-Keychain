// Virtual clock and tasks. One CPU, as on the ESP32-C3: the highest-priority task that can run runs, and time
// only moves when every task waits (or burns CPU time on purpose). Everything is deterministic.
#pragma once
#include <stdint.h>

#include <functional>
#include <string>

namespace sim {

extern uint64_t now;                              // microseconds since power-on
extern uint32_t clockOffsetMs;                    // added to millis(): to test the 49.7-day wrap-around
inline uint32_t ms() { return (uint32_t)(now / 1000) + clockOffsetMs; }

void at(uint64_t us, std::function<void()> f);    // run f at that time, outside any task
inline void after(uint64_t us, std::function<void()> f) { at(now + us, std::move(f)); }

void run(uint64_t untilUs);
void stop();                                      // leave run() at once

bool inTask();
const char* taskName();                           // of the running task, "-" outside tasks
bool wait(const void* on, uint64_t untilUs);      // until wake(on) (true) or the time is over (false)
void wake(const void* on);
void sleepUntil(uint64_t us);
void burn(uint32_t us);                           // CPU time spent by the running task
void check(bool ok, const char* what);            // a broken rule of the simulated world: logged as "X ..."

constexpr uint64_t kForever = UINT64_MAX;

extern uint32_t netStepMs;                        // the net task's 2 ms nap can be made longer for speed
extern uint64_t switches;

}  // namespace sim
