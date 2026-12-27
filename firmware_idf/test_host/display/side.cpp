// One side of the comparison: the Arduino names of either build, answered by the test's Host, and the display
// object behind a table of functions. Compiled twice, with -DORIGINAL and without.
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

#include "host.h"

static Host* gHost = nullptr;

uint32_t millis() { return (uint32_t)(gHost->us() / 1000); }
uint32_t micros() { return (uint32_t)gHost->us(); }
void delay(uint32_t ms) { gHost->wait(ms); }
long random(long below) { return below > 0 ? gHost->rnd(0, below) : 0; }
long random(long from, long below) { return from >= below ? from : gHost->rnd(from, below); }

#ifdef ORIGINAL

void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t, uint8_t) {}
SerialPort Serial;
TwoWire Wire;
SPIClass SPI;
extern "C" char* itoa(int v, char* s, int base) { return ltoa(v, s, base); }   // newlib has these, glibc doesn't
extern "C" char* utoa(unsigned v, char* s, int base) { return ultoa(v, s, base); }

bool TwoWire::setClock(uint32_t hz) { if (gHost) gHost->speed(hz); return true; }
uint8_t TwoWire::endTransmission(bool) {
  const int timeoutMs = 50;                         // the core's default, ui.cpp doesn't change it
  return (n_ ? gHost->write(address_, buffer_, n_, timeoutMs) : gHost->probe(address_, timeoutMs)) ? 0 : 2;
}

// SPI displays don't exist here
Adafruit_SPIDevice::Adafruit_SPIDevice(int8_t, uint32_t, BusIOBitOrder, uint8_t, SPIClass*) { abort(); }
Adafruit_SPIDevice::Adafruit_SPIDevice(int8_t, int8_t, int8_t, int8_t, uint32_t, BusIOBitOrder, uint8_t) { abort(); }
Adafruit_SPIDevice::~Adafruit_SPIDevice() {}
bool Adafruit_SPIDevice::begin() { abort(); }
bool Adafruit_SPIDevice::write(const uint8_t*, size_t, const uint8_t*, size_t) { abort(); }

static void forgetBus() {}

#else

// The real panel_bus.cpp with ESP-IDF's real header; only the driver's functions are played by the test.
#include "panel_bus.cpp"

struct i2c_master_bus_t {} gI2cBus;
struct i2c_master_dev_t { uint8_t address; } gI2cDevice;

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t*, i2c_master_bus_handle_t* handle) {
  if (!gHost->allocate()) return ESP_ERR_NO_MEM;
  *handle = &gI2cBus;
  return ESP_OK;
}
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t* c, i2c_master_dev_handle_t* handle) {
  if (!gHost->allocate()) return ESP_ERR_NO_MEM;
  gHost->speed(c->scl_speed_hz);
  gI2cDevice.address = c->device_address;
  *handle = &gI2cDevice;
  return ESP_OK;
}
esp_err_t i2c_master_probe(i2c_master_bus_handle_t, uint16_t address, int timeoutMs) {
  return gHost->probe(address, timeoutMs) ? ESP_OK : ESP_ERR_NOT_FOUND;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t* data, size_t n, int timeoutMs) {
  return gHost->write(d->address, data, n, timeoutMs) ? ESP_OK : ESP_FAIL;
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t* out, size_t outSize, uint8_t* in, size_t inSize, int timeoutMs) {
  if (outSize != 1) return ESP_FAIL;
  return gHost->read(d->address, out[0], in, inSize, timeoutMs) ? ESP_OK : ESP_FAIL;
}
esp_err_t i2c_master_bus_reset(i2c_master_bus_handle_t) { gHost->recover(); return ESP_OK; }

void pinMode(int, int) {}
void digitalWrite(int, int) {}
__attribute__((weak)) int digitalRead(int) { return HIGH; }      // ../app_logic has buttons
UsbConsole Serial;
bool UsbConsole::begin(unsigned long) { return true; }
int UsbConsole::available() { return 0; }
int UsbConsole::read() { return -1; }
size_t UsbConsole::write(const uint8_t*, size_t n) { return n; }
TwoWire Wire;

static void forgetBus() { bus = nullptr; panel = nullptr; }     // a restart

#endif

void attachHost(Host* h) { gHost = h; forgetBus(); }   // ui_side.cpp uses it too
Host* host() { return gHost; }

#ifndef SCREENS
static Adafruit_SH1106G* oled = nullptr;

static void create() {
  delete oled;
  forgetBus();
  oled = new Adafruit_SH1106G(128, 64, &Wire, -1, 400000UL, 400000UL);     // as in ui.cpp
}

static int draw(const Op& o) {
  const int16_t* a = o.a;
  switch (o.kind) {
    case kPixel: oled->drawPixel(a[0], a[1], o.color); break;
    case kVLine: oled->drawFastVLine(a[0], a[1], a[2], o.color); break;
    case kHLine: oled->drawFastHLine(a[0], a[1], a[2], o.color); break;
    case kLine: oled->drawLine(a[0], a[1], a[2], a[3], o.color); break;
    case kRect: oled->drawRect(a[0], a[1], a[2], a[3], o.color); break;
    case kFillRect: oled->fillRect(a[0], a[1], a[2], a[3], o.color); break;
    case kRoundRect: oled->drawRoundRect(a[0], a[1], a[2], a[3], a[4], o.color); break;
    case kFillRoundRect: oled->fillRoundRect(a[0], a[1], a[2], a[3], a[4], o.color); break;
    case kCircle: oled->drawCircle(a[0], a[1], a[2], o.color); break;
    case kFillCircle: oled->fillCircle(a[0], a[1], a[2], o.color); break;
    case kTriangle: oled->drawTriangle(a[0], a[1], a[2], a[3], a[4], a[5], o.color); break;
    case kFillTriangle: oled->fillTriangle(a[0], a[1], a[2], a[3], a[4], a[5], o.color); break;
    case kBitmap: oled->drawBitmap(a[0], a[1], o.bits, a[2], a[3], o.color); break;
    case kBitmapBg: oled->drawBitmap(a[0], a[1], o.bits, a[2], a[3], o.color, o.bg); break;
    case kText:
      oled->cp437(o.cp437);
      oled->setTextWrap(o.wrap);
      oled->setTextSize(o.sizeX, o.sizeY);
      if (o.bg == o.color) oled->setTextColor(o.color); else oled->setTextColor(o.color, o.bg);
      oled->setCursor(a[0], a[1]);
      return oled->print(o.text);
    case kChar: oled->cp437(o.cp437); oled->drawChar(a[0], a[1], (uint8_t)o.text[0], o.color, o.bg, o.sizeX, o.sizeY); break;
    case kClear: oled->clearDisplay(); break;
    case kRotation: oled->setRotation(a[0]); break;
    case kFillScreen: oled->fillScreen(o.color); break;
    case kWriteRect: oled->writeFillRect(a[0], a[1], a[2], a[3], o.color); break;
    case kWriteVLine: oled->writeFastVLine(a[0], a[1], a[2], o.color); break;
    case kWriteHLine: oled->writeFastHLine(a[0], a[1], a[2], o.color); break;
    case kXBitmap: oled->drawXBitmap(a[0], a[1], o.bits, a[2], a[3], o.color); break;
    case kEllipse: oled->drawEllipse(a[0], a[1], a[2], a[3], o.color); break;
    case kFillEllipse: oled->fillEllipse(a[0], a[1], a[2], a[3], o.color); break;
    case kCircleHelper: oled->drawCircleHelper(a[0], a[1], a[2], a[3], o.color); break;
    case kFillCircleHelper: oled->fillCircleHelper(a[0], a[1], a[2], a[3], a[4], o.color); break;
    case kRotatedRect: oled->drawRotatedRect(a[0], a[1], a[2], a[3], a[4], o.color); break;
    case kFillRotatedRect: oled->fillRotatedRect(a[0], a[1], a[2], a[3], a[4], o.color); break;
    case kGetPixel: return oled->getPixel(a[0], a[1]);
  }
  return 0;
}

static uint32_t state() {
  return (uint32_t)oled->getRotation() << 30 ^ (uint32_t)oled->width() << 20 ^ (uint32_t)(uint16_t)oled->getCursorX() << 10 ^
         (uint32_t)(uint16_t)oled->getCursorY();
}

extern "C" __attribute__((visibility("default"))) const DriverApi* driverApi() {
  static const DriverApi api = {
      attachHost,
      create,
      [] { return oled->begin(0x3C, true); },
      draw,
      [] { oled->display(); },
      [](uint8_t level) { oled->setContrast(level); },
      [](uint8_t c) { oled->oled_command(c); },
      []() -> const uint8_t* { return oled->getBuffer(); },
      state,
  };
  return &api;
}
#endif
