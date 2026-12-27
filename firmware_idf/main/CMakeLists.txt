# app.cpp, claude.cpp, ui.cpp, wallclock.cpp and their headers are shared with the Arduino version (one copy of the
# behaviour and the screens). audio.cpp, net.cpp and power.cpp here replace the Arduino ones behind the same headers.
set(SHARED ${CMAKE_CURRENT_LIST_DIR}/../../arduino/ai_keychain_note_taker)

idf_component_register(
    SRCS main.cpp audio.cpp boot_guard.cpp net.cpp power.cpp settings.cpp supervisor.cpp
         ${SHARED}/app.cpp ${SHARED}/claude.cpp ${SHARED}/ui.cpp ${SHARED}/wallclock.cpp
    INCLUDE_DIRS . ${SHARED}
    REQUIRES arduino_compat display gfx roboeyes link esp_driver_gpio esp_driver_i2s esp_driver_usb_serial_jtag
             esp_timer esp_system esp_rom espcoredump lwip mbedtls nvs_flash)

# RoboEyes and the shared screens are written for the Arduino toolchain's milder warning set
set_source_files_properties(${SHARED}/ui.cpp ${SHARED}/app.cpp PROPERTIES COMPILE_OPTIONS
    "-Wno-error=uninitialized;-Wno-error=format-truncation;-Wno-unused-variable")
