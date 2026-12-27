idf_component_register(
    SRCS src/ws_client.cpp src/wifi_sta.cpp src/link_port.cpp
    INCLUDE_DIRS include
    PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer esp_hw_support lwip log)
