#!/bin/bash
# The network rules (main/net.cpp: which Wi-Fi, when to try again, how the phone is found, what is reported)
# against the original (arduino/ai_keychain_note_taker/net.cpp), in simulated worlds on this computer.
#
#   ./run.sh                             build in a temporary directory, run everything; exit code 0 = as expected
#   BUILD=/some/dir ./run.sh             keep the programs and all records there (runs/<world>.<old|new|asan>.log)
#   NEW_NET=/a/copy/of/net.cpp ./run.sh  test another version of the new net.cpp
#   STRICT=1 ./run.sh                    bugs that are known and not repaired yet count as failures, too
#   WORLDS=1000 ./run.sh                 more random worlds
#   ./check.py $BUILD show "router restarts" 20 70 WA      one world, both records side by side
#
# Real code: net.cpp of both; Arduino's WiFi, Network, Preferences and WebSockets libraries under the old one;
# components/link (wifi_sta, ws_client), settings.cpp and arduino_compat under the new one. Simulated (sim/): the
# clock and the tasks, the radio driver, sockets, flash, the phones with their app, the user, the microphone. One
# hour of keychain time takes 0.3 s.
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
if [ -z "${BUILD:-}" ]; then
  BUILD=$(mktemp -d "${TMPDIR:-/tmp}/network_rules.XXXXXX") || exit 1
  trap 'rm -rf "${BUILD:?}"' EXIT
fi
start=$SECONDS
"$here/build.sh" "$BUILD" || { echo "FAIL: build"; exit 1; }
echo "built in $((SECONDS - start)) s"
python3 -B "$here/check.py" "$BUILD"
result=$?
echo "$([ $result = 0 ] && echo PASS || echo FAIL) in $((SECONDS - start)) s"
exit $result
