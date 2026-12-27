// USB serial console on the chip's built-in USB Serial/JTAG. Nothing here ever waits: text that doesn't
// fit in the buffer (because no program is reading it) is dropped.
#include "Arduino.h"

#include "driver/usb_serial_jtag.h"
#include "esp_log.h"

UsbConsole Serial;

static int logToConsole(const char* format, va_list args) {      // ESP-IDF's own log lines take the same path
  return (int)Serial.vprintf(format, args);
}

bool UsbConsole::begin(unsigned long) {
  if (usb_serial_jtag_is_driver_installed()) return true;
  usb_serial_jtag_driver_config_t c = {};
  c.tx_buffer_size = 4096;                                        // the HELP text or a screenshot in one go
  c.rx_buffer_size = 512;
  if (usb_serial_jtag_driver_install(&c) != ESP_OK) return false;
  esp_log_set_vprintf(logToConsole);
  return true;
}

static uint8_t inBuf[64];
static int inPos = 0, inLen = 0;

static bool fill() {                                              // typed text waiting? (never waits for any)
  if (inPos < inLen) return true;
  inPos = 0;
  inLen = usb_serial_jtag_is_driver_installed() ? usb_serial_jtag_read_bytes(inBuf, sizeof(inBuf), 0) : 0;
  return inLen > 0;
}

int UsbConsole::available() { return fill() ? inLen - inPos : 0; }
int UsbConsole::read() { return fill() ? inBuf[inPos++] : -1; }

size_t UsbConsole::write(const uint8_t* data, size_t n) {
  if (!data || !n || !usb_serial_jtag_is_driver_installed()) return 0;
  return usb_serial_jtag_write_bytes(data, n, 0);                 // 0 ticks: queue it now or drop it
}
