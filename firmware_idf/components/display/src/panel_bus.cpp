#include "panel_bus.h"

#include "driver/i2c_master.h"

namespace {
i2c_master_bus_handle_t bus = nullptr;
i2c_master_dev_handle_t panel = nullptr;
constexpr int kTimeoutMs = 50;               // a whole page takes 3 ms at 400 kHz
}

namespace PanelBus {

bool open(int sda, int scl, uint32_t hz, uint8_t address) {
  if (!bus) {
    i2c_master_bus_config_t b = {};
    b.i2c_port = I2C_NUM_0;
    b.sda_io_num = (gpio_num_t)sda;
    b.scl_io_num = (gpio_num_t)scl;
    b.clk_source = I2C_CLK_SRC_DEFAULT;
    b.glitch_ignore_cnt = 7;
    b.flags.enable_internal_pullup = true;
    if (i2c_new_master_bus(&b, &bus) != ESP_OK) { bus = nullptr; return false; }
  }
  if (!panel) {
    i2c_device_config_t d = {};
    d.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    d.device_address = address;
    d.scl_speed_hz = hz;
    if (i2c_master_bus_add_device(bus, &d, &panel) != ESP_OK) panel = nullptr;
  }
  return panel && i2c_master_probe(bus, address, kTimeoutMs) == ESP_OK;
}

bool write(const uint8_t* data, size_t n) {
  return panel && i2c_master_transmit(panel, data, n, kTimeoutMs) == ESP_OK;
}

bool read(uint8_t control, uint8_t* to, size_t n) {
  return panel && i2c_master_transmit_receive(panel, &control, 1, to, n, kTimeoutMs) == ESP_OK;
}

void recover() { if (bus) i2c_master_bus_reset(bus); }

}  // namespace PanelBus
