#!/bin/bash
# The display driver (components/display on components/gfx) against the original Arduino libraries, on this computer.
#
#   ./run.sh                          build in a temporary directory, run everything; exit code 0 = all equal
#   BUILD=/some/dir ./run.sh          keep the programs and their output there
#   DRIVER=/a/copy ./run.sh           test another copy of components/display
#
#   test_fuzz     the same random drawing calls on both, all 1024 bytes compared after every call
#   test_panel    the I2C traffic of both into a model of the SH1106: does the glass show the picture?
#   test_faults   lost writes, a broken wire, voltage dips: how long until the picture is right again?
#   test_start    one transfer lost during the start: is everything after that as good as after a perfect start?
#   test_screens  ui.cpp on both, through every screen and overlay: every displayed frame, byte by byte
#
# "checked": the drivers and the screens with the address and undefined-behaviour sanitizers in them. "fast": without,
# and more of it.
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../../.." && pwd)
new=$repo/firmware_idf/components
driver=${DRIVER:-$new/display}
sketch=$repo/arduino/ai_keychain_note_taker
core=${ARDUINO_CORE:-$HOME/.arduino15/packages/esp32/hardware/esp32/3.3.12/cores/esp32}
lib=${ARDUINO_LIBRARIES:-$HOME/Arduino/libraries}
idf=${IDF_PATH:-$HOME/esp/esp-idf}/components
for f in "$core/WString.cpp" "$lib/Adafruit_SH110X/Adafruit_SH1106G.cpp" "$idf/esp_driver_i2c/include/driver/i2c_master.h"; do
  [ -f "$f" ] || { echo "FAIL: the reference is missing: $f"; exit 1; }
done
if [ -z "${BUILD:-}" ]; then BUILD=$(mktemp -d) || exit 1; trap 'rm -rf "$BUILD"' EXIT; fi
mkdir -p "$BUILD" && cd "$BUILD" && rm -rf checked fast ./*.txt && mkdir checked fast || exit 1

original_="-DORIGINAL -DESP32 -DARDUINO_ARCH_ESP32 -DARDUINO=10819 -include $here/original_stubs/Arduino.h -I$here -I$here/original_stubs
 -I$core -I$core/../../variants/XIAO_ESP32C3 -I$lib/Adafruit_GFX_Library/src -I$lib/Adafruit_BusIO -I$lib/Adafruit_SH110X
 -I$lib/FluxGarage_RoboEyes/src -I$sketch"
new_="-DARDUINO=10819 -I$here -I$here/idf_stubs -I$new/arduino_compat/include -I$new/gfx/include -I$new/gfx -I$driver/include -I$driver/src
 -I$new/roboeyes/include -I$sketch -I$idf/esp_driver_i2c/include -I$idf/hal/include -I$idf/soc/include -I$idf/soc/esp32c3/include
 -I$idf/soc/esp32c3/register -I$idf/esp_common/include"
export original_ new_

# object|which side|options|source. Warnings only for our own code. ui.cpp includes config.h, which has passwords
# in it: compile() never shows a source line.
objects() {
  local f
  for f in "$lib"/Adafruit_GFX_Library/src/Adafruit_{GFX,GrayOLED}.cpp "$lib"/Adafruit_SH110X/Adafruit_{SH110X,SH1106G}.cpp \
           "$lib/Adafruit_BusIO/Adafruit_I2CDevice.cpp" "$core"/{Print,WString}.cpp "$core/stdlib_noniso.c"; do
    echo "original_$(basename "${f%.*}")|original_|-w|$f"
  done
  for f in "$new/gfx/Adafruit_GFX.cpp" "$new"/arduino_compat/src/{Print,WString}.cpp; do echo "new_$(basename "${f%.*}")|new_|-w|$f"; done
  echo "new_sh1106|new_|-Wall -Wextra|$driver/src/sh1106.cpp"
  local side
  for side in original_ new_; do
    echo "${side}driver_side|$side|-Wall|$here/side.cpp"
    echo "${side}ui_side|$side|-Wall -DSCREENS|$here/side.cpp"
    echo "${side}ui_api|$side|-Wall|$here/ui_side.cpp"
    echo "${side}ui_screens|$side|-w -I$here/hook -I$sketch -include $here/hook/version.h|$sketch/ui.cpp"
  done
  for f in fuzz panel faults start screens; do echo "test_$f||-Wall -I$here|$here/test_$f.cpp"; done
}
compile() {                                         # char is unsigned on the chip
  local how=${1%%/*} object side options source
  IFS='|' read -r object side options source <<< "${1#*/}"
  local flags="-g -funsigned-char -fPIC -fvisibility=hidden -fno-diagnostics-show-caret -fdiagnostics-color=never"
  if [ "$how" = checked ]; then flags="$flags -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined"; else flags="$flags -O2"; fi
  local c="g++ -std=gnu++17"
  if [ "${source##*.}" = c ]; then c=gcc; side_=${original_/-include*Arduino.h/}; else side_=${side:+${!side}}; fi
  $c $flags $options $side_ -c "$source" -o "$how/$object.o"       # options first: hook/ goes before the library
}
link() {
  local how=${1%%/*} name=${1#*/} s=
  [ "$how" = checked ] && s="-fsanitize=address,undefined"
  cd "$how" || return 1
  case $name in
    original.so)    g++ $s -shared original_{Adafruit_*,Print,WString,stdlib_noniso,driver_side}.o -o "$name" ;;
    ui_original.so) g++ $s -shared original_{Adafruit_*,Print,WString,stdlib_noniso,ui_*}.o -o "$name" ;;
    new.so)         g++ $s -shared new_{Adafruit_*,sh1106,Print,WString,driver_side}.o -o "$name" ;;
    ui_new.so)      g++ $s -shared new_{Adafruit_*,sh1106,Print,WString,ui_*}.o -o "$name" ;;
    test_*)         g++ $s "../fast/$name.o" -o "$name" -ldl ;;     # the tests themselves are compiled only once
  esac
}
run() {                                             # output file, directory, program, its arguments
  local out=$1; shift
  cd "$1" && shift && timeout 120 "./$@" > "../$out.txt" 2>&1 || { echo "exit code $?" >> "../$out.txt"; return 1; }
}
export -f compile link run
export ASAN_OPTIONS=detect_odr_violation=0          # both sides have the same names, on purpose
four() { xargs -d '\n' -P 4 -I{} bash -c "$1" _ {}; }                # four at a time; fails if one of them fails

{ objects | grep -v '^test_' | sed 's|^|checked/|'; objects | sed 's|^|fast/|'; } | four 'compile "$1"' 2>&1 | tee compile.txt
[ "${PIPESTATUS[1]}" -eq 0 ] || { echo "FAIL: it does not compile"; exit 1; }
printf '%s\n' {checked,fast}/{original.so,new.so,ui_original.so,ui_new.so,test_fuzz,test_panel,test_faults,test_start,test_screens} | four 'link "$1"' ||
  { echo "FAIL: it does not link"; exit 1; }
printf '%s\n' "screens_checked checked test_screens ./ui_original.so ./ui_new.so 1 600 600" \
  "faults_checked checked test_faults ./new.so 1" \
  "fuzz_checked checked test_fuzz ./original.so ./new.so 5 100000" \
  "panel_checked checked test_panel ./original.so ./new.so 1" \
  "fuzz_1 fast test_fuzz ./original.so ./new.so 1 700000" "fuzz_2 fast test_fuzz ./original.so ./new.so 2 700000" \
  "fuzz_3 fast test_fuzz ./original.so ./new.so 3 700000" \
  "screens_2 fast test_screens ./ui_original.so ./ui_new.so 2 4000 4000" \
  "screens_3 fast test_screens ./ui_original.so ./ui_new.so 3 4000 4000" \
  "faults_2 fast test_faults ./new.so 2" "start checked test_start ./new.so" | four 'run $1'
failed=${PIPESTATUS[1]}

for f in fuzz_checked fuzz_1 fuzz_2 fuzz_3 panel_checked faults_checked faults_2 start screens_checked screens_2 screens_3; do
  echo "=== $f"
  cut -c1-420 "$f.txt"
done
if [ "$failed" -ne 0 ]; then echo "=== FAIL"; exit 1; fi
echo "=== PASS"
