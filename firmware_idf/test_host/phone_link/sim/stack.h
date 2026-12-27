// The sockets below the client, in virtual time. The same tests are built twice:
//   stack_linux.cpp  the sockets of this computer
//   stack_lwip.cpp   ESP-IDF's own lwIP with the settings of firmware_idf/sdkconfig, and a radio link that can
//                    be slow, lossy or dead
// The linker's --wrap sends every socket call through here. Calls of the task `device` are counted and can be
// made to fail; everybody else's go straight through.
#pragma once
#include <sys/socket.h>
#include <sys/types.h>

#include <functional>
#include <vector>

#include "sim.h"

namespace Stack {

extern const char* const kName;
extern const char* const kPhone;                 // address of the test servers
extern const char* const kNobody;                // an address that never answers
void begin();                                    // once, first thing in main()
void seed(uint32_t s);                           // for linkRandom() and packet loss

extern Sim::Task* device;
struct Count { int sockets, closes, shutdowns, connects, sends, selects, recvs; };
extern Count count;
int openFiles();                                 // sockets in use right now, all tasks
int remembered();                                // lwIP: connections it still keeps, closed ones too

// Faults for the device's calls. Return kPass to let the call through.
constexpr ssize_t kPass = -100000;
extern std::function<ssize_t(int fd, const void* data, size_t n)> onSend;       // >= 0: send only so much; -e: errno e
extern std::function<ssize_t(int fd, size_t n)> onRecv;                         // the same for receiving
extern std::function<int(uint32_t ms)> onSelect;                                // 1 ready, 0 time over, -errno
extern std::function<int()> onSocket, onConnect;                                // -errno
extern int noMemory;                             // so many of the device's next realloc() calls fail
extern int sendBuffer;                           // Linux: SO_SNDBUF of the device's sockets (lwIP has 5760 bytes)
extern uint32_t lookupMs;                        // Linux: how long getaddrinfo() takes

void reset(int fd);                              // close with a RST instead of a FIN

struct Packet {                                  // lwIP: every TCP segment that went on the air
  uint32_t at;
  bool up;                                       // from the device to the phone
  uint8_t flags;                                 // 1 FIN, 2 SYN, 4 RST, 8 PSH, 16 ACK
  uint16_t length;                               // payload bytes
  bool lost;
};
struct Air {
  uint32_t delayMs = 2;                          // one way
  uint32_t bytesPerMs = 1000;
  double loss = 0;
  bool dead = false;                             // everything vanishes
  std::vector<Packet> log;
};
extern Air air;
void setRoute(bool on);                          // lwIP: false = like a device that lost its Wi-Fi
}  // namespace Stack
