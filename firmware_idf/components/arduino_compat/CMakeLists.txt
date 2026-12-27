idf_component_register(
    SRCS src/WString.cpp src/Print.cpp src/compat.cpp src/usb_console.cpp
    INCLUDE_DIRS include
    PRIV_REQUIRES esp_driver_gpio esp_driver_usb_serial_jtag esp_timer esp_hw_support heap log)
# Adafruit_GFX checks this before it includes Arduino.h
target_compile_definitions(${COMPONENT_LIB} PUBLIC ARDUINO=10819)
