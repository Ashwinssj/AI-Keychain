idf_component_register(
    SRCS src/sh1106.cpp src/panel_bus.cpp
    INCLUDE_DIRS include
    REQUIRES gfx arduino_compat
    PRIV_REQUIRES esp_driver_i2c)
