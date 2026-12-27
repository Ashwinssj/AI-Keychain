// The radio: ESP-IDF's esp_wifi / esp_netif / esp_event calls on the scripted world. Timing and event rules
// follow ESP-IDF's docs/en/api-guides/wifi.rst and esp_wifi.h (v5.5):
//  - a scan stays 100 ms on a channel where it hears nobody, else 300 ms; 30 ms more per channel while joined
//  - a scan is refused while joining; a second scan ends the first one with a scan-done event
//  - joining looks for the network first (this scan has no event), stops at the first match
//  - leaving while joined raises a disconnect event with reason 8; a lost router is noticed after 6 s (200)
//  - when the network is lost every TCP connection is aborted; "lost IP" comes 120 s later
#include <assert.h>
#include <string.h>

#include <algorithm>
#include <deque>
#include <vector>

#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_private/wifi_os_adapter.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "kernel.h"
#include "log.h"
#include "world.h"

struct esp_netif_obj {
  bool sta = true;
  std::string hostname;
  esp_netif_ip_info_t ip = {};
  bool lostTimer = false;
  uint64_t lostGen = 0;
};

namespace {

enum St { Idle, Joining, Joined };
const char* kSt[] = {"idle", "joining", "joined"};
bool inited = false, started = false;
wifi_mode_t mode_ = WIFI_MODE_NULL;
wifi_config_t cfg = {};
St st = Idle;
Ap* ap = nullptr;                                 // found, joined
std::string target;                               // being looked for
uint64_t joinGen = 0;                             // a new number cancels every timer of an older join
uint64_t lossGen = 0;
esp_netif_t* sta = nullptr;

bool scanning = false, scanBg = false;
uint64_t scanGen = 0;
std::vector<wifi_ap_record_t> heardNow, list;     // of the running scan, of the finished one
std::vector<Ap*> missed;
int scanId = 0;

struct Handler { esp_event_base_t base; int32_t id; esp_event_handler_t f; void* arg; };
std::vector<Handler> handlers;
struct Posted { esp_event_base_t base; int32_t id; std::vector<uint8_t> data; };
std::deque<Posted> posted;
bool loopRunning = false;

std::string cfgText(const uint8_t* p, size_t max) { return std::string((const char*)p, strnlen((const char*)p, max)); }

void post(esp_event_base_t base, int32_t id, const void* data, size_t n) {
  Posted p{base, id, {(const uint8_t*)data, (const uint8_t*)data + n}};
  sim::after(world.eventUs, [p] { posted.push_back(p); sim::wake(&posted); });
}
void postDisconnected(const std::string& ssid, int reason) {
  wifi_event_sta_disconnected_t e = {};
  memcpy(e.ssid, ssid.data(), std::min<size_t>(ssid.size(), 32));
  e.ssid_len = ssid.size();
  e.reason = reason;
  post(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &e, sizeof(e));
}

// ---- address
void lostIpTimer(bool renew) {
  if (sta->lostTimer && !renew) return;
  sta->lostTimer = true;
  uint64_t gen = ++sta->lostGen;
  sim::after(120'000'000, [gen] {
    if (!sta || gen != sta->lostGen) return;
    sta->lostTimer = false;
    if (sta->ip.ip.addr) return;
    ip_event_got_ip_t e = {};
    e.esp_netif = sta;
    post(IP_EVENT, IP_EVENT_STA_LOST_IP, &e, sizeof(e));
  });
}
void askAddress(uint64_t gen, int ms) {
  sim::after((uint64_t)ms * 1000, [gen] {
    if (gen != joinGen || st != Joined || ap->dhcpMs < 0) return;
    if (!ap->heard()) { askAddress(gen, 1000); return; }
    sta->ip.ip.addr = esp_ip4addr_aton(ap->addr(ap->me).c_str());
    sta->ip.gw.addr = esp_ip4addr_aton(ap->addr(ap->gw).c_str());
    sta->ip.netmask.addr = esp_ip4addr_aton("255.255.255.0");
    logLine("W", "address %s on %s", ap->addr(ap->me).c_str(), ap->ssid.c_str());
    ip_event_got_ip_t e = {};
    e.esp_netif = sta;
    e.ip_info = sta->ip;
    e.ip_changed = true;
    post(IP_EVENT, IP_EVENT_STA_GOT_IP, &e, sizeof(e));
  });
}
void defaultAction(const Posted& p) {             // what esp_wifi/src/wifi_default.c does before anybody else
  if (p.base != WIFI_EVENT || !sta) return;
  if (p.id == WIFI_EVENT_STA_CONNECTED && st == Joined) {
    sta->ip = {};
    lostIpTimer(true);
    if (ap->dhcpMs >= 0) askAddress(joinGen, ap->dhcpMs);
  } else if (p.id == WIFI_EVENT_STA_DISCONNECTED || p.id == WIFI_EVENT_STA_STOP) {
    sta->ip = {};
    lostIpTimer(false);
    socketsNetifDown();
  }
}

void eventTask(void*) {
  for (;;) {
    while (posted.empty()) sim::wait(&posted, sim::kForever);
    Posted p = std::move(posted.front());
    posted.pop_front();
    defaultAction(p);
    std::vector<Handler> now = handlers;
    for (Handler& h : now)
      if (h.base == p.base && (h.id == ESP_EVENT_ANY_ID || h.id == p.id)) h.f(h.arg, p.base, p.id, p.data.data());
  }
}

// ---- joining
void joinFailed(int reason) {
  logLine("W", "failed %s %d", target.c_str(), reason);
  st = Idle;
  ap = nullptr;
  joinGen++;
  postDisconnected(target, reason);
}
void joinFound(uint64_t gen) {
  std::string pass = cfgText(cfg.sta.password, 64);
  if (ap->failTimes > 0) {
    ap->failTimes--;
    int reason = ap->failReason;
    sim::after(1'000'000, [gen, reason] { if (gen == joinGen) joinFailed(reason); });
    return;
  }
  bool right = ap->open || pass == ap->pass;
  sim::after((uint64_t)(right ? ap->joinMs : ap->wrongMs) * 1000, [gen, right] {
    if (gen != joinGen) return;
    if (!ap->heard()) { joinFailed(205); return; }
    if (!right) { joinFailed(ap->wrongReason); return; }
    st = Joined;
    logLine("W", "joined %s", target.c_str());
    wifi_event_sta_connected_t e = {};
    memcpy(e.ssid, target.data(), target.size());
    e.ssid_len = target.size();
    post(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &e, sizeof(e));
  });
}
void lookOnChannel(uint64_t gen, int ch, int failReason) {
  sim::after(180'000, [gen, ch, failReason]() mutable {
    if (gen != joinGen) return;
    Ap* best = nullptr;
    for (Ap* a : world.aps) if (a->ssid == target && a->channel == ch && a->heard() && (!best || a->rssi > best->rssi)) best = a;
    if (best) {
      bool withPass = cfg.sta.password[0];
      if (best->open && withPass && cfg.sta.threshold.authmode > WIFI_AUTH_OPEN) failReason = 211;
      else if (!best->open && !withPass) failReason = 210;
      else { ap = best; joinFound(gen); return; }
    }
    if (ch == 13) joinFailed(failReason);
    else lookOnChannel(gen, ch + 1, failReason);
  });
}
void drop(int reason) {                           // not our idea
  logLine("W", "lost %s %d", target.c_str(), reason);
  st = Idle;
  ap = nullptr;
  joinGen++;
  postDisconnected(target, reason);
}

// ---- scanning
void scanFinished(const char* how, bool complete) {
  scanning = false;
  scanGen++;
  if (complete) {
    for (Ap* a : missed) if (a->missScans > 0) a->missScans--;
    list = heardNow;
  } else {
    list = world.partialScan ? heardNow : std::vector<wifi_ap_record_t>();
  }
  std::stable_sort(list.begin(), list.end(), [](const wifi_ap_record_t& a, const wifi_ap_record_t& b) { return a.rssi > b.rssi; });
  logLine("W", "scan %s, %zu found", how, list.size());
  wifi_event_sta_scan_done_t e = {};
  e.status = complete ? 0 : 1;
  e.number = list.size();
  e.scan_id = scanId;
  post(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, &e, sizeof(e));
}
bool busyChannel(int ch) {
  for (Ap* a : world.aps) if (a->channel == ch && a->heard()) return true;
  return false;
}
void scanChannel(uint64_t gen, int ch) {
  int ms = (busyChannel(ch) ? 300 : 100) + (scanBg ? 30 : 0);
  sim::after((uint64_t)ms * 1000, [gen, ch] {
    if (gen != scanGen) return;
    for (Ap* a : world.aps) {
      if (a->channel != ch || !a->heard()) continue;
      if (a->missScans > 0) { missed.push_back(a); continue; }
      wifi_ap_record_t r = {};
      if (!a->hidden) memcpy(r.ssid, a->ssid.data(), std::min<size_t>(a->ssid.size(), 32));
      r.rssi = a->rssi;
      r.primary = ch;
      r.authmode = a->open ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
      heardNow.push_back(r);
    }
    if (ch == 13) scanFinished("done", true);
    else scanChannel(gen, ch + 1);
  });
}

}  // namespace

// ---------------------------------------------------------------- for the rest of the simulation
void driverApChanged() {
  if (st != Joined || ap->heard()) { lossGen++; return; }
  uint64_t gen = ++lossGen;
  sim::after(6'000'000, [gen] { if (gen == lossGen && st == Joined && !ap->heard()) drop(200); });
}
void driverKick(int reason) { if (st == Joined) drop(reason); }
const Ap* joinedAp() { return st == Joined && sta && sta->ip.ip.addr ? ap : nullptr; }
bool onAir() { const Ap* a = joinedAp(); return a && a->heard(); }
std::string myAddress() { const Ap* a = joinedAp(); return a ? a->addr(a->me) : ""; }
bool backgroundScan() { return scanning && st == Joined; }

// ---------------------------------------------------------------- esp_event
extern "C" {

ESP_EVENT_DEFINE_BASE(WIFI_EVENT);
ESP_EVENT_DEFINE_BASE(IP_EVENT);
wifi_osi_funcs_t g_wifi_osi_funcs;                // these two are only named by WIFI_INIT_CONFIG_DEFAULT
const wpa_crypto_funcs_t g_wifi_default_wpa_crypto_funcs = {};

esp_err_t esp_event_loop_create_default(void) {
  if (loopRunning) return ESP_ERR_INVALID_STATE;
  loopRunning = true;
  xTaskCreate(eventTask, "sys_evt", 4096, nullptr, 20, nullptr);
  return ESP_OK;
}
esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, esp_event_handler_t f, void* arg) {
  handlers.push_back({base, id, f, arg});
  return ESP_OK;
}
esp_err_t esp_event_handler_unregister(esp_event_base_t base, int32_t id, esp_event_handler_t f) {
  for (size_t i = 0; i < handlers.size(); i++)
    if (handlers[i].base == base && handlers[i].id == id && handlers[i].f == f) { handlers.erase(handlers.begin() + i); return ESP_OK; }
  return ESP_ERR_NOT_FOUND;
}
esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t id, esp_event_handler_t f, void* arg, esp_event_handler_instance_t* out) {
  if (out) *out = (void*)f;
  return esp_event_handler_register(base, id, f, arg);
}

// ---------------------------------------------------------------- esp_wifi
esp_err_t esp_wifi_init(const wifi_init_config_t*) {
  sim::sleepUntil(sim::now + 60'000);
  sim::check(!inited, "esp_wifi_init twice");
  inited = true;
  return ESP_OK;
}
esp_err_t esp_wifi_deinit(void) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  if (started) return ESP_ERR_WIFI_NOT_STOPPED;
  inited = false;
  return ESP_OK;
}
esp_err_t esp_wifi_set_storage(wifi_storage_t) { return inited ? ESP_OK : ESP_ERR_WIFI_NOT_INIT; }
esp_err_t esp_wifi_set_mode(wifi_mode_t m) { if (!inited) return ESP_ERR_WIFI_NOT_INIT; mode_ = m; return ESP_OK; }
esp_err_t esp_wifi_get_mode(wifi_mode_t* m) { if (!inited) return ESP_ERR_WIFI_NOT_INIT; *m = mode_; return ESP_OK; }
esp_err_t esp_wifi_start(void) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  sim::sleepUntil(sim::now + 30'000);
  if (world.radioFails > 0) { world.radioFails--; logLine("W", "radio did not start"); return ESP_FAIL; }
  started = true;
  logLine("W", "radio on");
  post(WIFI_EVENT, WIFI_EVENT_STA_START, nullptr, 0);
  return ESP_OK;
}
esp_err_t esp_wifi_stop(void) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  if (!started) return ESP_OK;
  if (st == Joined) postDisconnected(target, 8);
  if (scanning) { scanning = false; scanGen++; }
  st = Idle;
  ap = nullptr;
  joinGen++;
  started = false;
  logLine("W", "radio off");
  post(WIFI_EVENT, WIFI_EVENT_STA_STOP, nullptr, 0);
  sim::sleepUntil(sim::now + 40'000);
  return ESP_OK;
}
esp_err_t esp_wifi_set_config(wifi_interface_t, wifi_config_t* c) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  if (st == Joining) { logLine("W", "config refused: joining"); return ESP_ERR_WIFI_STATE; }
  cfg = *c;
  return ESP_OK;
}
esp_err_t esp_wifi_get_config(wifi_interface_t, wifi_config_t* c) { if (!inited) return ESP_ERR_WIFI_NOT_INIT; *c = cfg; return ESP_OK; }

esp_err_t esp_wifi_connect(void) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  if (!started) return ESP_ERR_WIFI_NOT_STARTED;
  if (st == Joining) { logLine("W", "join refused: already joining"); return ESP_ERR_WIFI_CONN; }
  std::string ssid = cfgText(cfg.sta.ssid, 32);
  sim::check(!ssid.empty(), "joins a network without a name");
  if (st == Joined) { sim::check(false, "joins while joined"); return ESP_ERR_WIFI_CONN; }
  if (scanning) {
    if (world.connectScanEvent) scanFinished("cut short by joining", false);
    else { scanning = false; scanGen++; logLine("W", "scan cut short by joining"); }
  }
  st = Joining;
  target = ssid;
  ap = nullptr;
  logLine("W", "join %s by %s", ssid.c_str(), sim::taskName());
  lookOnChannel(++joinGen, 1, 201);
  return ESP_OK;
}
esp_err_t esp_wifi_disconnect(void) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  if (!started) return ESP_ERR_WIFI_NOT_STARTED;
  St was = st;
  if (was != Idle) logLine("W", "leave %s, was %s", target.c_str(), kSt[was]);
  st = Idle;
  ap = nullptr;
  joinGen++;
  if (was == Joined || (was == Joining && world.abortEvent)) postDisconnected(target, 8);
  return ESP_OK;
}

esp_err_t esp_wifi_scan_start(const wifi_scan_config_t* c, bool block) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  if (!started) return ESP_ERR_WIFI_NOT_STARTED;
  assert(!block);
  assert(c && c->scan_time.active.min == 100 && c->scan_time.active.max == 300 && !c->ssid && !c->channel);
  if (st == Joining) { logLine("W", "scan refused: joining"); return ESP_ERR_WIFI_STATE; }
  if (scanning) scanFinished("overridden", false);
  else list.clear();
  heardNow.clear();
  missed.clear();
  scanning = true;
  scanBg = st == Joined;
  scanId++;
  logLine("W", "scan%s", scanBg ? " in the background" : "");
  scanChannel(++scanGen, 1);
  return ESP_OK;
}
esp_err_t esp_wifi_scan_stop(void) {
  if (!inited) return ESP_ERR_WIFI_NOT_INIT;
  if (!started) return ESP_ERR_WIFI_NOT_STARTED;
  if (scanning) scanFinished("stopped", false);
  return ESP_OK;
}
esp_err_t esp_wifi_scan_get_ap_num(uint16_t* n) { *n = list.size(); return ESP_OK; }
esp_err_t esp_wifi_scan_get_ap_records(uint16_t* n, wifi_ap_record_t* r) {
  *n = std::min<size_t>(*n, list.size());
  std::copy(list.begin(), list.begin() + *n, r);
  list.clear();
  return ESP_OK;
}
esp_err_t esp_wifi_scan_get_ap_record(wifi_ap_record_t* r) {
  if (list.empty()) return ESP_FAIL;
  *r = list.front();
  list.erase(list.begin());
  return ESP_OK;
}
esp_err_t esp_wifi_clear_ap_list(void) { list.clear(); return ESP_OK; }
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t* r) {
  if (st != Joined) return ESP_ERR_WIFI_NOT_CONNECT;
  *r = {};
  memcpy(r->ssid, target.data(), target.size());
  r->rssi = ap->rssi;
  r->primary = ap->channel;
  return ESP_OK;
}
esp_err_t esp_wifi_set_ps(wifi_ps_type_t) { return ESP_OK; }
esp_err_t esp_wifi_set_max_tx_power(int8_t) { return started ? ESP_OK : ESP_ERR_WIFI_NOT_STARTED; }
esp_err_t esp_wifi_get_mac(wifi_interface_t, uint8_t m[6]) { static const uint8_t k[6] = {0x02, 0, 0, 0xAA, 0xBB, 0xCC}; memcpy(m, k, 6); return ESP_OK; }
esp_err_t esp_read_mac(uint8_t* m, esp_mac_type_t) { return esp_wifi_get_mac(WIFI_IF_STA, m); }
esp_err_t esp_base_mac_addr_get(uint8_t* m) { return esp_wifi_get_mac(WIFI_IF_STA, m); }
const char* esp_err_to_name(esp_err_t e) {
  static char b[16];
  snprintf(b, sizeof(b), "0x%x", e);
  return b;
}

// ---------------------------------------------------------------- esp_netif
esp_err_t esp_netif_init(void) { return ESP_OK; }
esp_netif_t* esp_netif_create_default_wifi_sta(void) { assert(!sta); return sta = new esp_netif_obj; }
esp_err_t esp_netif_set_hostname(esp_netif_t* n, const char* h) { n->hostname = h; logLine("W", "name %s", h); return ESP_OK; }
esp_err_t esp_netif_get_ip_info(esp_netif_t* n, esp_netif_ip_info_t* i) { *i = n->ip; return ESP_OK; }
uint32_t esp_ip4addr_aton(const char* a) {
  unsigned b[4] = {};
  sscanf(a, "%u.%u.%u.%u", b, b + 1, b + 2, b + 3);
  return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

}  // extern "C"

#ifdef OLD_FIRMWARE
// ---------------------------------------------------------------- only the Arduino core asks for these
esp_netif_t* driverNetif() { return sta; }
extern "C" {
void phy_bbpll_en_usb(bool) {}
void esp_netif_destroy_default_wifi(void* n) { if (n == sta) sta = nullptr; delete (esp_netif_obj*)n; }
void esp_netif_destroy(esp_netif_t* n) { if (n == sta) sta = nullptr; delete n; }
esp_netif_t* esp_netif_create_default_wifi_ap(void) { esp_netif_obj* n = new esp_netif_obj; n->sta = false; return n; }
int32_t esp_netif_get_event_id(esp_netif_t*, esp_netif_ip_event_type_t t) { return t == ESP_NETIF_IP_EVENT_GOT_IP ? IP_EVENT_STA_GOT_IP : IP_EVENT_STA_LOST_IP; }
esp_netif_flags_t esp_netif_get_flags(esp_netif_t*) { return ESP_NETIF_DHCP_CLIENT; }
esp_err_t esp_netif_dhcpc_stop(esp_netif_t*) { return ESP_OK; }
esp_err_t esp_netif_dhcpc_start(esp_netif_t*) { return ESP_OK; }
esp_err_t esp_netif_set_ip_info(esp_netif_t*, const esp_netif_ip_info_t* i) { sim::check(!i->ip.addr, "sets an address by hand"); return ESP_OK; }
esp_err_t esp_netif_set_dns_info(esp_netif_t*, esp_netif_dns_type_t, esp_netif_dns_info_t*) { return ESP_OK; }
esp_err_t esp_netif_get_mac(esp_netif_t*, uint8_t m[]) { return esp_wifi_get_mac(WIFI_IF_STA, m); }
esp_err_t esp_wifi_get_protocol(wifi_interface_t, uint8_t* p) { *p = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N; return ESP_OK; }
}
#endif
