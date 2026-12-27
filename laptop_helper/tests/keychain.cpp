// The keychain's end of the link for tests on the laptop: the real claude.cpp with the real encryption library, driven by
// lines on standard input. Every order is answered with what the keychain sends, what happened, its state, and a dot.
//
//   phone <CC:...>   a message from the phone          key <hex>|OFF     begin             (saved settings: this process)
//   list  open  choose <n>  talk  stoptalk  yes  no  stop  leave  page <n>  shown <key> <0|1>  linkdown  state
#include <Arduino.h>
#include <esp_random.h>
#include <nvs.h>

#include <chrono>
#include <cstdio>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "claude.h"
#include "net.h"

static std::vector<uint8_t> gSaved;
uint32_t millis() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() + 60000;
}
void esp_fill_random(void* to, size_t n) {
  static std::random_device r;
  for (size_t i = 0; i < n; i++) ((uint8_t*)to)[i] = r();
}
esp_err_t nvs_open(const char*, nvs_open_mode_t, nvs_handle_t* h) { *h = 1; return ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t, const char*, void* to, size_t* n) {
  if (gSaved.empty() || gSaved.size() > *n) return ESP_ERR_NVS_NOT_FOUND;
  memcpy(to, gSaved.data(), *n = gSaved.size());
  return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char*, const void* from, size_t n) { gSaved.assign((const uint8_t*)from, (const uint8_t*)from + n); return ESP_OK; }
esp_err_t nvs_erase_key(nvs_handle_t, const char*) { if (gSaved.empty()) return ESP_ERR_NVS_NOT_FOUND; gSaved.clear(); return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}

size_t UsbConsole::write(const uint8_t*, size_t n) { return n; }    // "[claude] L" on the console: nobody reads it here
UsbConsole Serial;

namespace Net {
bool sendText(const char* t) { printf("send %s\n", t); return true; }
}

static std::string json(const char* s) {
  std::string out = "\"";
  for (; *s; s++) {
    if (*s == '"' || *s == '\\') out += '\\', out += *s;
    else if (*s == '\n') out += "\\n";
    else if ((uint8_t)*s < ' ' || (uint8_t)*s > '~') { char b[8]; snprintf(b, sizeof(b), "\\u%04x", (uint8_t)*s); out += b; }
    else out += *s;
  }
  return out + '"';
}
static std::string row(const Claude::Session& s) {
  return "{\"key\":" + json(s.key) + ",\"mark\":\"" + (s.mark ? s.mark : '-') + "\",\"fresh\":" + (s.fresh ? "true" : "false") + ",\"title\":" + json(s.title) + ",\"info\":" + json(s.info) + "}";
}

int main() {
  setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
  std::string line;
  while (std::getline(std::cin, line)) {
    size_t gap = line.find(' ');
    std::string what = line.substr(0, gap), rest = gap == std::string::npos ? "" : line.substr(gap + 1);
    if (what == "phone") {
      Claude::News n = Claude::onPhone(String(rest.c_str()));
      static const char* names[] = {"None", "Off", "Opened", "Ask", "Done", "Failed", "Popup"};
      if (n.what == Claude::Event::Opened && Claude::state().one.fresh) Claude::setPage(1);       // as app.cpp does it
      if (n.what != Claude::Event::None && n.what != Claude::Event::Opened)
        printf("news {\"what\":\"%s\",\"open\":%s,\"key\":%s,\"title\":%s,\"text\":%s}\n", names[(int)n.what], n.open ? "true" : "false",
               json(n.key).c_str(), json(n.title).c_str(), json(n.text).c_str());
      if (n.what == Claude::Event::Done) n.open ? Claude::setPage(1) : Claude::announced(n.key);
    } else if (what == "key") printf("%s\n", Claude::setKey(String(rest.c_str())) ? "saved" : "refused");
    else if (what == "begin") Claude::begin();
    else if (what == "list") Claude::askList();
    else if (what == "open") Claude::open();
    else if (what == "choose") Claude::choose(atoi(rest.c_str()));
    else if (what == "talk") { Claude::talk(); printf("send %s\n", Claude::talkStart().c_str()); Claude::talkOver(); }
    else if (what == "stoptalk") Claude::stopTalking();
    else if (what == "yes" || what == "no") Claude::answerCard(what == "yes");
    else if (what == "stop") Claude::stopWork();
    else if (what == "leave") Claude::leave();
    else if (what == "page") Claude::setPage(atoi(rest.c_str()));
    else if (what == "linkdown") Claude::linkDown();
    else if (what != "state") printf("unknown order\n");
    Claude::loop();
    const Claude::State& s = Claude::state();
    std::string list;
    for (int i = 0; i < s.count; i++) list += (i ? "," : "") + row(s.list[i]);
    printf("state {\"paired\":%s,\"on\":%s,\"listed\":%s,\"at\":%u,\"list\":[%s],\"one\":%s,\"loaded\":%s,\"activity\":%s,\"seconds\":%u,\"answer\":%s,\"page\":%u,\"talking\":%s,\"ticket\":%s,\"words\":%s}\n.\n",
           Claude::paired() ? "true" : "false", s.on ? "true" : "false", s.listed ? "true" : "false", s.at, list.c_str(), row(s.one).c_str(),
           s.loaded ? "true" : "false", json(s.activity).c_str(), (millis() - s.since) / 1000, json(s.answer).c_str(), s.page,
           s.talking ? "true" : "false", json(s.ticket).c_str(), json(s.words).c_str());
    fflush(stdout);
  }
}
