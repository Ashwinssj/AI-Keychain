#!/bin/bash
# Switching on and off, crashes, an empty battery, a keychain that is left alone: the real main.cpp, power.cpp,
# boot_guard.cpp, supervisor.cpp and app.cpp on a pretend chip, on this computer. Display, microphone and network are
# simple stand-ins. The same with the Arduino sketch and its power.cpp. What is tested: see the top of worlds.cpp.
#
#   ./run.sh                   build in a temporary directory, run everything; exit code 0 = all fine
#   BUILD=/some/dir ./run.sh   keep the program there
#   REPO=/another/copy ./run.sh    test another copy of the project
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=${REPO:-$(cd "$here/../../.." && pwd)}
main=$repo/firmware_idf/main lib=$repo/firmware_idf/components sketch=$repo/arduino/ai_keychain_note_taker
if [ -z "${BUILD:-}" ]; then BUILD=$(mktemp -d) || exit 1; trap 'rm -rf "$BUILD"' EXIT; fi
mkdir -p "$BUILD/new" "$BUILD/sketch" && cd "$BUILD" && rm -f ./*/*.o ./*.txt ./*.log power power_sketch || exit 1
sed 's/Serial.setTxTimeoutMs(0);//' "$sketch/ai_keychain_note_taker.ino" > sketch.inc

# config.h has passwords in it: never show a source line.
export flags="-std=gnu++17 -g -O2 -funsigned-char -fno-diagnostics-show-caret -fdiagnostics-color=never -I$here/stubs -I$here -I$PWD
 -I$main -I$lib/arduino_compat/include -I$lib/link/include -I$sketch"
# folder of the object file, warnings, source
printf '%s\n' "new -w $main/main.cpp" "new -w $main/power.cpp" "new -w $main/boot_guard.cpp" "new -w $main/supervisor.cpp" \
  "sketch -w $here/sketch.cpp" "sketch -w $sketch/power.cpp" ". -w $sketch/app.cpp" ". -w $lib/arduino_compat/src/WString.cpp" \
  ". -w $lib/arduino_compat/src/Print.cpp" ". -Wall $here/chip.cpp" ". -Wall $here/worlds.cpp" |
  xargs -d '\n' -P 4 -I{} bash -c 'set -- $1; g++ $flags $2 -c "$3" -o "$1/$(basename "${3%.*}").o"' _ {} &&
  g++ ./*.o new/*.o -o power && g++ ./*.o sketch/*.o -o power_sketch || { echo "FAIL: it does not build"; exit 1; }

printf '%s\n' "power left 1 700" "power left 2 700" "power left 3 700" "power scenarios" "power presses 1 1500" "power presses 2 1500" \
  "power trouble 1 1000" "power trouble 2 1000" "power_sketch scenarios" "power_sketch left 4 300" |
  xargs -d '\n' -P 6 -I{} bash -c 'timeout 110 ./$1 > "$(echo "$1" | tr " " _).txt" 2>&1 || { echo "exit code $?" >> failed.log; exit 1; }' _ {}
failed=${PIPESTATUS[1]}
cut -c1-220 power_scenarios.txt power_presses_*.txt power_trouble_*.txt power_left_*.txt
echo "The Arduino sketch:"
cut -c1-220 power_sketch_*.txt
if [ "$failed" -ne 0 ]; then echo "=== FAIL"; exit 1; fi
echo "=== PASS"
