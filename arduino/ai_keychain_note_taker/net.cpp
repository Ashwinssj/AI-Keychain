#include "net.h"

#include <Preferences.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include "config.h"

namespace {

struct OutMsg {
  uint8_t kind;       // 1 = audio (binary), 2 = text
  uint16_t len;
  uint8_t data[516];
};

struct WifiNet {
  String ssid, pass;
};

constexpr int kMaxNets = 5;

WebSocketsClient ws;
WiFiUDP udp;
Preferences prefs;
DeviceStatus gStatus;
SemaphoreHandle_t gLock = nullptr;     // guards gNets + prefs

QueueHandle_t outQ = nullptr;          // OutMsg
QueueHandle_t inQ = nullptr;           // char*

WifiNet gNets[kMaxNets];
int gNetCount = 0;
int gBlindIdx = 0;
String gCurSsid;                       // network joined / being joined
String gHost;                          // server we are talking to now
String gSavedHost;                     // last server that actually worked (persisted)

volatile bool gLink = false;
volatile bool gMirror = false;
volatile uint32_t gLinkChanges = 0;
volatile bool gRescan = false;
volatile bool gReconnectWs = false;
volatile bool gNetsDirty = false;      // tell the server our network list

volatile bool gHalt = false, gHalted = false;   // power off requested / done
uint8_t gArt[512];
volatile uint32_t gArtVersion = 0;
volatile bool gArtOn = false;                  // false = current song has no cover -> draw the note icon
uint8_t gFrame[1025];
volatile bool gFramePending = false;
uint32_t gLastFrameMs = 0;

uint32_t gLastStat = 0, gLastProbe = 0, gDownSince = 0, gLastHostSwitch = 0;
uint32_t gNextWifiAttempt = 0;

// diagnostics: which saved networks the last scan saw, and why the last join failed
String gSeenJson = "{}";
String gLastFail = "";
volatile bool gInfoDirty = false;
String gAvoidSsid;              // network that had Wi-Fi but no brain - try others first
String gLastGood;               // the network we were last connected to
String gPrefer;                 // network the user picked ("" = automatic: strongest saved one)
int gPreferMisses = 0;          // scans in a row where the chosen network was not seen
uint32_t gLastPreferCheck = 0;  // on a fallback network: last background look for the chosen one
bool gPreferScanning = false;
uint32_t gAvoidUntil = 0;
volatile bool gExpectDisconnect = false;

void pushIncoming(const char* text, size_t len);
void pushIncoming(const String& s);

const char* reasonText(uint8_t r) {
  switch (r) {
    case 2: case 15: case 202: case 204: return "wrong password?";
    case 201: case 210: case 211: case 212: return "not found (2.4 GHz? in range?)";
    case 203: case 205: return "could not connect";
    case 200: return "signal lost";
    default: return nullptr;
  }
}

void onWifiDisconnected(WiFiEvent_t, WiFiEventInfo_t info) {
  uint8_t r = info.wifi_sta_disconnected.reason;
  if (gExpectDisconnect || r == 8) return;            // we asked for it
  const char* why = reasonText(r);
  if (!why) return;
  String fail = gCurSsid + ": " + String(why);
  if (fail != gLastFail) {
    gLastFail = fail;
    gInfoDirty = true;
    pushIncoming("@WIFI:FAIL " + fail);
  }
}

// --------------------------------------------------------------------------
void pushIncoming(const char* text, size_t len) {
  char* copy = (char*)malloc(len + 1);
  if (!copy) return;
  memcpy(copy, text, len);
  copy[len] = 0;
  if (xQueueSend(inQ, &copy, 0) != pdTRUE) free(copy);
}
void pushIncoming(const String& s) { pushIncoming(s.c_str(), s.length()); }

String jsonEsc(const String& s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') o += '\\';
    if ((uint8_t)c >= 0x20) o += c;
  }
  return o;
}

// ---------------------------------------------------------------- networks
void saveNetsLocked() {
  prefs.putUChar("nn", gNetCount);
  for (int i = 0; i < kMaxNets; i++) {
    String ks = "s" + String(i), kp = "p" + String(i);
    if (i < gNetCount) {
      prefs.putString(ks.c_str(), gNets[i].ssid);
      prefs.putString(kp.c_str(), gNets[i].pass);
    } else {
      prefs.remove(ks.c_str());
      prefs.remove(kp.c_str());
    }
  }
}

bool addNetLocked(const String& ssid, const String& pass) {
  if (!ssid.length() || ssid.length() > 32 || pass.length() > 63) return false;
  for (int i = 0; i < gNetCount; i++) {
    if (gNets[i].ssid == ssid) { gNets[i].pass = pass; saveNetsLocked(); return true; }
  }
  if (gNetCount < kMaxNets) gNetCount++;
  gNets[gNetCount - 1] = {ssid, pass};   // when full, the last slot is replaced
  saveNetsLocked();
  return true;
}

void loadNets() {
  gNetCount = prefs.getUChar("nn", 0);
  if (gNetCount > kMaxNets) gNetCount = 0;
  for (int i = 0; i < gNetCount; i++) {
    gNets[i].ssid = prefs.getString(("s" + String(i)).c_str(), "");
    gNets[i].pass = prefs.getString(("p" + String(i)).c_str(), "");
  }
  if (gNetCount == 0) {
    // First boot of this firmware: migrate the single network of v2.0, else use config.h.
    String s = prefs.getString("ssid", DEFAULT_WIFI_SSID);
    String p = prefs.getString("pass", DEFAULT_WIFI_PASS);
    if (s.length()) addNetLocked(s, p);
  }
  if (strlen(DEFAULT_HOTSPOT_SSID)) {
    bool have = false;
    for (int i = 0; i < gNetCount; i++) have |= gNets[i].ssid == DEFAULT_HOTSPOT_SSID;
    if (!have) addNetLocked(DEFAULT_HOTSPOT_SSID, DEFAULT_HOTSPOT_PASS);
  }
}

String netsJsonLocked() {
  String j = "[";
  for (int i = 0; i < gNetCount; i++) {
    if (i) j += ",";
    j += "\"" + jsonEsc(gNets[i].ssid) + "\"";
  }
  return j + "]";
}

// Scan and join the strongest saved network that is in range.
void connectBest() {
  gExpectDisconnect = true;
  WiFi.disconnect();
  vTaskDelay(pdMS_TO_TICKS(150));            // let the radio settle, or the scan can come back empty
  int n = WiFi.scanNetworks(false, true);
  if (n <= 0) { vTaskDelay(pdMS_TO_TICKS(300)); n = WiFi.scanNetworks(false, true); }
  gExpectDisconnect = false;
  String ssid, pass, avoidPass;
  int bestRssi = -1000;
  bool avoidSeen = false;
  bool avoiding = gAvoidSsid.length() && (int32_t)(gAvoidUntil - millis()) > 0;
  String seen = "{";
  xSemaphoreTake(gLock, portMAX_DELAY);
  for (int j = 0; j < gNetCount; j++) {
    int best = -1000;
    for (int i = 0; i < n; i++) if (WiFi.SSID(i) == gNets[j].ssid && WiFi.RSSI(i) > best) best = WiFi.RSSI(i);
    if (best > -1000) {
      if (seen.length() > 1) seen += ",";
      seen += "\"" + jsonEsc(gNets[j].ssid) + "\":" + String(best);
      if (avoiding && gNets[j].ssid == gAvoidSsid) { avoidSeen = true; avoidPass = gNets[j].pass; continue; }
      if (best > bestRssi) { bestRssi = best; ssid = gNets[j].ssid; pass = gNets[j].pass; }
    }
  }
  if (!ssid.length() && avoidSeen) { ssid = gAvoidSsid; pass = avoidPass; }
  if (gPrefer.length()) {                      // the user's choice wins whenever it is in range
    for (int j = 0; j < gNetCount; j++) {
      if (gNets[j].ssid != gPrefer) continue;
      bool visible = false;
      for (int i = 0; i < n; i++) visible |= WiFi.SSID(i) == gPrefer;
      // Out of range: one blind try (scans can miss it), then fall back to what is visible
      // so the keychain is never stranded. It switches back as soon as the choice is seen again.
      if (visible) gPreferMisses = 0;
      if (visible || gPreferMisses++ < 1) { ssid = gNets[j].ssid; pass = gNets[j].pass; }
    }
  }
  gSeenJson = seen + "}";
  gInfoDirty = true;
  if (!ssid.length() && gNetCount) {
    // Nothing visible (hidden SSID, or the scan missed it). First retry the network that was
    // working a moment ago, then the other saved ones in turn.
    int pick = -1;
    if (gBlindIdx == 0 && gLastGood.length()) {
      for (int j = 0; j < gNetCount; j++) if (gNets[j].ssid == gLastGood) pick = j;
    }
    if (pick < 0) pick = gBlindIdx % gNetCount;
    gBlindIdx++;
    ssid = gNets[pick].ssid;
    pass = gNets[pick].pass;
  } else {
    gBlindIdx = 0;
  }
  xSemaphoreGive(gLock);
  WiFi.scanDelete();
  if (!ssid.length()) return;
  gCurSsid = ssid;
  WiFi.begin(ssid.c_str(), pass.c_str());
  pushIncoming("@WIFI:TRY " + ssid);
}

// ---------------------------------------------------------------- protocol
void sendNets() {
  xSemaphoreTake(gLock, portMAX_DELAY);
  String j = "WIFI:NETS " + netsJsonLocked();
  xSemaphoreGive(gLock);
  ws.sendTXT(j);
}

void sendInfo() {
  String m = "WIFI:INFO {\"seen\":" + gSeenJson + ",\"fail\":\"" + jsonEsc(gLastFail) + "\",\"prefer\":\""
              + jsonEsc(gPrefer) + "\"}";
  ws.sendTXT(m);
}

void sendHello() {
  xSemaphoreTake(gLock, portMAX_DELAY);
  String nets = netsJsonLocked();
  xSemaphoreGive(gLock);
  String m = "HELLO {\"fw\":\"" FW_VERSION "\",\"ip\":\"" + WiFi.localIP().toString() + "\",\"mac\":\"" +
             WiFi.macAddress() + "\",\"rssi\":" + String(WiFi.RSSI()) + ",\"host\":\"" + gHost +
             "\",\"ssid\":\"" + jsonEsc(WiFi.SSID()) + "\",\"gateway\":\"" + WiFi.gatewayIP().toString() +
             "\",\"nets\":" + nets + "}";
  ws.sendTXT(m);
}

void sendStat() {
  char bat[32];
  if (gStatus.batteryPct < 0) snprintf(bat, sizeof(bat), "-1");
  else snprintf(bat, sizeof(bat), "%d,\"vbat\":%.2f", gStatus.batteryPct, gStatus.batteryV);
  char buf[360];
  snprintf(buf, sizeof(buf),
           "STAT {\"rssi\":%d,\"heap\":%u,\"up\":%lu,\"screen\":\"%s\",\"mood\":%u,\"bat\":%s,"
           "\"drop\":%u,\"fw\":\"%s\",\"ip\":\"%s\",\"host\":\"%s\",\"ssid\":\"%s\",\"lmax\":%.1f,\"btn_ms\":%.1f}",
           WiFi.RSSI(), (unsigned)ESP.getFreeHeap(), (unsigned long)(millis() / 1000), gStatus.screen,
           gStatus.mood, bat, (unsigned)gStatus.drops, FW_VERSION, WiFi.localIP().toString().c_str(),
           gHost.c_str(), jsonEsc(WiFi.SSID()).c_str(), gStatus.loopMaxMs, gStatus.btnMs);
  gStatus.loopMaxMs = 0;
  ws.sendTXT(buf);
}

// Wi-Fi management sent by the phone app. Handled in this task; passwords are never
// echoed back, shown on screen or written to the log.
void handleWifiCommand(const char* p, size_t len) {
  String m = String(p).substring(0, len);
  if (m.startsWith("WIFI:ADD:")) {
    String body = m.substring(9);
    int tab = body.indexOf('\t');
    String ssid = tab < 0 ? body : body.substring(0, tab);
    String pass = tab < 0 ? "" : body.substring(tab + 1);
    xSemaphoreTake(gLock, portMAX_DELAY);
    bool ok = addNetLocked(ssid, pass);
    xSemaphoreGive(gLock);
    pushIncoming(ok ? "@NET:ADDED " + ssid : String("@NET:FAIL bad network name/password"));
    sendNets();
  } else if (m.startsWith("WIFI:DEL:")) {
    Net::removeNetwork(m.substring(9));
    sendNets();
  } else if (m == "WIFI:LIST") {
    sendNets();
  } else if (m.startsWith("WIFI:USE:")) {
    Net::useNetwork(m.substring(9));
  }
}

void onWsEvent(WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      gLink = true;
      gLinkChanges++;
      gDownSince = 0;
      if (gHost != gSavedHost) {        // remember the server that worked
        gSavedHost = gHost;
        xSemaphoreTake(gLock, portMAX_DELAY);
        prefs.putString("host", gHost);
        xSemaphoreGive(gLock);
      }
      sendHello();
      sendStat();
      sendInfo();
      pushIncoming("@LINK:1", 7);
      break;
    case WStype_DISCONNECTED:
      if (gLink) {
        gLink = false;
        gLinkChanges++;
        gMirror = false;
        pushIncoming("@LINK:0", 7);
      }
      if (!gDownSince) gDownSince = millis();
      break;
    case WStype_BIN:
      if (length == 513 && payload[0] == 0x03) {    // 64x64 album art from the phone
        memcpy(gArt, payload + 1, 512);
        gArtOn = true;
        gArtVersion++;
      } else if (length == 1 && payload[0] == 0x03) { // this song has no cover
        gArtOn = false;
        gArtVersion++;
      }
      break;
    case WStype_TEXT:
      if (length >= 8 && memcmp(payload, "MIRROR:", 7) == 0) {
        gMirror = payload[7] == '1';
        gLastFrameMs = 0;
        break;
      }
      if (length >= 9 && memcmp(payload, "WIFI:", 5) == 0) {
        handleWifiCommand((const char*)payload, length);
        break;
      }
      pushIncoming((const char*)payload, length);
      break;
    default:
      break;
  }
}

void connectSocket() {
  ws.disconnect();
  ws.begin(gHost.c_str(), SERVER_WS_PORT, "/");
  ws.onEvent(onWsEvent);
  ws.setReconnectInterval(2500);
  ws.enableHeartbeat(10000, 4000, 2);
}

// Find the phone server: UDP discovery first, then the Wi-Fi gateway (on a
// phone hotspot the gateway *is* the phone), then the last server that worked.
void findServer(uint32_t now) {
  int size = udp.parsePacket();
  if (size > 0) {
    char buf[96];
    int n = udp.read(buf, sizeof(buf) - 1);
    buf[n > 0 ? n : 0] = 0;
    if (strncmp(buf, "AIKC!", 5) == 0) {
      String found = udp.remoteIP().toString();
      if (!gLink && found != gHost) {
        gHost = found;
        pushIncoming("@FOUND", 6);
        connectSocket();
      }
    }
  }
  if (gLink || !gDownSince) return;
  if (now - gDownSince > 4000 && now - gLastProbe > 3000) {
    gLastProbe = now;
    udp.beginPacket(IPAddress(255, 255, 255, 255), DISCOVERY_PORT);
    udp.write((const uint8_t*)"AIKC? keychain", 14);
    udp.endPacket();
  }
  if (now - gDownSince > 9000 && now - gLastHostSwitch > 9000) {
    gLastHostSwitch = now;
    String gw = WiFi.gatewayIP().toString();
    String next = gHost;
    if (gHost == gSavedHost && gw != "0.0.0.0" && gw != gSavedHost) next = gw;
    else if (gHost != gSavedHost && gSavedHost.length()) next = gSavedHost;
    if (next != gHost) {
      gHost = next;
      connectSocket();
    }
  }
}

void netTask(void*) {
  WiFi.onEvent(onWifiDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(DEVICE_HOSTNAME);
  WiFi.setAutoReconnect(true);
  bool wifiWasUp = false;
  OutMsg msg;

  for (;;) {
    uint32_t now = millis();
    if (gHalt) {                               // power off: last words, then radio off for good
      for (int i = 0; i < 28 && xQueueReceive(outQ, &msg, 0) == pdTRUE; i++)
        if (gLink && msg.kind == 2) ws.sendTXT((char*)msg.data, msg.len);
      if (gLink) { ws.loop(); vTaskDelay(pdMS_TO_TICKS(80)); }
      gExpectDisconnect = true;
      ws.disconnect();
      udp.stop();
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      gLink = false;
      gHalted = true;
      for (;;) vTaskDelay(portMAX_DELAY);
    }
    if (gRescan) {
      gRescan = false;
      ws.disconnect();
      gExpectDisconnect = true;
      WiFi.disconnect();
      gExpectDisconnect = false;
      gNextWifiAttempt = now;
    }

    bool up = WiFi.status() == WL_CONNECTED;
    if (!up && (int32_t)(now - gNextWifiAttempt) >= 0) {
      connectBest();
      gNextWifiAttempt = millis() + 7000;      // a join normally completes in 2-4 s
    }

    if (up && !wifiWasUp) {
      wifiWasUp = true;
      gCurSsid = WiFi.SSID();
      gLastGood = gCurSsid;
      gBlindIdx = 0;
      if (gLastFail.startsWith(gCurSsid + ":")) { gLastFail = ""; gInfoDirty = true; }
      udp.begin(DISCOVERY_PORT + 1);
      gDownSince = now;
      connectSocket();
      pushIncoming("@WIFI:1 " + gCurSsid);
    } else if (!up && wifiWasUp) {
      wifiWasUp = false;
      udp.stop();
      if (gLink) { gLink = false; gLinkChanges++; pushIncoming("@LINK:0", 7); }
      pushIncoming("@WIFI:0", 7);
      gNextWifiAttempt = now + 2500;   // give auto-reconnect a moment, then rescan
    }

    if (up) {
      if (gReconnectWs) { gReconnectWs = false; connectSocket(); }
      ws.loop();
      findServer(now);
      for (int i = 0; i < 12 && xQueueReceive(outQ, &msg, 0) == pdTRUE; i++) {
        if (!gLink) continue;
        if (msg.kind == 1) ws.sendBIN(msg.data, msg.len);
        else ws.sendTXT((char*)msg.data, msg.len);
      }
      if (gLink && gNetsDirty) { gNetsDirty = false; sendNets(); }
      if (gLink && gInfoDirty) { gInfoDirty = false; sendInfo(); }
      // On a fallback network: once a minute, look for the chosen one in the background and
      // switch to it when it is back. Never while recording or waiting for an answer.
      bool busy = !strcmp(gStatus.screen, "REC") || !strcmp(gStatus.screen, "CHAT_REC") || !strcmp(gStatus.screen, "THINKING");
      if (gPrefer.length() && WiFi.SSID() != gPrefer && !busy) {
        if (!gPreferScanning && now - gLastPreferCheck > 60000) {
          gLastPreferCheck = now;
          gPreferScanning = WiFi.scanNetworks(true, true) == WIFI_SCAN_RUNNING;
        } else if (gPreferScanning) {
          int n = WiFi.scanComplete();
          if (n >= 0 || n == WIFI_SCAN_FAILED) {
            bool seen = false;
            for (int i = 0; i < n; i++) seen |= WiFi.SSID(i) == gPrefer;
            WiFi.scanDelete();
            gPreferScanning = false;
            if (seen) { gPreferMisses = 0; pushIncoming("@WIFI:USE " + gPrefer); gRescan = true; }
          }
        }
      }
      // Wi-Fi works but no brain here for 30 s: try another saved network that is in range.
      if (!gLink && gDownSince && now - gDownSince > 30000 && gNetCount > 1 && !gPrefer.length()) {
        gAvoidSsid = WiFi.SSID();
        gAvoidUntil = now + 120000;
        gDownSince = 0;
        pushIncoming("@WIFI:SWITCH " + gAvoidSsid);
        gExpectDisconnect = true;
        ws.disconnect();
        WiFi.disconnect();
        gExpectDisconnect = false;
        gNextWifiAttempt = now;
        wifiWasUp = false;
        udp.stop();
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
      if (gLink && gFramePending) {
        ws.sendBIN(gFrame, sizeof(gFrame));
        gFramePending = false;
      }
      if (gLink && now - gLastStat >= STAT_INTERVAL_MS) {
        gLastStat = now;
        sendStat();
      }
    } else {
      xQueueReset(outQ);
    }
    vTaskDelay(pdMS_TO_TICKS(up ? 2 : 50));
  }
}

}  // namespace

namespace Net {

void begin() {
  gLock = xSemaphoreCreateMutex();
  prefs.begin("aikc", false);
  loadNets();
  gSavedHost = prefs.getString("host", DEFAULT_SERVER_HOST);
  gHost = gSavedHost;
  outQ = xQueueCreate(28, sizeof(OutMsg));
  inQ = xQueueCreate(16, sizeof(char*));
  gFrame[0] = 0x02;
  xTaskCreate(netTask, "net", 8192, nullptr, 3, nullptr);
}

bool wifiUp() { return WiFi.status() == WL_CONNECTED; }
bool linkUp() { return gLink; }
int rssi() { return wifiUp() ? WiFi.RSSI() : 0; }
String ip() { return wifiUp() ? WiFi.localIP().toString() : String("-"); }
String serverHost() { return gHost; }
String wifiSsid() { return wifiUp() ? WiFi.SSID() : gCurSsid; }
uint32_t linkChanges() { return gLinkChanges; }
DeviceStatus& status() { return gStatus; }
bool mirrorOn() { return gMirror && gLink; }

bool sendText(const char* text) {
  if (!gLink) return false;
  static OutMsg m;   // only called from the main loop
  size_t n = strlen(text);
  if (n > sizeof(m.data)) n = sizeof(m.data);
  m.kind = 2;
  m.len = n;
  memcpy(m.data, text, n);
  return xQueueSend(outQ, &m, pdMS_TO_TICKS(20)) == pdTRUE;
}

void shutdown(const char* reason) {
  char bye[40];
  snprintf(bye, sizeof(bye), "BYE:%s", reason);
  sendText(bye);
  gHalt = true;
  uint32_t t0 = millis();
  while (!gHalted && millis() - t0 < 2500) delay(10);
}

bool sendAudio(const int16_t* pcm, size_t samples) {
  if (!gLink) return false;
  static OutMsg m;   // only called from the mic task
  size_t bytes = samples * 2;
  if (bytes > sizeof(m.data) - 1) bytes = sizeof(m.data) - 1;
  m.kind = 1;
  m.len = bytes + 1;
  m.data[0] = 0x01;
  memcpy(m.data + 1, pcm, bytes);
  return xQueueSend(outQ, &m, 0) == pdTRUE;
}

bool poll(String& out) {
  char* p = nullptr;
  if (xQueueReceive(inQ, &p, 0) != pdTRUE) return false;
  out = p;
  free(p);
  return true;
}

void offerFrame(const uint8_t* buffer) {
  uint32_t now = millis();
  if (!mirrorOn() || gFramePending || now - gLastFrameMs < 120) return;
  gLastFrameMs = now;
  memcpy(gFrame + 1, buffer, 1024);
  gFramePending = true;
}

bool addNetwork(const String& ssid, const String& pass) {
  xSemaphoreTake(gLock, portMAX_DELAY);
  bool ok = addNetLocked(ssid, pass);
  xSemaphoreGive(gLock);
  if (ok) {
    gNetsDirty = true;
    if (!wifiUp()) gNextWifiAttempt = millis();   // try it right away
  }
  return ok;
}

bool removeNetwork(const String& ssid) {
  xSemaphoreTake(gLock, portMAX_DELAY);
  bool ok = false;
  if (gNetCount > 1) {                    // never forget the last network
    for (int i = 0; i < gNetCount; i++) {
      if (gNets[i].ssid == ssid) {
        for (int j = i; j < gNetCount - 1; j++) gNets[j] = gNets[j + 1];
        gNetCount--;
        saveNetsLocked();
        ok = true;
        break;
      }
    }
  }
  xSemaphoreGive(gLock);
  if (ok) gNetsDirty = true;
  return ok;
}

String networkList() {
  xSemaphoreTake(gLock, portMAX_DELAY);
  String s;
  for (int i = 0; i < gNetCount; i++) {
    if (i) s += ", ";
    s += gNets[i].ssid;
  }
  xSemaphoreGive(gLock);
  return s;
}

void rescan() { gRescan = true; }

const uint8_t* musicArt() { return gArt; }
uint32_t musicArtVersion() { return gArtVersion; }
bool musicHasArt() { return gArtOn; }

void useNetwork(const String& ssid) {
  xSemaphoreTake(gLock, portMAX_DELAY);
  bool known = ssid.length() == 0;
  for (int i = 0; i < gNetCount; i++) known |= gNets[i].ssid == ssid;
  xSemaphoreGive(gLock);
  if (!known) { pushIncoming("@NET:FAIL not a saved network"); return; }
  gPrefer = ssid;
  gPreferMisses = 0;
  gAvoidSsid = "";
  gBlindIdx = 0;
  gInfoDirty = true;
  pushIncoming("@WIFI:USE " + (ssid.length() ? ssid : String("Auto")));
  if (ssid.length() == 0 || WiFi.SSID() != ssid || WiFi.status() != WL_CONNECTED) gRescan = true;
}

String preferredNetwork() { return gPrefer; }

/** Next choice for the on-device switch: Auto -> network 1 -> network 2 -> ... -> Auto */
String nextChoice() {
  xSemaphoreTake(gLock, portMAX_DELAY);
  String next = "";
  if (!gPrefer.length()) next = gNetCount ? gNets[0].ssid : "";
  else {
    for (int i = 0; i < gNetCount; i++) {
      if (gNets[i].ssid == gPrefer) { next = i + 1 < gNetCount ? gNets[i + 1].ssid : ""; break; }
    }
  }
  xSemaphoreGive(gLock);
  return next;
}

void setServer(const String& host) {
  gHost = host;
  gSavedHost = host;
  xSemaphoreTake(gLock, portMAX_DELAY);
  prefs.putString("host", host);
  xSemaphoreGive(gLock);
  gReconnectWs = true;
}

}  // namespace Net
