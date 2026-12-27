// The scripted world around the keychain: Wi-Fi networks, phones, and what the user does. Read from a
// scenario file (the language is described in worlds.py), the same for both firmwares.
#pragma once
#include <stdint.h>

#include <map>
#include <string>
#include <vector>

struct Ap {                                       // one Wi-Fi network
  std::string ssid, pass;
  bool open = false;                              // no password needed
  bool on = true, hidden = false;
  int rssi = -50, channel = 6;                    // weaker than -92 dBm = out of range
  int missScans = 0;                              // the next n scans don't list it
  std::string net = "192.168.1";
  int gw = 1, me = 57;                            // last number of the router's and of our address
  int joinMs = 250;                               // from finding it to being let in
  int dhcpMs = 700;                               // then until we have an address; -1 = never
  int wrongReason = 15, wrongMs = 3500;           // how and when a wrong password fails
  int failReason = 0, failTimes = 0;              // the next n joins fail with this reason
  bool gwRefuses = true;                          // the router answers "nobody here" on the phone's port
  bool heard() const { return on && rssi >= -92; }
  std::string addr(int n) const { return net + "." + std::to_string(n); }
};

struct Phone {
  std::string name, net, ip;                      // on which network, with which address
  bool on = true;
  bool quiet = false;                             // nothing gets through for a while, nobody forgets anything
  enum Server { Listen, Refuse, Ignore, Hang } server = Listen;   // Hang: accepts, never answers the handshake
  bool answers = true;                            // discovery
  int answerMs = 5, helloMs = 8;                  // time it needs for a discovery answer / the handshake
  int upMs = 4, downMs = 12;                      // delay to the phone / to the keychain
  int slowMs = 0;                                 // very bad link: one packet at a time, each takes this long
  bool greets = true;                             // WELCOME, LANG, NAME, MODE, art, NP as the Android app
  bool pongs = true;
  std::string want;                               // network picked in the phone app (sent again until confirmed)
  bool wants = false;
  uint64_t wantAt = 0;
  bool mirror = false;                            // somebody watches the mirror in the app
  int epoch = 0;                                  // counts restarts: old connections are unknown afterwards
};

struct World {
  std::vector<Ap*> aps;
  std::vector<Phone*> phones;
  std::map<std::string, std::string> names;       // what DNS knows
  int dnsMs = 7000;                               // until a lookup without an answer gives up
  bool abortEvent = false;                        // leaving while joining raises a disconnect event (reason 8)
  bool connectScanEvent = true;                   // joining during a scan raises "scan done"
  bool partialScan = false;                       // a scan that was cut short keeps what it had found
  int radioFails = 0;                             // the radio doesn't start n times
  uint32_t eventUs = 300;                         // driver -> event task
  uint32_t closeUs = 0;                           // CPU time of closing a socket
  int maxSockets = 8;
  int appMs = 10;                                 // the main loop looks at the messages this often
  uint32_t rnd = 12345;

  Ap* ap(const std::string& ssid);
  Phone* phone(const std::string& name);
  Phone* phoneAt(const std::string& net, const std::string& ip);   // switched on, on that network
};
extern World world;

struct Command {
  uint64_t at;
  std::vector<std::string> words;
};
struct Scenario {
  std::vector<Command> commands;                  // in time order
  uint64_t end = 60'000'000;
  std::map<std::string, std::string> nvs;         // text values; "nn" and other numbers as "#5"
  std::map<std::string, std::string> defaults;    // what config.h would contain
};
extern Scenario scenario;

void loadScenario(const char* path);
void worldCommand(const std::vector<std::string>& w);      // ap / phone / kick / dns ...
uint32_t rnd();

// driver side
void driverApChanged();                           // a network appeared, vanished or got stronger/weaker
void driverKick(int reason);                      // the router throws us out
const Ap* joinedAp();                             // with an address, nullptr otherwise
bool onAir();                                     // joined and the router still hears us
std::string myAddress();
bool backgroundScan();
void socketsNetifDown();                          // lwIP ends every TCP connection when the network is lost

// phone side
void phonesReport();
void phoneCommand(Phone* p, const std::vector<std::string>& w);
void phoneGone(Phone* p, bool quiet);             // its server ends: with a goodbye from its system, or not

// app side
void appCommand(const std::vector<std::string>& w);
void nvsInit();
