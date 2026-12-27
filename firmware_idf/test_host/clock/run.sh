#!/bin/sh
# Tests the clock arithmetic on this computer (no keychain needed).
set -e
cd "$(dirname "$0")"
IDF=../..; INO=$IDF/../arduino/ai_keychain_note_taker; OUT=${TMPDIR:-/tmp}/keychain_clock_test
mkdir -p "$OUT"
g++ -std=gnu++17 -O1 -g -Wall -fsanitize=address,undefined -Istubs -I$IDF/components/arduino_compat/include -I$INO \
    -Wl,--wrap=time,--wrap=settimeofday test_clock.cpp $INO/wallclock.cpp $IDF/components/arduino_compat/src/WString.cpp -o "$OUT/test_clock"
"$OUT/test_clock"
