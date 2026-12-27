# Adafruit_GFX 1.x (BSD, see license.txt), unmodified: only the drawing core, none of the display drivers.
idf_component_register(SRCS Adafruit_GFX.cpp INCLUDE_DIRS include PRIV_INCLUDE_DIRS . REQUIRES arduino_compat)
target_compile_options(${COMPONENT_LIB} PRIVATE -w)
