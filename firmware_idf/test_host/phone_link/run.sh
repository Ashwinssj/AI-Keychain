#!/bin/bash
# The WebSocket client (components/link/src/ws_client.cpp) on this computer, against servers that behave and
# servers that don't, and against the library it replaces.
#
#   ./run.sh                          build in a temporary directory, run everything; exit code 0 = all fine
#   BUILD=/some/dir ./run.sh          keep the programs and their output there (then e.g.: AIR=1 ./tests_lwip heartbeat_silence)
#   CLIENT=/a/copy ./run.sh           test another copy: a directory with ws_client.cpp and ws_client.h
#
#   tests_linux    tests.cpp on this computer's sockets, in virtual time (sim/): 40 minutes of device time in seconds
#   tests_lwip     the same on ESP-IDF's own lwIP with the settings of firmware_idf/sdkconfig, and a radio that loses packets
#   compare        the same scenarios on the new client and on the original library (WebSocketsClient, NetworkClient and
#                  lwIP as the Arduino core sets it up); compare.py lists every difference that is allowed
#   servers.py     real time, real servers: python websockets as phone_server/ and tools/keychain_bench.py use it, and the
#                  Android app's KeychainServer.java
#
# Everything has the address and undefined-behaviour sanitizers in it, except ws_host_fast. Names are never looked up
# on the network, and all connections stay on this computer.
set -u
ulimit -c 0
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../../.." && pwd)
link=$repo/firmware_idf/components/link
if [ -n "${CLIENT:-}" ]; then client=$CLIENT/ws_client.cpp header=$CLIENT; else client=$link/src/ws_client.cpp header=$link/include; fi
idf=${IDF_PATH:-$HOME/esp/esp-idf}/components
lwip=$idf/lwip
arduino=${ARDUINO_PACKAGES:-$HOME/.arduino15/packages/esp32}
core=$arduino/hardware/esp32/3.3.12
websockets=${ARDUINO_LIBRARIES:-$HOME/Arduino/libraries}/WebSockets/src
jdk=${JDK:-$HOME/.android-build/jdk/bin}
for f in "$client" "$header/ws_client.h" "$repo/firmware_idf/sdkconfig" "$lwip/lwip/src/core/tcp.c" "$core/cores/esp32/WString.cpp" \
         "$websockets/WebSocketsClient.cpp" "$arduino/tools/esp32c3-libs/3.3.12/sdkconfig"; do
  [ -f "$f" ] || { echo "FAIL: missing: $f"; exit 1; }
done
if [ -z "${BUILD:-}" ]; then BUILD=$(mktemp -d) || exit 1; trap 'rm -rf "$BUILD"' EXIT; fi
mkdir -p "$BUILD" && cd "$BUILD" && rm -rf new original common core java.classes ./*.txt && mkdir new original common core || exit 1
began=$(date +%s.%N)

# lwIP's settings as macros. A phone's sockets have no limit of 6 unread packets: mailboxFor() is in sim/stack_lwip.cpp.
settings() {
  awk -F= '/^CONFIG_(LWIP|IDF_TARGET|ESP_NETIF|FREERTOS_HZ)/ {v = $0; sub(/^[^=]*=/, "", v); if (v == "y") v = 1; print "#define " $1 " " v}' "$1" |
    sed -E 's/(CONFIG_LWIP_TCP_RECVMBOX_SIZE) ([0-9]+)/\1 mailboxFor(\2)/'
}
settings "$repo/firmware_idf/sdkconfig" > new/sdkconfig.h
settings "$arduino/tools/esp32c3-libs/3.3.12/sdkconfig" | grep -vE 'PPP|NAPT|IPV6|IP6|ND6|MLD|HOOK_NETCONN|DHCP_GET_NTP' > original/sdkconfig.h
grep -q RECVMBOX new/sdkconfig.h && grep -q RECVMBOX original/sdkconfig.h || { echo "FAIL: unexpected sdkconfig"; exit 1; }
for f in WString Print Stream StreamString IPAddress; do ln -s "$core/cores/esp32/$f.cpp" "$core/cores/esp32/$f.h" core/; done
for f in Client.h Printable.h WCharacter.h esp_arduino_version.h pgmspace.h stdlib_noniso.c stdlib_noniso.h; do ln -s "$core/cores/esp32/$f" core/; done
ln -s "$core/libraries/Network/src/NetworkClient.cpp" "$core/libraries/Network/src/NetworkClient.h" core/   # not the other headers there

# ---------------------------------------------------------------- compiling, 4 at a time
job() { local out=$1; shift; echo "$* -o $out || { echo 'FAIL: $out'; exit 1; }"; }          # job object command...
check="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
ours="g++ -g1 -O1 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter $check"
theirs="-g1 -O1 -w -fsanitize=address"
stack="-I$here/sim/lwip -I$here/sim -I$lwip/include -I$lwip/include/apps -I$lwip/include/apps/sntp -I$lwip/lwip/src/include
 -I$lwip/port/include -I$lwip/port/freertos/include -I$lwip/port/esp32xx/include"
esp="-DON_LWIP=1 -DESP_PLATFORM -include newlib.h"
mine="-I$header -I$link/include -I$here"
{
  linux="$ours -DON_LWIP=0 $mine"
  # -O0: compiles three times as fast
  job common/tests.o        $linux -std=gnu++20 -O0 -c $here/tests.cpp
  job common/client.o       $linux -std=gnu++17 -c $client
  job common/device.o       $linux -std=gnu++20 -c $here/device.cpp
  job common/stack.o        $linux -std=gnu++20 -c $here/sim/stack_linux.cpp
  job common/sim.o          $linux -std=gnu++20 -c $here/sim/sim.cpp
  chip="$ours $esp -Inew $stack $mine"
  job new/tests.o           $chip -std=gnu++20 -O0 -c $here/tests.cpp
  job new/client.o          $chip -std=gnu++17 -c $client
  job new/device.o          $chip -std=gnu++20 -c $here/device.cpp
  job new/stack.o           $chip -std=gnu++20 -c $here/sim/stack_lwip.cpp
  job new/rtos.o            $chip -std=gnu++20 -c $here/sim/rtos.cpp
  job new/compare.o         $chip -std=gnu++20 -O0 -c $here/compare.cpp
  old="$theirs $esp -DORIGINAL=1 -DESP32 -DARDUINO=10812 -DESP_IDF_VERSION_MAJOR=5 -Ioriginal -I$here/original -Icore $stack
   -I$idf/esp_netif/include -I$websockets -I$link/include -I$here"
  for f in WString Print Stream StreamString IPAddress NetworkClient; do job original/$f.o g++ -std=gnu++20 $old -c core/$f.cpp; done
  for f in WebSockets WebSocketsClient; do job original/$f.o g++ -std=gnu++20 $old -c $websockets/$f.cpp; done
  job original/noniso.o     gcc $old -c core/stdlib_noniso.c
  job original/cencode.o    gcc $theirs -c $websockets/libb64/cencode.c
  job original/arduino.o    g++ -std=gnu++20 $old -c $here/original/arduino.cpp
  job original/device.o     g++ -std=gnu++20 $old -c $here/device.cpp
  job original/stack.o      g++ -std=gnu++20 $old -c $here/sim/stack_lwip.cpp
  job original/rtos.o       g++ -std=gnu++20 $old -c $here/sim/rtos.cpp
  job original/compare.o    g++ -std=gnu++20 $old -O0 -c $here/compare.cpp
  job ws_host               $ours -std=gnu++17 $mine $here/ws_host.cpp $client
  job ws_host_fast          g++ -std=gnu++17 -O2 $mine $here/ws_host.cpp $client
  for side in new original; do
    for f in api/{api_lib,api_msg,err,netbuf,netdb,netifapi,sockets,tcpip} netif/ethernet core/{def,dns,inet_chksum,init,ip,mem,memp} \
             core/{netif,pbuf,raw,stats,sys,tcp,tcp_in,tcp_out,timeouts,udp} core/ipv4/{icmp,igmp,ip4,ip4_addr,ip4_frag,etharp,dhcp,acd}; do
      job $side/lwip_$(basename $f).o gcc -std=gnu17 $theirs -DESP_LWIP_COMPONENT_BUILD $esp -I$side $stack -c $lwip/lwip/src/$f.c
    done
    for f in port/sockets_ext port/hooks/lwip_default_hooks; do
      job $side/lwip_$(basename $f).o gcc -std=gnu17 $theirs -DESP_LWIP_COMPONENT_BUILD $esp -I$side $stack -c $lwip/$f.c
    done
    job $side/lwip_sys_arch.o gcc -std=gnu17 $theirs -DESP_LWIP_COMPONENT_BUILD $esp -I$here/sim/lwip_sys -I$side $stack -c $lwip/port/freertos/sys_arch.c
  done
} | tr '\n' ' ' | sed 's/exit 1; } /exit 1; }\n/g' > jobs.txt
xargs -P4 -d '\n' -I{} sh -c '{}' < jobs.txt 2>&1 | tee compile.txt
if grep -q "^FAIL" compile.txt; then echo "FAIL: does not compile"; exit 1; fi

wrap() { printf -- '-Wl,--wrap=%s ' "$@"; }
sockets=$(wrap socket accept connect shutdown close send recv select usleep getaddrinfo realloc)
chips=$(wrap lwip_{socket,accept,connect,shutdown,send,recv} close fcntl select usleep realloc)
g++ $check common/*.o $sockets -o tests_linux &&
g++ $check common/sim.o new/{tests,client,device,stack,rtos}.o new/lwip_*.o $chips -o tests_lwip &&
g++ $check common/sim.o new/{compare,client,device,stack,rtos}.o new/lwip_*.o $chips -o compare_new &&
g++ $check common/sim.o original/*.o $chips -o compare_original || { echo "FAIL: does not link"; exit 1; }

# KeychainServer.java as it is, with stand-ins for the classes around it
java=()
if [ -x "$jdk/javac" ]; then
  "$jdk/javac" -encoding UTF-8 -d java.classes $(find "$here/java" -name '*.java') \
      "$repo/android_app/src/com/aikeychain/app/KeychainServer.java" > java.txt 2>&1 ||
    { cat java.txt; echo "FAIL: KeychainServer.java needs something that java/ does not have"; exit 1; }
  java=("$PWD/java.classes" "$jdk/java")
else
  echo "SKIPPED: no JDK in $jdk - the Android app's server is NOT tested"
fi
printf 'compiled in %.0f s\n' "$(echo "$(date +%s.%N) - $began" | bc)"

# ---------------------------------------------------------------- running, all at once
./tests_linux > tests_linux.txt 2>&1 & linux=$!
./tests_lwip > tests_lwip.txt 2>&1 & chip=$!
{ ./compare_new > compare_new.txt 2>&1 & ./compare_original > compare_original.txt 2>&1 & wait; } &
both=$!
python3 "$here/servers.py" ./ws_host ./ws_host_fast "${java[@]}" > servers.txt 2>&1 & servers=$!
bad=0
wait $linux || bad=1
wait $chip || bad=1
wait $both
python3 "$here/compare.py" compare_original.txt compare_new.txt > compare.txt 2>&1 || bad=1
wait $servers || bad=1
for f in tests_linux tests_lwip compare servers; do
  echo "== $f"
  grep -vE '^ok |makecontext' $f.txt           # with BUILD set, $BUILD/*.txt has every test
done
printf '%s in %.0f s\n' "$([ $bad = 0 ] && echo "ALL PASSED" || echo "FAILED")" "$(echo "$(date +%s.%N) - $began" | bc)"
exit $bad
