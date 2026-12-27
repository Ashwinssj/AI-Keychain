// Wi-Fi, the link to the phone and discovery, in one task ("net"). Same rules and messages as the Arduino
// version (arduino/ai_keychain_note_taker/net.cpp), on native ESP-IDF drivers.
//
// Differences on purpose:
//  - nothing in this task waits for a server that isn't there any more (connecting is non-blocking);
//  - a short drop of the phone link no longer makes the keychain leave the Wi-Fi: the Arduino version
//    compared a time stamp with an older "now", which wrapped around and looked like "no phone for ages";
//  - everything two tasks share (names, addresses) is behind a lock.
#include "net.h"

#include <lwip/sockets.h>

#include "boot_guard.h"
#include "config.h"
#include "settings.h"
#include "supervisor.h"
#include "wifi_sta.h"
#include "ws_client.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace {

struct OutMsg {
  uint8_t kind;                          // 1 = audio (binary), 2 = text
  uint16_t len;
  uint8_t data[516];
};
struct WifiNet {
  String ssid, pass;
};

constexpr int kMaxNets = 5;
constexpr int kOutSlots = 38, kInSlots = 20;
constexpr int kTextSlots = 10;                   // of kOutSlots, kept free of audio: "REC:END" must get through
constexpr int kCommandSlots = 8;                 // of those, kept free of diagnostics ("EVT ...")
constexpr uint32_t kJoinRetryMs = 7000;          // a join normally completes in 2-4 s
constexpr uint32_t kRejoinGraceMs = 4000;        // after a drop-out the driver tries the same network first, no scan
constexpr uint32_t kProbeAfterMs = 4000, kProbeEveryMs = 3000;      // discovery broadcasts
constexpr uint32_t kOtherHostAfterMs = 9000;     // then alternate between gateway and last good server
constexpr uint32_t kOtherWifiAfterMs = 30000;    // Wi-Fi works but no phone here: try another network
constexpr uint32_t kAvoidMs = 120000, kPreferCheckMs = 60000;

WsClient ws;
QueueHandle_t outQ = nullptr;            // OutMsg
QueueHandle_t inQ = nullptr;             // char*

// ---- shared between tasks: take Lock ----
SemaphoreHandle_t gMutex = nullptr;
struct Lock {
  Lock() { xSemaphoreTakeRecursive(gMutex, portMAX_DELAY); }
  ~Lock() { xSemaphoreGiveRecursive(gMutex); }
};
WifiNet gNets[kMaxNets];
int gNetCount = 0;
String gCurSsid;                         // network joined / being joined
String gHost;                            // server we are talking to now
String gSavedHost;                       // last server that actually worked (kept in flash)
String gPrefer;                          // network the user picked ("" = automatic: strongest saved one)
String gAvoidSsid;                       // network that had Wi-Fi but no phone: try others first
int gPreferMisses = 0;                   // scans in a row where the chosen network was not seen
int gBlindIdx = 0;
DeviceStatus gStatus;

// ---- flags, written by one side and read by the other ----
volatile bool gLink = false, gMirror = false;
volatile uint32_t gLinkChanges = 0;
volatile bool gRescan = false, gReconnectWs = false, gNetsDirty = false, gInfoDirty = false, gJoinNow = false;
volatile bool gHalt = false, gHalted = false;    // power off requested / done
volatile bool gExpectDrop = false;
volatile uint8_t gDropReason = 0;                // why Wi-Fi dropped, noted by the event task

uint8_t gArt[512];
volatile uint32_t gArtVersion = 0;
volatile bool gArtOn = false;                    // false = current song has no cover -> draw the note icon
uint8_t gFrame[1025];
volatile bool gFramePending = false;
volatile uint32_t gLastFrameMs = 0;

// ---- only used by the net task ----
int gUdp = -1;
uint32_t gLastStat = 0, gLastProbe = 0, gDownSince = 0, gLastHostSwitch = 0, gFoundAt = 0;
uint32_t gNextJoin = 0, gAvoidUntil = 0, gLastPreferCheck = 0;
bool gPreferScanning = false;
bool gOneTry = false;                            // joining a network that no scan has just seen: if it isn't there, scan at once
String gSeenJson = "{}", gLastFail;              // diagnostics for the app
String gLastGood;                                // the network we were last connected to

// Time since t, measured now. (Never against a "now" taken earlier: that wraps around.)
uint32_t ago(uint32_t t) { return millis() - t; }
uint32_t stamp() { uint32_t t = millis(); return t ? t : 1; }   // 0 means "not set"
bool due(uint32_t t) { return (int32_t)(millis() - t) >= 0; }

String mySsid() { char s[33]; WifiSta::ssid(s); return s; }
String myIp() { char s[16]; WifiSta::ip(s); return s; }
String myGateway() { char s[16]; WifiSta::gateway(s); return s; }

// --------------------------------------------------------------------------
void pushIncoming(const char* text, size_t len) {
  char* copy = (char*)malloc(len + 1);
  if (!copy) return;
  memcpy(copy, text, len);
  copy[len] = 0;
  if (xQueueSend(inQ, &copy, 0) != pdTRUE) free(copy);
}
void pushIncoming(const String& s) { pushIncoming(s.c_str(), s.length()); }

// Every message may wait up to 5 s for a slow network. That is not a hang: hence the feeding before each one.
void sendText(const String& s) { Supervisor::feedThisTask(); ws.sendText(s.c_str(), s.length()); }

String jsonEsc(const String& s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') o += '\\';
    if ((uint8_t)c >= 0x20) o += c;
  }
  return o;
}

// ---------------------------------------------------------------- saved networks
int netIndex(const String& ssid) {
  for (int i = 0; i < gNetCount; i++) if (gNets[i].ssid == ssid) return i;
  return -1;
}

void saveNets() {
  for (int i = 0; i < kMaxNets; i++) {
    String ks = "s" + String(i), kp = "p" + String(i);
    if (i < gNetCount) {
      Settings::putText(ks.c_str(), gNets[i].ssid);
      Settings::putText(kp.c_str(), gNets[i].pass);
    } else {
      Settings::forget(ks.c_str());
      Settings::forget(kp.c_str());
    }
  }
  Settings::putByte("nn", gNetCount);
}

void dropLostChoice() {                          // the chosen network is no longer saved: automatic again
  if (!gPrefer.length() || netIndex(gPrefer) >= 0) return;
  gPrefer = "";
  gInfoDirty = true;
}

bool addNet(const String& ssid, const String& pass) {
  if (!ssid.length() || ssid.length() > 32 || pass.length() > 63) return false;
  int i = netIndex(ssid);
  if (i < 0) {
    if (gNetCount < kMaxNets) gNetCount++;
    i = gNetCount - 1;                           // when full, the last slot is replaced
  }
  gNets[i] = {ssid, pass};
  saveNets();
  dropLostChoice();
  return true;
}

void loadNets() {
  int n = Settings::getByte("nn", 0);
  if (n > kMaxNets) n = 0;
  gNetCount = 0;
  for (int i = 0; i < n; i++) {
    WifiNet w = {Settings::getText(("s" + String(i)).c_str(), ""), Settings::getText(("p" + String(i)).c_str(), "")};
    if (w.ssid.length()) gNets[gNetCount++] = w;
  }
  if (gNetCount == 0) {                          // first start: the single network of v2.0, else config.h
    String s = Settings::getText("ssid", DEFAULT_WIFI_SSID);
    String p = Settings::getText("pass", DEFAULT_WIFI_PASS);
    if (s.length()) addNet(s, p);
  }
  if (strlen(DEFAULT_HOTSPOT_SSID) && netIndex(DEFAULT_HOTSPOT_SSID) < 0) addNet(DEFAULT_HOTSPOT_SSID, DEFAULT_HOTSPOT_PASS);
}

String netsJson() {
  Lock l;
  String j = "[";
  for (int i = 0; i < gNetCount; i++) {
    if (i) j += ",";
    j += "\"" + jsonEsc(gNets[i].ssid) + "\"";
  }
  return j + "]";
}

// ---------------------------------------------------------------- choosing a network
int strongest(const String& ssid, int found) {   // its best signal in the last scan, -1000 = not seen
  int best = -1000;
  for (int i = 0; i < found; i++) {
    const WifiSta::Network& n = WifiSta::found(i);
    if (n.rssi > best && ssid == n.ssid) best = n.rssi;
  }
  return best;
}

bool keepScanning() { Supervisor::feedThisTask(); return !gHalt; }

// Scan and join the strongest saved network that is in range.
void connectBest() {
  gOneTry = false;
  gExpectDrop = true;
  WifiSta::leave();
  vTaskDelay(pdMS_TO_TICKS(150));                // let the radio settle, or the scan can come back empty
  int n = WifiSta::scan(keepScanning);
  if (n <= 0 && !gHalt) { vTaskDelay(pdMS_TO_TICKS(300)); n = WifiSta::scan(keepScanning); }
  gExpectDrop = false;
  if (gHalt) return;

  String ssid, pass, avoidPass;
  {
    Lock l;
    int bestRssi = -1000;
    bool avoidSeen = false;
    bool avoiding = gAvoidSsid.length() && !due(gAvoidUntil);
    String seen = "{";
    for (int j = 0; j < gNetCount; j++) {
      int rssi = strongest(gNets[j].ssid, n);
      if (rssi == -1000) continue;
      if (seen.length() > 1) seen += ",";
      seen += "\"" + jsonEsc(gNets[j].ssid) + "\":" + String(rssi);
      if (avoiding && gNets[j].ssid == gAvoidSsid) { avoidSeen = true; avoidPass = gNets[j].pass; continue; }
      if (rssi > bestRssi) { bestRssi = rssi; ssid = gNets[j].ssid; pass = gNets[j].pass; }
    }
    if (!ssid.length() && avoidSeen) { ssid = gAvoidSsid; pass = avoidPass; }
    int chosen = gPrefer.length() ? netIndex(gPrefer) : -1;
    if (chosen >= 0) {                           // the user's choice wins whenever it is in range
      // Out of range: one blind try (scans can miss it), then fall back to what is visible
      // so the keychain is never stranded. It switches back as soon as the choice is seen again.
      bool visible = strongest(gPrefer, n) > -1000;
      if (visible) gPreferMisses = 0;
      else gOneTry = gPreferMisses++ < 1;
      if (visible || gOneTry) { ssid = gNets[chosen].ssid; pass = gNets[chosen].pass; }
    }
    gSeenJson = seen + "}";
    gInfoDirty = true;
    if (!ssid.length() && gNetCount) {
      // Nothing visible (hidden SSID, or the scan missed it). First retry the network that was
      // working a moment ago, then the other saved ones in turn.
      int pick = gBlindIdx == 0 && gLastGood.length() ? netIndex(gLastGood) : -1;
      if (pick < 0) pick = gBlindIdx % gNetCount;
      gBlindIdx++;
      ssid = gNets[pick].ssid;
      pass = gNets[pick].pass;
    } else {
      gBlindIdx = 0;
    }
    if (!ssid.length()) return;
    gCurSsid = ssid;
  }
  WifiSta::join(ssid.c_str(), pass.c_str());
  pushIncoming("@WIFI:TRY " + ssid);
}

// Runs in the system event task: only takes a note. The net task turns it into a message.
void onWifiDrop(uint8_t reason) { if (!gExpectDrop) gDropReason = reason; }

void reportDrop(uint8_t reason) {
  const char* why;
  switch (reason) {
    case 2: case 15: case 202: case 204: why = "wrong password?"; break;
    case 201: case 210: case 211: case 212: why = "not found (2.4 GHz? in range?)"; break;
    case 203: case 205: why = "could not connect"; break;
    case 200: why = "signal lost"; break;
    default: return;
  }
  String fail;
  { Lock l; fail = gCurSsid + ": " + why; }
  if (fail == gLastFail) return;
  gLastFail = fail;
  gInfoDirty = true;
  pushIncoming("@WIFI:FAIL " + fail);
}

// ---------------------------------------------------------------- messages to the phone
void sendNets() { sendText("WIFI:NETS " + netsJson()); }

void sendInfo() {
  sendText("WIFI:INFO {\"seen\":" + gSeenJson + ",\"fail\":\"" + jsonEsc(gLastFail) + "\",\"prefer\":\"" +
           jsonEsc(Net::preferredNetwork()) + "\"}");
}

void sendHello() {
  char mac[18];
  WifiSta::mac(mac);
  sendText("HELLO {\"fw\":\"" FW_VERSION "\",\"ip\":\"" + myIp() + "\",\"mac\":\"" + mac + "\",\"rssi\":" +
           String(WifiSta::rssi()) + ",\"host\":\"" + Net::serverHost() + "\",\"ssid\":\"" + jsonEsc(mySsid()) +
           "\",\"gateway\":\"" + myGateway() + "\",\"nets\":" + netsJson() + "," + BootGuard::json() + "}");
}

void sendStat() {
  char bat[32];
  if (gStatus.batteryPct < 0) snprintf(bat, sizeof(bat), "-1");
  else snprintf(bat, sizeof(bat), "%d,\"vbat\":%.2f", gStatus.batteryPct, gStatus.batteryV);
  char buf[400];
  int n = snprintf(buf, sizeof(buf),
                   "STAT {\"rssi\":%d,\"heap\":%u,\"up\":%lu,\"screen\":\"%s\",\"mood\":%u,\"bat\":%s,"
                   "\"drop\":%u,\"fw\":\"%s\",\"ip\":\"%s\",\"host\":\"%s\",\"ssid\":\"%s\",\"lmax\":%.1f,\"btn_ms\":%.1f}",
                   WifiSta::rssi(), (unsigned)ESP.getFreeHeap(), (unsigned long)(millis() / 1000), gStatus.screen,
                   gStatus.mood, bat, (unsigned)gStatus.drops, FW_VERSION, myIp().c_str(), Net::serverHost().c_str(),
                   jsonEsc(mySsid()).c_str(), gStatus.loopMaxMs, gStatus.btnMs);
  gStatus.loopMaxMs = 0;
  Supervisor::feedThisTask();
  if (n > 0) ws.sendText(buf, min(n, (int)sizeof(buf) - 1));
}

// Wi-Fi management sent by the phone app. Passwords are never echoed back, shown or logged.
void handleWifiCommand(const String& m) {
  if (m.startsWith("WIFI:ADD:")) {
    String body = m.substring(9);
    int tab = body.indexOf('\t');
    String ssid = tab < 0 ? body : body.substring(0, tab);
    String pass = tab < 0 ? String("") : body.substring(tab + 1);
    bool ok;
    { Lock l; ok = addNet(ssid, pass); }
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

void linkLost() {
  if (gLink) {
    gLink = false;
    gLinkChanges = gLinkChanges + 1;
    gMirror = false;
    pushIncoming("@LINK:0", 7);
  }
  if (!gDownSince) gDownSince = stamp();
}

void onWsEvent(WsClient::Event event, const uint8_t* data, size_t length) {
  const char* text = (const char*)data;
  switch (event) {
    case WsClient::Event::Connected: {
      gLink = true;
      gLinkChanges = gLinkChanges + 1;
      gDownSince = 0;
      {
        Lock l;
        if (gHost != gSavedHost) {               // remember the server that worked
          gSavedHost = gHost;
          Settings::putText("host", gHost);
        }
      }
      sendHello();
      sendStat();
      sendInfo();
      if (gLink) pushIncoming("@LINK:1", 7);     // if it broke during the greeting, "@LINK:0" is already on its way
      break;
    }
    case WsClient::Event::Disconnected: linkLost(); break;
    case WsClient::Event::Binary:
      if (length == 513 && data[0] == 0x03) {    // 64x64 album art from the phone
        memcpy(gArt, data + 1, 512);
        gArtOn = true;
        gArtVersion = gArtVersion + 1;
      } else if (length == 1 && data[0] == 0x03) {  // this song has no cover
        gArtOn = false;
        gArtVersion = gArtVersion + 1;
      }
      break;
    case WsClient::Event::Text:
      if (length >= 8 && !memcmp(text, "MIRROR:", 7)) {
        gMirror = text[7] == '1';
        gLastFrameMs = 0;
      } else if (length >= 9 && !memcmp(text, "WIFI:", 5)) {
        handleWifiCommand(String(text, length));
      } else {
        pushIncoming(text, length);
      }
      break;
  }
}

void connectSocket() {
  ws.stop();
  String host = Net::serverHost();
  ws.setReconnectInterval(2500);
  ws.setHeartbeat(10000, 4000, 2);
  ws.begin(host.c_str(), SERVER_WS_PORT, "/", onWsEvent);
}

// ---------------------------------------------------------------- finding the phone
void openDiscovery() {
  if (gUdp >= 0) return;
  gUdp = socket(AF_INET, SOCK_DGRAM, 0);
  if (gUdp < 0) return;
  int yes = 1;
  setsockopt(gUdp, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  setsockopt(gUdp, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
  fcntl(gUdp, F_SETFL, O_NONBLOCK);
  sockaddr_in me = {};
  me.sin_family = AF_INET;
  me.sin_port = htons(DISCOVERY_PORT + 1);
  if (bind(gUdp, (sockaddr*)&me, sizeof(me))) { close(gUdp); gUdp = -1; }
}
void closeDiscovery() { if (gUdp >= 0) close(gUdp); gUdp = -1; }

// Discovery first, then the Wi-Fi gateway (on a phone hotspot the gateway *is* the phone), then the
// last server that worked.
void findServer() {
  if (gUdp >= 0) {
    char buf[96];
    sockaddr_in from = {};
    socklen_t size = sizeof(from);
    int n = recvfrom(gUdp, buf, sizeof(buf) - 1, 0, (sockaddr*)&from, &size);
    if (n >= 5 && !memcmp(buf, "AIKC!", 5)) {
      char ip[16];
      inet_ntoa_r(from.sin_addr, ip, sizeof(ip));
      // Several phones may answer: give the first one time to connect before listening to another.
      if (!gLink && Net::serverHost() != ip && (!gFoundAt || ago(gFoundAt) > 3000)) {
        gFoundAt = stamp();
        { Lock l; gHost = ip; }
        pushIncoming("@FOUND", 6);
        connectSocket();
      }
    }
  }
  if (gLink || !gDownSince) return;
  uint32_t down = ago(gDownSince);
  if (down > kProbeAfterMs && ago(gLastProbe) > kProbeEveryMs && gUdp >= 0) {
    gLastProbe = millis();
    sockaddr_in all = {};
    all.sin_family = AF_INET;
    all.sin_port = htons(DISCOVERY_PORT);
    all.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(gUdp, "AIKC? keychain", 14, 0, (sockaddr*)&all, sizeof(all));
  }
  if (down > kOtherHostAfterMs && ago(gLastHostSwitch) > kOtherHostAfterMs) {
    gLastHostSwitch = millis();
    String gw = myGateway();
    bool changed = false;
    {
      Lock l;
      String next = gHost;
      if (gHost == gSavedHost && gw != "0.0.0.0" && gw != gSavedHost) next = gw;
      else if (gHost != gSavedHost && gSavedHost.length()) next = gSavedHost;
      changed = next != gHost;
      gHost = next;
    }
    if (changed) connectSocket();
  }
}

// ---------------------------------------------------------------- the task
[[noreturn]] void sayGoodbye() {                 // power off: last words, then radio off for good
  static OutMsg m;
  for (int i = 0; i < kOutSlots && xQueueReceive(outQ, &m, 0) == pdTRUE; i++)
    if (gLink && m.kind == 2) ws.sendText((char*)m.data, m.len);
  if (gLink) { ws.loop(); vTaskDelay(pdMS_TO_TICKS(80)); }
  gExpectDrop = true;
  ws.stop();
  closeDiscovery();
  WifiSta::off();
  gLink = false;
  Supervisor::releaseThisTask();
  gHalted = true;
  for (;;) vTaskDelay(portMAX_DELAY);
}

void leaveWifi() {                               // on purpose: not a failure to report
  ws.stop();
  gExpectDrop = true;
  WifiSta::leave();
  vTaskDelay(pdMS_TO_TICKS(50));
  gExpectDrop = false;
  gNextJoin = millis();
}

// On a fallback network: once a minute, look for the chosen one in the background and switch to it when it
// is back. Never while recording or waiting for an answer.
void watchForPreferred() {
  String prefer = Net::preferredNetwork();
  const char* sc = gStatus.screen;
  bool busy = !strcmp(sc, "REC") || strstr(sc, "_REC") || !strcmp(sc, "THINKING");
  if (!prefer.length() || busy || mySsid() == prefer) return;
  if (!gPreferScanning) {
    if (ago(gLastPreferCheck) <= kPreferCheckMs) return;
    gLastPreferCheck = millis();
    gPreferScanning = WifiSta::scanStart();
    return;
  }
  int n = WifiSta::scanState();
  if (n == WifiSta::kScanning) return;
  gPreferScanning = false;
  if (n > 0 && strongest(prefer, n) > -1000) {
    { Lock l; gPreferMisses = 0; }
    pushIncoming("@WIFI:USE " + prefer);
    gRescan = true;
  }
}

void netTask(void*) {
  static OutMsg msg;
  Supervisor::watchThisTask();
  BootGuard::beforeRadio();                      // after a voltage dip: gentler radio, a moment to recover
  while (!WifiSta::begin(DEVICE_HOSTNAME, onWifiDrop)) {
    Serial.println("[wifi] radio did not start - trying again");
    vTaskDelay(pdMS_TO_TICKS(3000));
    Supervisor::feedThisTask();
    if (gHalt) sayGoodbye();
  }
  bool wasUp = false;

  for (;;) {
    Supervisor::feedThisTask();
    if (gHalt) sayGoodbye();
    if (gRescan) {
      gRescan = false;
      leaveWifi();
    }
    if (gJoinNow) { gJoinNow = false; gNextJoin = millis(); }

    bool up = WifiSta::up();                     // before the reason: a drop between the two is handled next time
    uint8_t why = gDropReason;
    if (why) { gDropReason = 0; reportDrop(why); }
    if (!up && wasUp) {                          // just lost, or left on purpose
      wasUp = false;
      closeDiscovery();
      ws.stop();
      pushIncoming("@WIFI:0", 7);
      gOneTry = WifiSta::rejoining();            // the driver is trying the same network again: no scan for now
      gNextJoin = millis() + (gOneTry ? kRejoinGraceMs : 0);
    } else if (!up && gOneTry && why == 201) {   // it is really gone: look around now
      gOneTry = false;
      if (gPreferMisses < 1) gPreferMisses = 1;  // that was the one blind try for a chosen network
      gNextJoin = millis();
    }
    if (!up && due(gNextJoin)) {
      connectBest();
      gNextJoin = millis() + kJoinRetryMs;
      continue;
    }

    if (up && !wasUp) {
      wasUp = true;
      String now = mySsid();
      { Lock l; gCurSsid = now; gBlindIdx = 0; }
      gLastGood = now;
      if (gLastFail.startsWith(now + ":")) { gLastFail = ""; gInfoDirty = true; }
      openDiscovery();
      gDownSince = stamp();
      gFoundAt = 0;
      connectSocket();
      pushIncoming("@WIFI:1 " + now);
      gOneTry = false;
    }

    if (up) {
      if (gReconnectWs) { gReconnectWs = false; connectSocket(); }
      // The app takes its messages one by one. While many wait, the next ones stay in the network and the phone
      // holds back: nothing gets lost. (loop() reads up to 8; the rest is for our own "@..." messages.)
      if (uxQueueSpacesAvailable(inQ) >= 8 + 4) ws.loop();
      findServer();
      for (int i = 0; i < 12 && !gHalt && xQueueReceive(outQ, &msg, 0) == pdTRUE; i++) {
        if (!gLink) continue;
        Supervisor::feedThisTask();
        if (msg.kind == 1) ws.sendBinary(msg.data, msg.len);
        else ws.sendText((char*)msg.data, msg.len);
      }
      if (gLink && gNetsDirty) { gNetsDirty = false; sendNets(); }
      if (gLink && gInfoDirty) { gInfoDirty = false; sendInfo(); }
      watchForPreferred();
      if (!gLink && gDownSince && ago(gDownSince) > kOtherWifiAfterMs) {
        bool others;
        { Lock l; others = gNetCount > 1 && !gPrefer.length(); }
        if (others) {                            // Wi-Fi works but no phone here: try another saved network
          String here = mySsid();
          { Lock l; gAvoidSsid = here; }
          gAvoidUntil = millis() + kAvoidMs;
          pushIncoming("@WIFI:SWITCH " + here);
          leaveWifi();
          closeDiscovery();
          gDownSince = 0;
          wasUp = false;
          continue;
        }
      }
      if (gLink && gFramePending) {
        Supervisor::feedThisTask();
        ws.sendBinary(gFrame, sizeof(gFrame));
        gFramePending = false;
      }
      if (gLink && ago(gLastStat) >= STAT_INTERVAL_MS) {
        gLastStat = millis();
        sendStat();
      }
    } else {
      xQueueReset(outQ);
    }
    vTaskDelay(pdMS_TO_TICKS(up ? 2 : 50));
  }
}

}  // namespace

// ============================================================================
namespace Net {

void begin() {
  gMutex = xSemaphoreCreateRecursiveMutex();
  loadNets();
  gSavedHost = Settings::getText("host", DEFAULT_SERVER_HOST);
  gHost = gSavedHost;
  outQ = xQueueCreate(kOutSlots, sizeof(OutMsg));
  inQ = xQueueCreate(kInSlots, sizeof(char*));
  gFrame[0] = 0x02;
  xTaskCreate(netTask, "net", 8192, nullptr, 3, nullptr);
}

bool wifiUp() { return WifiSta::up(); }
bool linkUp() { return gLink; }
int rssi() { return wifiUp() ? WifiSta::rssi() : 0; }
String ip() { return wifiUp() ? myIp() : String("-"); }
String serverHost() { Lock l; return gHost; }
String wifiSsid() { if (wifiUp()) return mySsid(); Lock l; return gCurSsid; }
uint32_t linkChanges() { return gLinkChanges; }
DeviceStatus& status() { return gStatus; }
bool mirrorOn() { return gMirror && gLink; }

bool sendText(const char* text) {
  if (!gLink) return false;
  if (!strncmp(text, "EVT ", 4) && uxQueueSpacesAvailable(outQ) <= kCommandSlots) return false;
  static OutMsg m;                               // only called from the main loop
  size_t n = min(strlen(text), sizeof(m.data));
  m.kind = 2;
  m.len = n;
  memcpy(m.data, text, n);
  return xQueueSend(outQ, &m, pdMS_TO_TICKS(20)) == pdTRUE;
}

void shutdown(const char* reason) {
  if (!outQ) return;                             // never started (switched off by the boot guard)
  char bye[40];
  snprintf(bye, sizeof(bye), "BYE:%s", reason);
  sendText(bye);
  gHalt = true;
  for (uint32_t t0 = millis(); !gHalted && millis() - t0 < 2500;) delay(10);
  if (!gHalted) WifiSta::off();                  // stuck in a send: the radio must not stay on while we are "off"
}

bool sendAudio(const int16_t* pcm, size_t samples) {
  if (!gLink) return false;
  static OutMsg m;                               // only called from the mic task
  if (uxQueueSpacesAvailable(outQ) <= kTextSlots) return false;
  size_t bytes = min(samples * 2, sizeof(m.data) - 1);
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
  if (!mirrorOn() || gFramePending || ago(gLastFrameMs) < 120) return;
  gLastFrameMs = millis();
  memcpy(gFrame + 1, buffer, 1024);
  gFramePending = true;
}

bool addNetwork(const String& ssid, const String& pass) {
  Lock l;
  if (!addNet(ssid, pass)) return false;
  gNetsDirty = true;
  if (!wifiUp()) gJoinNow = true;                // try it right away
  return true;
}

bool removeNetwork(const String& ssid) {
  Lock l;
  int i = netIndex(ssid);
  if (i < 0 || gNetCount <= 1) return false;     // never forget the last network
  for (; i < gNetCount - 1; i++) gNets[i] = gNets[i + 1];
  gNetCount--;
  gNets[gNetCount] = {};
  saveNets();
  dropLostChoice();
  gNetsDirty = true;
  return true;
}

String networkList() {
  Lock l;
  String s;
  for (int i = 0; i < gNetCount; i++) {
    if (i) s += ", ";
    s += gNets[i].ssid;
  }
  return s;
}

void rescan() { gRescan = true; }

const uint8_t* musicArt() { return gArt; }
uint32_t musicArtVersion() { return gArtVersion; }
bool musicHasArt() { return gArtOn; }

void useNetwork(const String& ssid) {
  {
    Lock l;
    if (ssid.length() && netIndex(ssid) < 0) { pushIncoming("@NET:FAIL not a saved network"); return; }
    gPrefer = ssid;
    gPreferMisses = 0;
    gAvoidSsid = "";
    gBlindIdx = 0;
  }
  gInfoDirty = true;
  pushIncoming("@WIFI:USE " + (ssid.length() ? ssid : String("Auto")));
  if (!ssid.length() || !wifiUp() || mySsid() != ssid) gRescan = true;
}

String preferredNetwork() { Lock l; return gPrefer; }

// Next choice for the on-device switch: Auto -> network 1 -> network 2 -> ... -> Auto
String nextChoice() {
  Lock l;
  if (!gPrefer.length()) return gNetCount ? gNets[0].ssid : String("");
  int i = netIndex(gPrefer);
  return i >= 0 && i + 1 < gNetCount ? gNets[i + 1].ssid : String("");
}

void setServer(const String& host) {
  {
    Lock l;
    gHost = host;
    gSavedHost = host;
    Settings::putText("host", host);
  }
  gReconnectWs = true;
}

}  // namespace Net
