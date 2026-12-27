#!/bin/sh
# Tests the boot protection on this computer (no keychain needed). GUARD_DIR: another main/ folder to test.
set -e
cd "$(dirname "$0")"
IDF=../..; OUT=${TMPDIR:-/tmp}/keychain_guard_test; MAIN=${GUARD_DIR:-$IDF/main}
mkdir -p "$OUT"
sed "s#../../main/boot_guard.cpp#$(cd "$MAIN" && pwd)/boot_guard.cpp#" test_guard.cpp > "$OUT/test_guard.cpp"
g++ -std=gnu++17 -O1 -g -Wall -Wno-unused-function -fsanitize=address,undefined -Istubs -I"$MAIN" -I$IDF/components/arduino_compat/include \
    -I$IDF/components/link/include "$OUT/test_guard.cpp" $IDF/components/arduino_compat/src/WString.cpp $IDF/components/arduino_compat/src/Print.cpp -o "$OUT/test_guard" 2>&1
"$OUT/test_guard" > "$OUT/log.txt" 2>&1 || true
grep -v '^\[boot\]\|^\[test\]' "$OUT/log.txt" | tail -n 25
grep -q " 0 failed" "$OUT/log.txt"
