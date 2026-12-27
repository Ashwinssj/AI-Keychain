# included by the Makefile that build.sh writes
F := -g -O1 -Wall -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-strict-aliasing
CHECKED := -fsanitize=address,undefined -fno-omit-frame-pointer
SIM := kernel log world wifi_driver sockets phones nvs app
all: $(OUT)/old_net $(OUT)/new_net $(OUT)/new_net_asan

# ---- the new firmware
NEWI := -I$(OUT)/gen -I$(FW)/main -I$(FW)/components/link/include -I$(FW)/components/arduino_compat/include \
        -I$(HERE)/stubs/common -I$(HERE)/sim -I$(OLD)
TESTED := net settings wifi_sta ws_client WString Print
$(OUT)/new_net: $(patsubst %,$(OUT)/new_%.o,$(SIM) glue $(TESTED))
	$(CXX) -o $@ $^
# In the checked program the simulation itself is not instrumented, for speed; kernel.cpp tells the
# address sanitizer when the stack changes.
$(OUT)/new_net_asan: $(patsubst %,$(OUT)/new_%.o,$(filter-out kernel,$(SIM)) glue) $(patsubst %,$(OUT)/asan_%.o,kernel $(TESTED))
	$(CXX) $(CHECKED) -o $@ $^

NEWC = $(CXX) -std=gnu++17 $(F) $(X) $(NEWI) $(IDF) -MMD -MP -c -o $@ $<
$(OUT)/asan_%.o: X := $(CHECKED)
define firmware
$(OUT)/new_$(1).o: $(2)
	$$(NEWC)
$(OUT)/asan_$(1).o: $(2)
	$$(NEWC)
endef
$(eval $(call firmware,net,$(NET)))
$(eval $(call firmware,settings,$(FW)/main/settings.cpp))
$(eval $(call firmware,wifi_sta,$(FW)/components/link/src/wifi_sta.cpp))
$(eval $(call firmware,ws_client,$(FW)/components/link/src/ws_client.cpp))
$(eval $(call firmware,WString,$(FW)/components/arduino_compat/src/WString.cpp))
$(eval $(call firmware,Print,$(FW)/components/arduino_compat/src/Print.cpp))
$(OUT)/new_glue.o: $(HERE)/sim/glue_new.cpp
	$(NEWC)
$(OUT)/asan_kernel.o: $(HERE)/sim/kernel.cpp
	$(NEWC)
$(OUT)/new_%.o: $(HERE)/sim/%.cpp
	$(NEWC)

# ---- the original
# The Arduino sources are compiled through links in OUT/src, so that #include "Arduino.h" and "config.h" find
# the stand-ins and not the files next to the originals.
OLDSRC := $(OLD)/net.cpp \
          $(addprefix $(CORE)/cores/esp32/,WString.cpp Print.cpp Stream.cpp IPAddress.cpp StreamString.cpp stdlib_noniso.c libb64/cencode.c) \
          $(addprefix $(CORE)/libraries/Network/src/,NetworkClient.cpp NetworkUdp.cpp NetworkEvents.cpp NetworkManager.cpp NetworkInterface.cpp) \
          $(addprefix $(CORE)/libraries/WiFi/src/,WiFi.cpp WiFiGeneric.cpp WiFiSTA.cpp STA.cpp WiFiScan.cpp) \
          $(CORE)/libraries/Preferences/src/Preferences.cpp \
          $(addprefix $(LIBS)/WebSockets/src/,WebSockets.cpp WebSocketsClient.cpp)
OLDI := -I$(HERE)/stubs/old -I$(OUT)/gen -I$(HERE)/stubs/common -I$(HERE)/sim -I$(OLD) \
        $(foreach l,Network WiFi Preferences,-I$(CORE)/libraries/$(l)/src) -I$(LIBS)/WebSockets/src -I$(CORE)/cores/esp32 -iquote $(CORE)/cores/esp32/libb64
OLDF := -include esp_idf_version.h -include esp_bit_defs.h -DOLD_FIRMWARE -DESP32 -DARDUINO=10819 -DARDUINO_ARCH_ESP32 -DARDUINO_BOARD=\"sim\" -DARDUINO_VARIANT=\"sim\"
OLDC = $(CXX) -std=gnu++17 $(F) $(OLDF) $(OLDI) $(IDF) -MMD -MP -c -o $@ $<
$(OUT)/old_net: $(patsubst %,$(OUT)/old_%.o,$(SIM) glue not_used) $(patsubst %,$(OUT)/lib_%.o,$(basename $(notdir $(OLDSRC))))
	$(CXX) -o $@ $^
$(OUT)/old_glue.o: $(HERE)/sim/glue_old.cpp
	$(OLDC)
$(OUT)/old_not_used.o: $(HERE)/stubs/old/not_used.c
	$(CC) $(F) -c -o $@ $<
$(OUT)/old_%.o: $(HERE)/sim/%.cpp
	$(OLDC)
define original
$(OUT)/lib_$(basename $(notdir $(1))).o: $(1)
	@ln -sf $(1) $(OUT)/src/$(notdir $(1))
	$(if $(filter %.c,$(1)),$(CC),$(CXX) -std=gnu++17) $(F) $(if $(filter $(OLD)/%,$(1)),,-w) $(OLDF) $(OLDI) $(IDF) -MMD -MP -c -o $$@ $(OUT)/src/$(notdir $(1))
endef
$(foreach f,$(OLDSRC),$(eval $(call original,$(f))))

-include $(wildcard $(OUT)/*.d)
