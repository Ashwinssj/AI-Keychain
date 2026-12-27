// ============================================================================
//  AI Keychain — user settings, pins and timings
//  Board: Seeed XIAO ESP32C3   (Tools > Partition Scheme: Huge APP)
// ============================================================================
#pragma once
#include <Arduino.h>

#ifdef ARDUINO_ARCH_ESP32
#define FW_VERSION "2.11.0"       // Arduino build
#else
#define FW_VERSION "3.1.0"        // ESP-IDF build (firmware_idf/)
#endif

// ---- Wi-Fi + phone server ---------------------------------------------------
// The keychain remembers up to 5 Wi-Fi networks and joins the strongest one in
// range, e.g. home Wi-Fi + your phone's hotspot (must be 2.4 GHz). Add or
// remove networks from the mobile app (Settings > Keychain Wi-Fi) or over USB
// serial:  WIFI <ssid>|<password>   WIFI-DEL <ssid>   WIFI-LIST
// The values below are only first-boot defaults.
#define DEFAULT_WIFI_SSID     ""          // first-boot default: set from the app or over serial
#define DEFAULT_WIFI_PASS     ""          // first-boot default: set from the app or over serial
#define DEFAULT_HOTSPOT_SSID  ""          // optional: your phone hotspot name
#define DEFAULT_HOTSPOT_PASS  ""
// The phone server is found automatically: UDP discovery, then the Wi-Fi
// gateway (on a phone hotspot that is the phone), then this address.
#define DEFAULT_SERVER_HOST "192.168.1.4"
#define SERVER_WS_PORT      8765
#define DISCOVERY_PORT      8766
#define DEVICE_HOSTNAME     "ai-keychain"

// ---- Pins (XIAO labels) -----------------------------------------------------
#define PIN_BTN_TALK  D6    // GPIO21
#define PIN_BTN_SAVE  D7    // GPIO20
#define PIN_BTN_NEXT  D10   // GPIO10
#define PIN_BTN_POWER 9     // GPIO9 = the XIAO's BOOT button: tap = screen off, hold = power off / on
#define PIN_I2S_SCK   D1    // GPIO3  INMP441 SCK
#define PIN_I2S_WS    D2    // GPIO4  INMP441 WS
#define PIN_I2S_SD    D3    // GPIO5  INMP441 SD   (L/R -> GND)
#define PIN_OLED_SDA  D4    // GPIO6
#define PIN_OLED_SCL  D5    // GPIO7

// Battery sense: the XIAO ESP32C3 has NO built-in battery voltage divider.
// Wire 2x 220k from BAT+ -> A0 -> GND and set this to A0. -1 = not wired.
#define PIN_BATTERY   -1
#define BATTERY_DIVIDER 2.0f

// ---- Display ----------------------------------------------------------------
#define OLED_I2C_ADDR   0x3C   // SH1106 1.3" (try 0x3D if blank)
#define OLED_ROTATION   0      // 2 = rotate 180 deg (module mounted upside down)
#define OLED_CONTRAST   0xCF
#define OLED_DIM        0x08   // contrast while asleep

// ---- Microphone -------------------------------------------------------------
#define SAMPLE_RATE     16000
#define MIC_SHIFT       7      // 24-bit sample >> 7 = 16-bit with x2 gain (8 = none, 6 = x4)

// ---- Button timing (ms) -----------------------------------------------------
#define DEBOUNCE_MS     25
#define LONG_PRESS_MS   800    // tap < 0.8 s <= hold
#define VLONG_PRESS_MS  3000   // very long hold (available to App; remote "vlong" presses)
#define HOLD_HINT_MS    250    // hold-progress bar appears after this

// ---- Behaviour timing (ms) --------------------------------------------------
#define MIN_TALK_MS       350      // shorter recordings are treated as accidental
#define MAX_RECORD_MS     60000    // AI Chat: auto-send after 60 s
#define MAX_MEETING_MS    10800000 // AI Notes (meeting recording): up to 3 hours
#define MIN_MEETING_MS    1500     // shorter meeting recordings are discarded
#define REPLY_TIMEOUT_MS  45000    // give up waiting for a chat answer
#define NOTES_TIMEOUT_MS  180000   // writing meeting notes can take longer
#define LINK_WAIT_MS      100000   // meeting keeps going this long while the phone link is down
#define INFO_SHOW_MS      6000     // status card
#define SCREEN_IDLE_MS    180000   // reply / chat go back to the eyes after 3 min
#define SLEEP_AFTER_MS    600000   // eyes doze off after 10 min untouched
#define STAT_INTERVAL_MS  2000     // status heartbeat to the phone

// ---- Power (BOOT button) ------------------------------------------------------
#define POWER_OFF_HOLD_MS 2000     // hold BOOT this long to switch off
#define POWER_ON_HOLD_MS  1000     // hold BOOT this long to switch back on
#define PANEL_OFF_MS      720000   // screen goes dark after 12 min untouched (any button wakes it)
#define AUTO_OFF_MS       1800000  // switch off after 30 min untouched (never while recording,
                                   //   thinking, or playing music in music mode)
#define LOW_BATTERY_V     3.45f    // with a battery divider wired: switch off below this
