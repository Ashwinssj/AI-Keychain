#!/bin/bash
# The app logic (app.cpp with ui.cpp, wallclock.cpp and buttons.h) on this computer, in both builds: on the original
# Arduino libraries and on components/. Presses, messages from the phone, half an hour without a touch.
#
#   ./run.sh                   build in a temporary directory, run everything; exit code 0 = all fine
#   BUILD=/some/dir ./run.sh   keep the programs there
#
#   popups      a pop-up on a dark display is seen, whatever the millisecond it arrives in
#   openings    a page that opens with an effect doesn't flash up before it
#   untouched   asleep, dark, off after 10, 12, 30 minutes; pop-ups are seen all along
#   claude      the pages for the sessions on the laptop: what can be read, what is sent, and above all what is not
#   guards      the same pages: what must not happen there, whoever tries it and however unlucky the moment
#   same        random presses and messages: both builds answer the same and show the same
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../../.." && pwd)
new=$repo/firmware_idf/components display=$here/../display clock=$here/../clock/stubs
sketch=$repo/arduino/ai_keychain_note_taker
core=${ARDUINO_CORE:-$HOME/.arduino15/packages/esp32/hardware/esp32/3.3.12/cores/esp32}
lib=${ARDUINO_LIBRARIES:-$HOME/Arduino/libraries}
idf=${IDF_PATH:-$HOME/esp/esp-idf}/components
if [ -z "${BUILD:-}" ]; then BUILD=$(mktemp -d) || exit 1; trap 'rm -rf "$BUILD"' EXIT; fi
mkdir -p "$BUILD/original" "$BUILD/new" "$BUILD/crypto" && cd "$BUILD" && rm -f ./*/*.o ./*.so ./*.txt || exit 1

# The three lines of the real main loops that matter here.
loop() { grep -E '^  (uint32_t now = millis\(\);|App::loop\(|UI::frame\()' "$1"; }
loop "$sketch/ai_keychain_note_taker.ino" > original/main_loop.inc
loop "$repo/firmware_idf/main/main.cpp" > new/main_loop.inc
[ "$(cat original/main_loop.inc new/main_loop.inc | wc -l)" = 6 ] || { echo "FAIL: the main loop looks different now"; exit 1; }

# config.h has passwords in it: never show a source line.
common="-g -O2 -funsigned-char -fPIC -fvisibility=hidden -fno-diagnostics-show-caret -fdiagnostics-color=never -DSCREENS
 -I$here -I$display -I$clock -I$sketch"
original_="-DORIGINAL -DESP32 -DARDUINO_ARCH_ESP32 -DARDUINO=10819 -include $display/original_stubs/Arduino.h $common -Ioriginal -I$display/original_stubs
 -I$core -I$core/../../variants/XIAO_ESP32C3 -I$lib/Adafruit_GFX_Library/src -I$lib/Adafruit_BusIO -I$lib/Adafruit_SH110X -I$lib/FluxGarage_RoboEyes/src"
new_="-DARDUINO=10819 $common -Inew -I$display/idf_stubs -I$new/arduino_compat/include -I$new/gfx/include -I$new/gfx -I$new/display/include
 -I$new/display/src -I$new/roboeyes/include -I$idf/esp_driver_i2c/include -I$idf/hal/include -I$idf/soc/include -I$idf/soc/esp32c3/include
 -I$idf/soc/esp32c3/register -I$idf/esp_common/include"
crypto=$idf/mbedtls/mbedtls keys="-I$here/../crypto -I$crypto/include"
crypto_="-O2 -fPIC -fvisibility=hidden $keys"
export original_ new_ crypto_
{
  for f in $(cat "$here/../crypto/files"); do echo "crypto|-w|$crypto/library/$f.c"; done
  for f in "$lib"/Adafruit_GFX_Library/src/Adafruit_{GFX,GrayOLED}.cpp "$lib"/Adafruit_SH110X/Adafruit_{SH110X,SH1106G}.cpp \
           "$lib/Adafruit_BusIO/Adafruit_I2CDevice.cpp" "$core"/{Print,WString}.cpp "$core/stdlib_noniso.c"; do echo "original|-w|$f"; done
  for f in "$new/gfx/Adafruit_GFX.cpp" "$new/display/src/sh1106.cpp" "$new"/arduino_compat/src/{Print,WString}.cpp; do echo "new|-w|$f"; done
  for side in original new; do                       # hook/ goes before the display library: it tells the test what is drawn
    for f in app claude ui wallclock; do echo "$side|-w $keys -I$display/hook -I$sketch -include $display/hook/version.h -include $here/arduino_extra.h|$sketch/$f.cpp"; done
    echo "$side|-Wall -include $here/arduino_extra.h|$here/app_side.cpp"
    echo "$side|-Wall|$display/side.cpp"
  done
} | xargs -d '\n' -P 6 -I{} bash -c '
  IFS="|" read -r side options source <<< "$1"
  flags=${side}_; compiler="g++ -std=gnu++17"; flags=${!flags}
  if [ "${source##*.}" = c ]; then compiler=gcc; flags=${flags/-include*Arduino.h/}; fi
  $compiler $options $flags -c "$source" -o "$side/$(basename "${source%.*}").o"' _ {} || { echo "FAIL: it does not compile"; exit 1; }
wrap="-Wl,--wrap=time,--wrap=settimeofday"
g++ -shared $wrap original/*.o crypto/*.o -o app_arduino.so && g++ -shared $wrap new/*.o crypto/*.o -o app_native.so &&
  g++ -std=gnu++17 -g -O2 -Wall -include array $keys -I"$here" -I"$display" -I"$new/gfx" "$here/tests.cpp" crypto/*.o -o tests -ldl || { echo "FAIL: it does not link"; exit 1; }

printf '%s\n' "popups ./app_arduino.so" "popups ./app_native.so" "openings ./app_arduino.so" "openings ./app_native.so" "untouched ./app_arduino.so" \
  "untouched ./app_native.so" "rests ./app_arduino.so" "rests ./app_native.so" "buttons ./app_arduino.so" "buttons ./app_native.so" \
  "claude ./app_arduino.so" "claude ./app_native.so" "guards ./app_arduino.so" "guards ./app_native.so" "same ./app_arduino.so ./app_native.so 1 1000" "same ./app_arduino.so ./app_native.so 2 1000" "same ./app_arduino.so ./app_native.so 3 1000" |
  xargs -d '\n' -P 6 -I{} bash -c 'timeout 110 ./tests $1 > "$(echo "$1" | tr -c "a-z0-9\n" _).txt" 2>&1 || { echo "exit code $?" >> failed.log; exit 1; }' _ {}
failed=${PIPESTATUS[1]}
cut -c1-300 ./*.txt
rm -f failed.log
[ "$failed" = 0 ] && echo "=== PASS" || { echo "=== FAIL"; exit 1; }
