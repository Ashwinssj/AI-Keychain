// The parts of the old I2S driver that the original audio.cpp names. Only i2s_read() does something (ref_mic.cpp).
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_INTR_FLAG_LEVEL1 2
#define I2S_PIN_NO_CHANGE (-1)
enum i2s_port_t { I2S_NUM_0 };
enum i2s_mode_t { I2S_MODE_MASTER = 1, I2S_MODE_RX = 8 };
enum i2s_bits_per_sample_t { I2S_BITS_PER_SAMPLE_32BIT = 32 };
enum i2s_channel_fmt_t { I2S_CHANNEL_FMT_ONLY_LEFT = 4 };
enum i2s_comm_format_t { I2S_COMM_FORMAT_I2S = 1, I2S_COMM_FORMAT_I2S_MSB = 2 };
enum i2s_channel_t { I2S_CHANNEL_MONO = 1 };
struct i2s_config_t {
  i2s_mode_t mode;
  uint32_t sample_rate;
  i2s_bits_per_sample_t bits_per_sample;
  i2s_channel_fmt_t channel_format;
  i2s_comm_format_t communication_format;
  int intr_alloc_flags, dma_buf_count, dma_buf_len;
  bool use_apll;
};
struct i2s_pin_config_t { int mck_io_num, bck_io_num, ws_io_num, data_out_num, data_in_num; };
inline esp_err_t i2s_driver_install(i2s_port_t, const i2s_config_t*, int, void*) { return ESP_OK; }
inline esp_err_t i2s_driver_uninstall(i2s_port_t) { return ESP_OK; }
inline esp_err_t i2s_set_pin(i2s_port_t, const i2s_pin_config_t*) { return ESP_OK; }
inline esp_err_t i2s_set_clk(i2s_port_t, uint32_t, i2s_bits_per_sample_t, i2s_channel_t) { return ESP_OK; }
esp_err_t i2s_read(i2s_port_t port, void* to, size_t size, size_t* got, uint32_t ticks);
