// Wi-Fi + WebSocket link to the phone server, running in its own FreeRTOS task.
//
// The UI/main loop never touches the socket directly: it enqueues messages
// (sendText / sendAudio) and polls incoming ones (poll). A blocking connect
// attempt therefore can never freeze the eye animation or the buttons.
#pragma once
#include <Arduino.h>

// Snapshot the main loop fills in; the net task reports it to the phone.
struct DeviceStatus {
  const char* screen = "BOOT";
  uint8_t mood = 0;
  int8_t batteryPct = -1;     // -1 = no sensor
  float batteryV = 0;
  uint32_t drops = 0;         // audio chunks dropped (network too slow)
  float loopMaxMs = 0;        // slowest main-loop pass since the last heartbeat
  float btnMs = -1;           // last button press -> screen change
};

namespace Net {
void begin();

bool wifiUp();
bool linkUp();                 // WebSocket to the phone server is open
int rssi();
String ip();
String serverHost();
uint32_t linkChanges();        // increments on every connect/disconnect

bool sendText(const char* text);                 // queued, false if full
void shutdown(const char* reason);               // power off: say BYE, close the link, radio off
bool sendAudio(const int16_t* pcm, size_t samples);
bool poll(String& out);                          // next message from the server

bool mirrorOn();
void offerFrame(const uint8_t* buffer1024);      // OLED mirror (rate-limited)

DeviceStatus& status();

// Wi-Fi networks: up to 5 are remembered (home Wi-Fi, phone hotspot, ...); the
// strongest one in range is joined automatically. Saved in flash.
bool addNetwork(const String& ssid, const String& pass);
bool removeNetwork(const String& ssid);   // refuses to remove the last one
String networkList();                     // "home, phone-hotspot"
const uint8_t* musicArt();                // 64x64 1-bit album art (8 bytes per row, MSB first)
uint32_t musicArtVersion();               // changes whenever new art arrives
bool musicHasArt();                       // false = no cover for this song (show the note icon)
void rescan();                            // drop the current network and pick the best again
void useNetwork(const String& ssid);      // stick to this saved network ("" = automatic, strongest)
String preferredNetwork();                // "" when automatic
String nextChoice();                      // for the on-device switch: Auto -> each saved network -> Auto

void setServer(const String& host);       // saved to flash, reconnects
String wifiSsid();                        // network currently joined (or being joined)
}
