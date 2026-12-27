#pragma once
typedef struct { bool dp_pu; bool dm_pu; bool dp_pd; bool dm_pd; } usb_serial_jtag_pull_override_vals_t;
void usb_serial_jtag_ll_phy_enable_pull_override(const usb_serial_jtag_pull_override_vals_t*); void usb_serial_jtag_ll_phy_disable_pull_override();
