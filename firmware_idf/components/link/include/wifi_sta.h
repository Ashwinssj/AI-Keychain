// Wi-Fi station: join one network, keep it, scan. Policy (which network, when) lives in main/net.cpp.
//
// Behaves like the Arduino core this firmware used before: same scan times, WPA2 as the minimum for networks
// with a password, modem sleep on, automatic rejoin after the same kinds of drop-outs.
#pragma once
#include <stdint.h>

namespace WifiSta {

struct Network {
  char ssid[33];
  int8_t rssi;
  uint8_t channel;
};
constexpr int kMaxFound = 40;                    // strongest first; more than that is noise
constexpr int kScanning = -1, kScanFailed = -2;

// onLost runs in the system event task: only note the reason (WIFI_REASON_*) there.
bool begin(const char* hostname, void (*onLost)(uint8_t reason));
void join(const char* ssid, const char* password);
void leave();                                    // drop the network and stay off it
void off();                                      // radio off for good (power off)

int scan(bool (*goOn)() = nullptr);               // waits for the result, about 4 s; goOn is asked every 100 ms
bool scanStart();                                // the same in the background; works while joined
int scanState();                                 // kScanning, kScanFailed or the number found
const Network& found(int i);

bool up();                                       // joined and has an address
bool rejoining();                                // lost the network and is already trying it again by itself
bool started();
int rssi();
void ssid(char out[33]);                         // "" when not joined
void ip(char out[16]);
void gateway(char out[16]);
void mac(char out[18]);

void setTxPower(int8_t quarterDbm);              // 80 = 20 dBm (normal) ... 8 = 2 dBm; may be set before begin()

}  // namespace WifiSta
