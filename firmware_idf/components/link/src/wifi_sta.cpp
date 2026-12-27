#include "wifi_sta.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

namespace {

constexpr char TAG[] = "wifi";
constexpr uint32_t kScanTimeoutMs = 15000;
constexpr EventBits_t kStarted = 1, kScanDone = 2;

esp_netif_t* netif = nullptr;
EventGroupHandle_t bits = nullptr;
void (*lost)(uint8_t) = nullptr;

volatile bool gUp = false;                        // joined and has an address
volatile bool gWanted = false;                    // we asked to be on a network: rejoin after drop-outs
volatile bool gRadio = false;
volatile bool gRejoining = false;                 // after a drop-out: a new attempt is under way
bool gFirstDrop = true;
int8_t gTxPower = 0;                              // 0 = the chip's default

WifiSta::Network gFound[WifiSta::kMaxFound];
volatile int gScan = WifiSta::kScanFailed;
TickType_t gScanAt = 0;

// Drop-outs worth an immediate new attempt (the same list the Arduino core uses). For the others the
// network policy scans again after a few seconds.
bool worthRetrying(uint8_t reason) {
  switch (reason) {
    case WIFI_REASON_UNSPECIFIED:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_AUTH_LEAVE:
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY:
    case WIFI_REASON_ASSOC_TOOMANY:
    case WIFI_REASON_CLASS2_FRAME_FROM_NONAUTH_STA:
    case WIFI_REASON_CLASS3_FRAME_FROM_NONASSOC_STA:
    case WIFI_REASON_ASSOC_NOT_AUTHED:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT:
    case WIFI_REASON_IE_IN_4WAY_DIFFERS:
    case WIFI_REASON_802_1X_AUTH_FAILED:
    case WIFI_REASON_INVALID_PMKID:
    case WIFI_REASON_BEACON_TIMEOUT:
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_CONNECTION_FAIL:
    case WIFI_REASON_AP_TSF_RESET:
    case WIFI_REASON_ROAMING: return true;
    default: return false;
  }
}

void collectScan() {
  int n = 0;
  wifi_ap_record_t ap;
  while (esp_wifi_scan_get_ap_record(&ap) == ESP_OK) {          // frees each record as it is read
    if (n >= WifiSta::kMaxFound) continue;
    memcpy(gFound[n].ssid, ap.ssid, 32);
    gFound[n].ssid[32] = 0;
    gFound[n].rssi = ap.rssi;
    gFound[n].channel = ap.primary;
    n++;
  }
  esp_wifi_clear_ap_list();
  gScan = n;
  xEventGroupSetBits(bits, kScanDone);
}

void onEvent(void*, esp_event_base_t base, int32_t id, void* data) {
  if (base == IP_EVENT) {
    if (id == IP_EVENT_STA_GOT_IP) { gUp = true; gRejoining = false; }
    if (id == IP_EVENT_STA_LOST_IP) gUp = false;
    return;
  }
  switch (id) {
    case WIFI_EVENT_STA_START:
      esp_wifi_set_ps(WIFI_PS_MIN_MODEM);                       // radio naps between beacons
      xEventGroupSetBits(bits, kStarted);
      break;
    case WIFI_EVENT_SCAN_DONE:
      if (gScan == WifiSta::kScanning) collectScan();
      break;
    case WIFI_EVENT_STA_DISCONNECTED: {
      uint8_t reason = ((wifi_event_sta_disconnected_t*)data)->reason;
      bool ours = !gWanted || reason == WIFI_REASON_ASSOC_LEAVE; // we left on purpose
      // The first failure after start is always retried.
      bool again = !ours && (gFirstDrop || worthRetrying(reason)) && gScan != WifiSta::kScanning;
      gRejoining = again;                                        // before gUp: whoever sees "down" must see this too
      gUp = false;
      if (ours) break;
      if (lost) lost(reason);
      gFirstDrop = false;
      if (again && esp_wifi_connect() != ESP_OK) gRejoining = false;
      break;
    }
    default: break;
  }
}

// Where the last scan heard this network best. Joining starts there, which saves searching every channel again.
uint8_t channelOf(const char* ssid) {                            // 0 = not seen: search them all
  for (int i = 0; i < gScan; i++)                                // strongest first
    if (!strncmp(gFound[i].ssid, ssid, sizeof(gFound[i].ssid) - 1)) return gFound[i].channel;
  return 0;
}

bool radioOn() {
  wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();             // buffer counts: see sdkconfig.defaults
  c.nvs_enable = 0;                                              // we keep the networks ourselves
  esp_err_t e = esp_wifi_init(&c);
  if (e == ESP_OK) e = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (e == ESP_OK) e = esp_wifi_set_mode(WIFI_MODE_STA);
  if (e == ESP_OK) e = esp_wifi_start();
  if (e != ESP_OK) { ESP_LOGE(TAG, "radio start failed: %s", esp_err_to_name(e)); return false; }
  if (gTxPower) esp_wifi_set_max_tx_power(gTxPower);
  return xEventGroupWaitBits(bits, kStarted, pdFALSE, pdFALSE, pdMS_TO_TICKS(1000)) & kStarted;
}

bool startScan() {
  wifi_scan_config_t c = {};
  c.show_hidden = true;
  c.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  c.scan_time.active.min = 100;
  c.scan_time.active.max = 300;
  xEventGroupClearBits(bits, kScanDone);
  gScan = WifiSta::kScanning;
  gScanAt = xTaskGetTickCount();
  esp_err_t e = esp_wifi_scan_start(&c, false);
  if (e == ESP_ERR_WIFI_STATE && !gWanted) {                     // an automatic rejoin slipped in: call it off
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(100));
    e = esp_wifi_scan_start(&c, false);
  }
  if (e == ESP_OK) return true;
  ESP_LOGW(TAG, "scan refused: %s", esp_err_to_name(e));
  gScan = WifiSta::kScanFailed;
  return false;
}

}  // namespace

namespace WifiSta {

bool begin(const char* hostname, void (*onLost)(uint8_t)) {        // may be called again after a failure
  if (gRadio) return true;
  lost = onLost;
  if (!netif) {
    bits = xEventGroupCreate();
    if (!bits || esp_netif_init() != ESP_OK) return false;
    esp_err_t e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    netif = esp_netif_create_default_wifi_sta();
    if (!netif) return false;
    esp_netif_set_hostname(netif, hostname);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onEvent, nullptr);
    esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, onEvent, nullptr);
  }
  gRadio = radioOn();
  if (!gRadio) esp_wifi_deinit();
  return gRadio;
}

bool started() { return gRadio; }
bool rejoining() { return gRejoining; }

void join(const char* ssid, const char* password) {
  if (!gRadio) return;
  wifi_config_t c = {};
  memcpy(c.sta.ssid, ssid, strnlen(ssid, sizeof(c.sta.ssid)));   // a full 32 characters have no terminator
  if (password && password[0]) {
    memcpy(c.sta.password, password, strnlen(password, sizeof(c.sta.password)));
    c.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
  }
  c.sta.threshold.rssi = -127;
  c.sta.channel = channelOf(ssid);
  c.sta.scan_method = WIFI_FAST_SCAN;
  c.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  c.sta.pmf_cfg.capable = true;
  if (gUp) leave();
  esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &c);
  memset(&c, 0, sizeof(c));                                      // don't leave the password on the stack
  gWanted = true;
  if (e == ESP_OK) e = esp_wifi_connect();
  if (e != ESP_OK) ESP_LOGW(TAG, "join refused: %s", esp_err_to_name(e));
}

void leave() {
  gWanted = false;
  gUp = false;
  gRejoining = false;
  if (gRadio) esp_wifi_disconnect();
}

void off() {
  if (!gRadio) return;
  leave();
  gRadio = false;
  esp_wifi_stop();
  esp_wifi_deinit();
}

int scan(bool (*goOn)()) {
  if (!gRadio || !startScan()) return kScanFailed;
  while (scanState() == kScanning) {
    xEventGroupWaitBits(bits, kScanDone, pdTRUE, pdFALSE, pdMS_TO_TICKS(100));
    if (goOn && !goOn() && gScan == kScanning) { gScan = kScanFailed; esp_wifi_scan_stop(); }
  }
  return gScan;
}

bool scanStart() { return gRadio && gScan != kScanning && startScan(); }

int scanState() {
  if (gScan == kScanning && xTaskGetTickCount() - gScanAt > pdMS_TO_TICKS(kScanTimeoutMs)) {
    gScan = kScanFailed;
    esp_wifi_scan_stop();
  }
  return gScan;
}

const Network& found(int i) { return gFound[i]; }

bool up() { return gUp; }

int rssi() {
  wifi_ap_record_t ap;
  return gRadio && esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
}

void ssid(char out[33]) {
  wifi_ap_record_t ap;
  out[0] = 0;
  if (!gRadio || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return;
  memcpy(out, ap.ssid, 32);
  out[32] = 0;
}

static void address(char out[16], bool wantGateway) {
  esp_netif_ip_info_t i = {};
  if (netif) esp_netif_get_ip_info(netif, &i);
  snprintf(out, 16, IPSTR, IP2STR(wantGateway ? &i.gw : &i.ip));
}
void ip(char out[16]) { address(out, false); }
void gateway(char out[16]) { address(out, true); }

void mac(char out[18]) {
  uint8_t m[6] = {};
  esp_read_mac(m, ESP_MAC_WIFI_STA);
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

void setTxPower(int8_t quarterDbm) {
  gTxPower = quarterDbm;
  if (gRadio && quarterDbm) esp_wifi_set_max_tx_power(quarterDbm);
}

}  // namespace WifiSta
