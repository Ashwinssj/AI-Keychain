// Cooperative tasks on a virtual clock: one thread, no real waiting. When every task waits, the clock jumps
// to the next deadline. A run is exact to the millisecond and the same every time.
#pragma once
#include <stdint.h>
#include <functional>

namespace Sim {

struct Task;
struct Stopped {};                               // thrown out of sleep() / wait() in a task that was cancelled

constexpr uint32_t kForever = 0xFFFFFFFF;

uint32_t now();                                  // virtual milliseconds
void setNow(uint32_t ms);                        // only while no other task waits for a time
Task* spawn(const char* name, int prio, std::function<void()> fn);
Task* self();
bool done(Task* t);
void cancel(Task* t);                            // makes it leave through Stopped, and waits for that
void forget(Task* t);                            // free a finished task

void sleep(uint32_t ms);
bool wait(const std::function<bool()>& ready, uint32_t ms = kForever);   // true = ready, false = time is over
bool waitHard(const std::function<bool()>& ready, uint32_t ms);          // the same, but cancel() cannot interrupt it (C code)
void preempt();                                  // a more important task may have become ready: let it run now
void*& local(int slot);                          // per-task storage (0..3)

// How often the clock was read without any time passing. A loop that spins instead of waiting shows up here;
// after 10000 reads the clock moves on by 1 ms so that the test can end, and spins() counts it.
uint32_t clockRead();
uint32_t spins();

extern void (*beforeJump)(uint32_t ms);          // called when the clock is about to move forward by ms

}  // namespace Sim
