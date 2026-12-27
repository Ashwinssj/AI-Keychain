// Calls that the Arduino libraries contain but the keychain never reaches. If one is reached after all, the
// log says so and the run fails.
void logLine(const char* kind, const char* fmt, ...);
#define NEVER(name) int name(void) { logLine("X", "unexpected call of %s", #name); return -1; }
NEVER(esp_netif_dhcps_option) NEVER(esp_netif_dhcps_start) NEVER(esp_netif_dhcps_stop) NEVER(esp_netif_get_default_netif)
NEVER(esp_netif_get_dns_info) NEVER(esp_netif_get_hostname) NEVER(esp_netif_get_ifkey) NEVER(esp_netif_get_netif_impl_index)
NEVER(esp_netif_get_netif_impl_name) NEVER(esp_netif_get_route_prio) NEVER(esp_netif_is_netif_up)
NEVER(esp_netif_set_default_netif) NEVER(esp_netif_set_route_prio) NEVER(esp_phy_get_ant_gpio) NEVER(esp_phy_set_ant)
NEVER(esp_phy_set_ant_gpio) NEVER(esp_smartconfig_set_type) NEVER(esp_smartconfig_start) NEVER(esp_smartconfig_stop)
NEVER(esp_wifi_ftm_initiate_session) NEVER(esp_wifi_get_channel) NEVER(esp_wifi_get_country) NEVER(esp_wifi_get_inactive_time)
NEVER(esp_wifi_get_max_tx_power) NEVER(esp_wifi_restore) NEVER(esp_wifi_set_bandwidth) NEVER(esp_wifi_set_channel)
NEVER(esp_wifi_set_inactive_time) NEVER(esp_wifi_set_protocol) NEVER(nvs_erase_all) NEVER(nvs_flash_init_partition)
NEVER(nvs_get_blob) NEVER(nvs_get_i16) NEVER(nvs_get_i32) NEVER(nvs_get_i64) NEVER(nvs_get_i8) NEVER(nvs_get_stats)
NEVER(nvs_get_u16) NEVER(nvs_get_u32) NEVER(nvs_get_u64) NEVER(nvs_open_from_partition) NEVER(nvs_set_blob)
NEVER(nvs_set_i16) NEVER(nvs_set_i32) NEVER(nvs_set_i64) NEVER(nvs_set_i8) NEVER(nvs_set_u16) NEVER(nvs_set_u32) NEVER(nvs_set_u64)
const char* esp_netif_get_desc(void* netif) { (void)netif; return "sta"; }
const char* const SC_EVENT = "SC_EVENT";
