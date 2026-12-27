#!/bin/bash
# Builds in <build dir>:
#   old_net       arduino/.../net.cpp with the real Arduino libraries (WiFi, Network, Preferences, WebSockets)
#   new_net       main/net.cpp with components/link, main/settings.cpp and components/arduino_compat
#   new_net_asan  the same, all firmware files with the address and undefined-behaviour sanitizers
# all on the simulated radio, sockets, flash and phones in sim/.
#
#   build.sh <build dir> [make target ...]
#   NEW_NET=/a/copy/of/net.cpp build.sh ...      test another version of net.cpp
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
fw=$(cd "$here/../.." && pwd)
old=$(cd "$fw/../arduino/ai_keychain_note_taker" && pwd)
idf=${IDF_PATH:-$HOME/esp/esp-idf}/components
core=${ARDUINO_CORE:-$HOME/.arduino15/packages/esp32/hardware/esp32/3.3.12}
libs=${ARDUINO_LIBRARIES:-$HOME/Arduino/libraries}
net=${NEW_NET:-$fw/main/net.cpp}
out=$1; shift
for f in "$idf/esp_wifi/include/esp_wifi.h" "$core/libraries/WiFi/src/STA.cpp" "$libs/WebSockets/src/WebSocketsClient.cpp" "$net"; do
  [ -f "$f" ] || { echo "missing: $f" >&2; exit 1; }
done
mkdir -p "$out/gen" "$out/src"

# config.h without its secrets: a few harmless settings as they are; Wi-Fi names, passwords and the server come
# from the scenario.
{
  echo '#pragma once'
  echo '#define FW_VERSION "0.0.0"'                    # the two builds have different ones
  grep -E '^#define (SERVER_WS_PORT|DISCOVERY_PORT|DEVICE_HOSTNAME|STAT_INTERVAL_MS)[[:space:]]' "$old/config.h"
  echo 'const char* simDefault(const char* name);'
  for d in DEFAULT_WIFI_SSID DEFAULT_WIFI_PASS DEFAULT_HOTSPOT_SSID DEFAULT_HOTSPOT_PASS DEFAULT_SERVER_HOST; do
    echo "#define $d simDefault(\"$d\")"
  done
} > "$out/gen/config.new"
cmp -s "$out/gen/config.new" "$out/gen/config.h" || cp "$out/gen/config.new" "$out/gen/config.h"

idfinc=""
for d in esp_wifi/include esp_netif/include esp_event/include esp_common/include nvs_flash/include \
         esp_partition/include esp_hw_support/include lwip/include/apps esp_phy/include \
         wpa_supplicant/esp_supplicant/include esp_system/include esp_rom/include; do
  idfinc="$idfinc -isystem $idf/$d"
done

cat > "$out/Makefile" <<M
CXX ?= g++
CC ?= gcc
IDF := $idfinc
HERE := $here
FW := $fw
OUT := $out
CORE := $core
LIBS := $libs
OLD := $old
NET := $net
include $here/rules.mk
M
exec make -s -j"${JOBS:-4}" -f "$out/Makefile" "${@:-all}"
