// The wire to the display: one device on the I2C bus. Kept apart from the display logic so that logic can
// be tested on a computer (test_host) with a recorder in place of the bus.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace PanelBus {
bool open(int sda, int scl, uint32_t hz, uint8_t address);   // false: nothing answers at that address
bool write(const uint8_t* data, size_t n);                   // one transaction; false: no answer / bus stuck
bool read(uint8_t control, uint8_t* to, size_t n);           // sends the control byte, then reads
void recover();                                              // free a bus that a device is holding down
}
