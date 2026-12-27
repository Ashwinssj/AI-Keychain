#include "world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "kernel.h"
#include "log.h"

World world;
Scenario scenario;

Ap* World::ap(const std::string& ssid) {
  for (Ap* a : aps) if (a->ssid == ssid) return a;
  return nullptr;
}
Phone* World::phone(const std::string& name) {
  for (Phone* p : phones) if (p->name == name) return p;
  return nullptr;
}
Phone* World::phoneAt(const std::string& net, const std::string& ip) {
  for (Phone* p : phones) if (p->on && p->net == net && p->ip == ip) return p;
  return nullptr;
}
uint32_t rnd() { world.rnd ^= world.rnd << 13; world.rnd ^= world.rnd >> 17; world.rnd ^= world.rnd << 5; return world.rnd; }

[[noreturn]] static void bad(const std::string& why) { fprintf(stderr, "scenario: %s\n", why.c_str()); exit(2); }

// Words, with "quoted parts" and \t \" \\ \n inside them.
static std::vector<std::string> split(const std::string& line) {
  std::vector<std::string> w;
  std::string cur;
  bool quoted = false, any = false;
  for (size_t i = 0; i < line.size(); i++) {
    char c = line[i];
    if (quoted && c == '\\' && i + 1 < line.size()) {
      c = line[++i];
      cur += c == 't' ? '\t' : c == 'n' ? '\n' : c == 'r' ? '\r' : c;
    } else if (c == '"') { quoted = !quoted; any = true; }
    else if (!quoted && (c == ' ' || c == '\t')) { if (any) w.push_back(cur); cur.clear(); any = false; }
    else if (!quoted && c == '#' && !any) break;
    else { cur += c; any = true; }
  }
  if (any) w.push_back(cur);
  return w;
}

static bool keyValue(const std::string& w, std::string* k, std::string* v) {
  size_t eq = w.find('=');
  *k = w.substr(0, eq);
  *v = eq == std::string::npos ? "" : w.substr(eq + 1);
  return eq != std::string::npos;
}

void worldCommand(const std::vector<std::string>& w) {
  std::string k, v;
  if (w[0] == "ap") {
    Ap* a = world.ap(w.at(1));
    if (!a) { a = new Ap; a->ssid = w[1]; world.aps.push_back(a); }
    for (size_t i = 2; i < w.size(); i++) {
      keyValue(w[i], &k, &v);
      if (k == "on") a->on = true;
      else if (k == "off") a->on = false;
      else if (k == "pass") a->pass = v;
      else if (k == "open") a->open = true;
      else if (k == "hidden") a->hidden = true;
      else if (k == "rssi") a->rssi = atoi(v.c_str());
      else if (k == "ch") a->channel = atoi(v.c_str());
      else if (k == "miss") a->missScans = atoi(v.c_str());
      else if (k == "net") a->net = v;
      else if (k == "gw") a->gw = atoi(v.c_str());
      else if (k == "me") a->me = atoi(v.c_str());
      else if (k == "join") a->joinMs = atoi(v.c_str());
      else if (k == "dhcp") a->dhcpMs = atoi(v.c_str());
      else if (k == "wrong") a->wrongReason = atoi(v.c_str());
      else if (k == "wrongms") a->wrongMs = atoi(v.c_str());
      else if (k == "fail") a->failReason = atoi(v.c_str());
      else if (k == "times") a->failTimes = atoi(v.c_str());
      else if (k == "gwrefuses") a->gwRefuses = atoi(v.c_str());
      else bad("ap: " + w[i]);
    }
    driverApChanged();
  } else if (w[0] == "phone") {
    Phone* p = world.phone(w.at(1));
    if (!p) { p = new Phone; p->name = w[1]; world.phones.push_back(p); }
    phoneCommand(p, w);
  } else if (w[0] == "kick") {
    driverKick(atoi(w.at(1).c_str()));
  } else if (w[0] == "dns") {
    if (w.size() > 2) world.names[w[1]] = w[2]; else world.names.erase(w.at(1));
  } else if (w[0] == "set") {
    for (size_t i = 1; i < w.size(); i++) {
      keyValue(w[i], &k, &v);
      int n = atoi(v.c_str());
      if (k == "dnsms") world.dnsMs = n;
      else if (k == "abortevent") world.abortEvent = n;
      else if (k == "connectscanevent") world.connectScanEvent = n;
      else if (k == "partialscan") world.partialScan = n;
      else if (k == "radiofails") world.radioFails = n;
      else if (k == "eventus") world.eventUs = n;
      else if (k == "closeus") world.closeUs = n;
      else if (k == "sockets") world.maxSockets = n;
      else if (k == "appms") world.appMs = n;
      else if (k == "stepms") sim::netStepMs = n;
      else if (k == "clock") sim::clockOffsetMs = strtoul(v.c_str(), nullptr, 0);
      else if (k == "seed") world.rnd = n * 2654435761u | 1;
      else bad("set: " + w[i]);
    }
  } else if (w[0] == "app") {
    appCommand(w);
  } else if (w[0] == "mark") {
    std::string t;
    for (size_t i = 1; i < w.size(); i++) t += (i > 1 ? " " : "") + w[i];
    logLine("M", "%s", t.c_str());
  } else {
    bad("unknown command " + w[0]);
  }
}

void loadScenario(const char* path) {
  std::ifstream f(path);
  if (!f) bad(std::string("cannot read ") + path);
  std::string line, k, v;
  double base = 0;
  while (std::getline(f, line)) {
    std::vector<std::string> w = split(line);
    if (w.empty()) continue;
    if (w[0] == "at") {                           // "at 12.5 ..." or "at +3 ..." after the previous one
      base = w.at(1)[0] == '+' ? base + atof(w[1].c_str() + 1) : atof(w[1].c_str());
      scenario.commands.push_back({(uint64_t)(base * 1e6 + 0.5), {w.begin() + 2, w.end()}});
    } else if (w[0] == "end") {
      scenario.end = (uint64_t)((w.at(1)[0] == '+' ? base + atof(w[1].c_str() + 1) : atof(w[1].c_str())) * 1e6 + 0.5);
    } else if (w[0] == "nvs" || w[0] == "defaults") {
      for (size_t i = 1; i < w.size(); i++) {
        keyValue(w[i], &k, &v);
        (w[0] == "nvs" ? scenario.nvs : scenario.defaults)[k] = v;
      }
    } else {
      worldCommand(w);
    }
  }
  std::stable_sort(scenario.commands.begin(), scenario.commands.end(), [](const Command& a, const Command& b) { return a.at < b.at; });
}
