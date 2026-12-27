#!/bin/bash
# The helper with the real programs around it (about half a minute). Exit code 0 = all fine.
#
#   ./run.sh              everything, side by side
#   ./run.sh app lists    only these parts (see PARTS in test_helper.py)
#
# Needs Claude Code (claude), the ESP-IDF sources (their encryption library) and the JDK that builds the app, but no sign-in,
# no keychain and no phone.
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
out=$(mktemp -d) || exit 1; trap 'rm -rf "$out"' EXIT
export PHONE_PROGRAM=$out/phone; mkdir "$PHONE_PROGRAM"
"${JDK:-$HOME/.android-build/jdk/bin}/javac" -Xlint:all -Werror -encoding UTF-8 -d "$PHONE_PROGRAM" "$here/PhoneProgram.java" \
  "$here/../../android_app/src/com/aikeychain/app/ClaudeLink.java" & java=$!
"$here/build_keychain.sh" "$out/keychain" && wait $java || { echo "FAIL: it does not compile"; exit 1; }
parts=${*:-link phones lists free refused signed_out several away app app_tools rough ends keys}
printf '%s\n' $parts | xargs -P 6 -I{} bash -c 'timeout 170 python3 -B "$1/test_helper.py" "$2/keychain" {} > "$2/{}.txt" 2>&1 || touch "$2/failed"' _ "$here" "$out"
for p in $parts; do cat "$out/$p.txt"; done
[ -e "$out/failed" ] && { echo "=== FAIL"; exit 1; }
echo "=== PASS"
