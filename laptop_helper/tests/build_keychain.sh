#!/bin/bash
# build_keychain.sh <program>: the keychain's end of the link (keychain.cpp) for this computer
set -eu
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../.." && pwd)
crypto=${IDF_PATH:-$HOME/esp/esp-idf}/components/mbedtls/mbedtls compat=$repo/firmware_idf/components/arduino_compat
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
# config.h has passwords in it: never show a source line, and nothing but the version comes in from it here.
echo '#define FW_VERSION "test"' > "$work/config.h"
cp "$repo/arduino/ai_keychain_note_taker/claude.cpp" "$repo/arduino/ai_keychain_note_taker/claude.h" "$repo/arduino/ai_keychain_note_taker/net.h" "$work/"
cc="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -funsigned-char -w -I$work -I$repo/firmware_idf/test_host/crypto -I$crypto/include"
cxx="$cc -std=gnu++17 -DARDUINO=10819 -I$here/stubs -I$compat/include"
{ for f in $(cat "$repo/firmware_idf/test_host/crypto/files"); do echo "gcc $cc -c $crypto/library/$f.c -o $work/$f.o"; done
  for f in "$compat"/src/{Print,WString}.cpp "$work/claude.cpp" "$here/keychain.cpp"; do echo "g++ $cxx -c $f -o $work/$(basename "$f" .cpp).o"; done
} | xargs -d '\n' -P 6 -I{} bash -c '{}'
g++ -fsanitize=address,undefined "$work"/*.o -o "$1"
