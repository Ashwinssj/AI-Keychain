// The Arduino sketch as the program under test. sketch.inc: the .ino, made by run.sh.
#include <Arduino.h>
#include "sketch.inc"

#include "esp_attr.h"

RTC_NOINIT_ATTR int gNothing;                      // it keeps nothing in the memory that survives a restart
namespace BootGuard { void beforeRadio() {} }      // and has no boot guard
extern "C" void app_main() { setup(); for (;;) loop(); }
