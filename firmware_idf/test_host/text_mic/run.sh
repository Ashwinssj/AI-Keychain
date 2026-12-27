#!/bin/bash
# String, Print and the microphone filter of this firmware against the original Arduino sources, on this computer.
#
#   ./run.sh                          build in a temporary directory, run all four, exit code 0 = everything equal
#   BUILD=/some/dir ./run.sh          keep the programs there (then e.g.: test_string 20000000 5  = more steps, other seed)
#   FIRMWARE=/a/copy ./run.sh         test another copy of firmware_idf
#
# The reference is the installed esp32 core 3.3.12 (String, Print) and arduino/ai_keychain_note_taker/audio.cpp.
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
fw=${FIRMWARE:-$(cd "$here/../.." && pwd)}
core=${ARDUINO_CORE:-$HOME/.arduino15/packages/esp32/hardware/esp32/3.3.12/cores/esp32}
original=$(cd "$here/../../../arduino/ai_keychain_note_taker" && pwd)/audio.cpp
for f in "$core/WString.cpp" "$core/Print.cpp" "$core/stdlib_noniso.c" "$original"; do
  [ -f "$f" ] || { echo "FAIL: the reference is missing: $f"; exit 1; }
done
if [ -z "${BUILD:-}" ]; then BUILD=$(mktemp -d) || exit 1; trap 'rm -rf "$BUILD"' EXIT; fi
mkdir -p "$BUILD" && cd "$BUILD" || exit 1
export here fw core original

compile() {                                        # one object file; char is unsigned on the chip
  local cc="g++ -std=gnu++17 -g1 -O1 -Wall -funsigned-char -fdiagnostics-color=never"
  local paths=(-I"$here" -I"$here/stubs" -I"$fw/components/arduino_compat/include" -I"$fw/main")
  local reference=(-DCORE_WSTRING_H="\"$core/WString.h\"" -DCORE_WSTRING_CPP="\"$core/WString.cpp\""
                   -DCORE_PRINT_H="\"$core/Print.h\"" -DCORE_PRINT_CPP="\"$core/Print.cpp\"")
  local new="-Wextra -Werror -fno-exceptions -fsanitize=address,undefined -fno-sanitize-recover=undefined"
  local old="-w -fsanitize=address"                # someone else's code: its own overflows are part of the comparison
  # config.h has passwords in it: never show a source line of it
  local mic=(-w -fno-diagnostics-show-caret -DORIGINAL_AUDIO_CPP="\"$original\"")
  case $1 in
    WString|Print) $cc $new "${paths[@]}" -c "$fw/components/arduino_compat/src/$1.cpp" -o "$1.o" ;;
    test_mic)      $cc ${new/-fno-exceptions/} "${paths[@]}" -c "$here/test_mic.cpp" -o "$1.o" ;;
    test_mic_fast) $cc -O2 "${paths[@]}" -c "$here/test_mic.cpp" -o "$1.o" ;;
    test_*|string_edges) $cc $new "${reference[@]}" "${paths[@]}" -c "$here/$1.cpp" -o "$1.o" ;;
    alloc)         $cc $old -fno-exceptions "${paths[@]}" -c "$here/alloc.cpp" -o "$1.o" ;;
    ref)           $cc $old -fno-exceptions "${reference[@]}" "${paths[@]}" -c "$here/ref.cpp" -o "$1.o" ;;
    ref_mic)       $cc $old "${mic[@]}" "${paths[@]}" -c "$here/ref_mic.cpp" -o "$1.o" ;;
    ref_mic_fast)  $cc -O2 -fwrapv "${mic[@]}" "${paths[@]}" -c "$here/ref_mic.cpp" -o "$1.o" ;;
    ref_rom)       gcc -g1 -O1 -Wall -c "$here/ref_rom.c" -o "$1.o" ;;
    ref_noniso)    gcc -g1 -O1 -w -funsigned-char -I"$here/stubs" -c "$core/stdlib_noniso.c" -o "$1.o" ;;
  esac
}
link() {
  local text=(-fsanitize=address,undefined -Wl,--wrap=malloc -Wl,--wrap=realloc -Wl,--wrap=free
              ref.o ref_noniso.o ref_rom.o alloc.o WString.o Print.o)
  case $1 in
    test_string)   g++ "${text[@]}" test_string.o string_edges.o -o "$1" ;;
    test_print)    g++ "${text[@]}" test_print.o -o "$1" ;;
    test_mic)      g++ -fsanitize=address,undefined ref_mic.o test_mic.o -o "$1" ;;
    test_mic_fast) g++ ref_mic_fast.o test_mic_fast.o -o "$1" ;;
  esac
}
run() {                                            # name, then its arguments
  "./$@" > "$1.txt" 2>&1 || { echo "exit code $?" >> "$1.txt"; exit 1; }
}
export -f compile link run
four() { xargs -P 4 -I{} bash -c "$1 {}"; }        # four at a time; fails if one of them fails

printf '%s\n' string_edges test_string test_print ref test_mic ref_mic test_mic_fast ref_mic_fast WString Print alloc ref_rom ref_noniso |
  four compile || { echo "FAIL: it does not compile"; exit 1; }
printf '%s\n' test_string test_print test_mic test_mic_fast | four link || { echo "FAIL: it does not link"; exit 1; }
printf '%s\n' "test_string 1000000" "test_print" "test_mic 50000" "test_mic_fast 200000" | four run
failed=$?

for t in test_string test_print test_mic test_mic_fast; do echo "=== $t"; cut -c1-600 "$t.txt"; done
if [ $failed -ne 0 ]; then echo "=== FAIL"; exit 1; fi
echo "=== PASS: all four"
