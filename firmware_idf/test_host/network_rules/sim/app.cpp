// The rest of the keychain, as far as the network code can tell: the main loop (reads messages, shows
// states, sends texts and mirror frames), the microphone task (one 256-sample chunk every 16 ms) and the
// user. The same for both firmwares; it only uses net.h.
#include <Arduino.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <deque>
#include <string>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "kernel.h"
#include "log.h"
#include "net.h"
#include "world.h"

void nvsReport();
int socketsOpen();
void glueBegin();                                 // opens the settings the way main.cpp does
void glueReport();

namespace {

std::deque<std::vector<std::string>> todo;        // what the user does, done by the main loop
bool recording = false, waitLink = false, frames = false, off = false;
char wake_;
char micWake;
uint32_t chunk = 0;
uint32_t refused = 0;

struct Seen {                                     // last state written to the log
  bool wifi = false, link = false, mirror = false, art = false;
  uint32_t changes = 0, artVersion = 0;
  std::string ssid = "?", host = "?", prefer = "?", ip = "?", nets = "?";
} seen;

void changed(const char* what, std::string* old, const String& now) {
  if (*old == now.c_str()) return;
  *old = now.c_str();
  logLine("S", "%s %s", what, now.c_str());
}
void changed(const char* what, bool* old, bool now) {
  if (*old == now) return;
  *old = now;
  logLine("S", "%s %d", what, now);
}

void look() {
  changed("wifi", &seen.wifi, Net::wifiUp());
  changed("link", &seen.link, Net::linkUp());
  changed("network", &seen.ssid, Net::wifiSsid());
  changed("ip", &seen.ip, Net::ip());
  changed("host", &seen.host, Net::serverHost());
  changed("choice", &seen.prefer, Net::preferredNetwork());
  changed("saved", &seen.nets, Net::networkList());
  changed("mirror", &seen.mirror, Net::mirrorOn());
  if (seen.changes != Net::linkChanges()) { seen.changes = Net::linkChanges(); logLine("S", "changes %u", seen.changes); }
  if (seen.artVersion != Net::musicArtVersion()) {
    seen.artVersion = Net::musicArtVersion();
    uint32_t sum = 0;
    if (Net::musicHasArt()) for (int i = 0; i < 512; i++) sum = sum * 31 + Net::musicArt()[i];
    logLine("S", "art %u %s %08x", seen.artVersion, Net::musicHasArt() ? "cover" : "none", sum);
  }
}

void send(const std::string& t) {
  uint64_t t0 = sim::now;
  bool ok = Net::sendText(t.c_str());
  std::string shown = t.size() > 60 ? t.substr(0, 60) + "... " + std::to_string(t.size()) : t;
  logLine("U", "say %s -> %s%s", shown.c_str(), ok ? "queued" : "refused", sim::now - t0 > 1000 ? " (waited)" : "");
}

void message(const String& m) {
  std::string shown = m.c_str();
  if (shown.size() > 120) shown = shown.substr(0, 60) + "... " + std::to_string(shown.size());
  logLine("A", "%s", shown.c_str());
  if (m == "@LINK:0" && recording) waitLink = true;
  if (m == "@LINK:1" && recording && waitLink) { waitLink = false; send("REC:CONTINUE:NOTE"); }
}

void act(const std::vector<std::string>& w) {
  const std::string& c = w.at(1);
  auto arg = [&](size_t i) { return i < w.size() ? w[i] : std::string(); };
  if (c == "add") logLine("U", "add %s -> %d", arg(2).c_str(), Net::addNetwork(arg(2).c_str(), arg(3).c_str()));
  else if (c == "remove") logLine("U", "remove %s -> %d", arg(2).c_str(), Net::removeNetwork(arg(2).c_str()));
  else if (c == "use") { logLine("U", "use %s", arg(2).c_str()); Net::useNetwork(arg(2).c_str()); }
  else if (c == "next") { String n = Net::nextChoice(); logLine("U", "next choice %s", n.c_str()); Net::useNetwork(n); }
  else if (c == "rescan") { logLine("U", "rescan"); Net::rescan(); }
  else if (c == "server") { logLine("U", "server %s", arg(2).c_str()); Net::setServer(arg(2).c_str()); }
  else if (c == "say") send(arg(2));
  else if (c == "long") send("LONG:" + std::string(atoi(arg(2).c_str()) - 5, 'b'));
  else if (c == "burst") for (int i = 0; i < atoi(arg(2).c_str()); i++) send("BURST:" + std::to_string(i));
  else if (c == "screen") Net::status().screen = strdup(arg(2).c_str());
  else if (c == "battery") { Net::status().batteryPct = atoi(arg(2).c_str()); Net::status().batteryV = atof(arg(3).c_str()); }
  else if (c == "frames") frames = arg(2) != "off";
  else if (c == "rec") {
    recording = arg(2) != "off";
    waitLink = false;
    Net::status().screen = recording ? "REC" : "NOTE";
    send(recording ? "REC:START:NOTE" : "REC:END");
    if (recording) sim::wake(&micWake);
    else { logLine("U", "chunks %u, refused %u", chunk, refused); chunk = refused = 0; }
  } else if (c == "shutdown") {
    uint64_t t0 = sim::now;
    Net::shutdown(arg(2).c_str());
    logLine("U", "shut down in %.3f s, wifi %d link %d sockets %d", (sim::now - t0) / 1e6, Net::wifiUp(), Net::linkUp(), socketsOpen());
    off = true;
  } else {
    fprintf(stderr, "scenario: app %s\n", c.c_str());
    exit(2);
  }
}

void mainLoop(void*) {
  glueBegin();
  Net::begin();
  Net::status().screen = "NOTE";
  for (;;) {
    while (!todo.empty() && !off) { act(todo.front()); todo.pop_front(); }
    String m;
    for (int i = 0; i < 6 && !off && Net::poll(m); i++) message(m);
    if (!off) look();
    if (frames && !off) { static uint8_t buffer[1024]; buffer[0]++; Net::offerFrame(buffer); }
    sim::wait(&wake_, (sim::now / 1000 + world.appMs) * 1000);
  }
}

void microphone(void*) {
  static int16_t pcm[256];
  for (;;) {
    while (!recording) sim::wait(&micWake, sim::kForever);
    sim::sleepUntil(sim::now + 16'000);
    if (!recording) continue;
    uint32_t n = ++chunk;
    memcpy(pcm, &n, 4);
    if (!Net::sendAudio(pcm, 256)) refused++;
  }
}

int runScenario(const char* in, const char* out) {
  loadScenario(in);
  logOpen(out);
  nvsInit();
  xTaskCreate(mainLoop, "main", 8192, nullptr, 1, nullptr);
  xTaskCreate(microphone, "mic", 4096, nullptr, 5, nullptr);
  for (Command& c : scenario.commands) sim::at(c.at, [&c] { worldCommand(c.words); });
  sim::run(scenario.end);
  phonesReport();
  glueReport();
  nvsReport();
  logLine("E", "wifi %d link %d network %s host %s sockets %d", Net::wifiUp(), Net::linkUp(), Net::wifiSsid().c_str(), Net::serverHost().c_str(), socketsOpen());
  logClose();
  return 0;
}

}  // namespace

void appCommand(const std::vector<std::string>& w) { todo.push_back(w); sim::wake(&wake_); }

// config.h's DEFAULT_* values come from the scenario (never the real ones).
const char* simDefault(const char* name) {
  auto it = scenario.defaults.find(name);
  return it == scenario.defaults.end() ? "" : it->second.c_str();
}

// Usage: program <scenario> <log> [<scenario> <log> ...]. One process per scenario: net.cpp starts from zero.
int main(int argc, char** argv) {
  int bad = 0;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (argc == 3) return runScenario(argv[i], argv[i + 1]);
    pid_t pid = fork();
    if (!pid) { int r = runScenario(argv[i], argv[i + 1]); fflush(nullptr); _exit(r); }
    int st = 0;
    waitpid(pid, &st, 0);
    if (st) { bad++; fprintf(stderr, "%s: status %x\n", argv[i], st); }
  }
  return bad ? 1 : 0;
}
