#!/usr/bin/env bash
# Build the AI Keychain Android app without Gradle.
#   ./build.sh            -> ai-keychain.apk
#   ./build.sh install    -> build + install on the USB-connected phone (adb)
#
# Toolchain (one-time, ~345 MB) in ~/.android-build:
#   jdk/        Temurin JDK 21           (javac, keytool)
#   sdk/build-tools/<ver>/                (aapt2, d8, zipalign, apksigner)
#   sdk/platforms/<android-35*>/android.jar
#   libs/vosk/  classes.jar + libvosk.so        (com.alphacephei:vosk-android:0.3.75, arm64)
#   libs/jna/   classes.jar + libjnidispatch.so (net.java.dev.jna:jna:5.18.1 aar, arm64)
# The offline speech model (~/vosk-model-small-en-us-0.15) is bundled into the APK.
set -euo pipefail
cd "$(dirname "$0")"

TOOLS="${ANDROID_BUILD_HOME:-$HOME/.android-build}"
BT="$(ls -d "$TOOLS"/sdk/build-tools/* | head -n1)"
ANDROID_JAR="$(ls -d "$TOOLS"/sdk/platforms/* | head -n1)/android.jar"
export JAVA_HOME="$TOOLS/jdk"
export PATH="$JAVA_HOME/bin:$PATH"
LIBS="$TOOLS/libs"                       # vosk-android + jna (classes.jar + arm64 .so)
MODEL="${VOSK_MODEL:-$HOME/vosk-model-small-en-us-0.15}"
VERSION_CODE=28
VERSION_NAME=2.8.0

rm -rf build
mkdir -p build/gen build/classes build/dex build/assets/web build/lib/arm64-v8a

echo "[1/6] resources (+ app UI from ../phone_server/static, + offline speech model)"
cp -r assets/. build/assets/
cp ../phone_server/static/index.html build/assets/web/
cp -r ../phone_server/static build/assets/web/static
cp -r "$MODEL" "build/assets/$(basename "$MODEL")"
rm -f "build/assets/$(basename "$MODEL")/README"
cp "$LIBS/vosk/libvosk.so" "$LIBS/jna/libjnidispatch.so" build/lib/arm64-v8a/
"$BT/aapt2" compile --dir res -o build/res.zip
"$BT/aapt2" link -o build/unsigned.apk -I "$ANDROID_JAR" --manifest AndroidManifest.xml -A build/assets \
  --java build/gen --min-sdk-version 24 --target-sdk-version 33 \
  --version-code "$VERSION_CODE" --version-name "$VERSION_NAME" build/res.zip

echo "[2/6] java"
CP="$ANDROID_JAR:$BT/core-lambda-stubs.jar:$LIBS/vosk/classes.jar:$LIBS/jna/classes.jar"
javac -source 8 -target 8 -Xlint:-options -encoding UTF-8 -bootclasspath "$ANDROID_JAR" -classpath "$CP" \
  -d build/classes $(find src build/gen -name '*.java')

echo "[3/6] dex"
"$BT/d8" --release --min-api 24 --lib "$ANDROID_JAR" --output build/dex \
  $(find build/classes -name '*.class') "$LIBS/vosk/classes.jar" "$LIBS/jna/classes.jar"
(cd build/dex && zip -q -j ../unsigned.apk classes*.dex)
(cd build && zip -q -r unsigned.apk lib)

echo "[4/6] align"
"$BT/zipalign" -f -p 4 build/unsigned.apk build/aligned.apk

echo "[5/6] sign"
if [ ! -f debug.keystore ]; then
  keytool -genkeypair -keystore debug.keystore -storepass android -keypass android -alias aikc \
    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=AI Keychain" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks debug.keystore --ks-pass pass:android --key-pass pass:android \
  --out ai-keychain.apk build/aligned.apk
"$BT/apksigner" verify ai-keychain.apk

echo "[6/6] done: $(pwd)/ai-keychain.apk ($(du -h ai-keychain.apk | cut -f1))"
if [ "${1:-}" = "install" ]; then
  adb install --no-incremental -r ai-keychain.apk      # the whole file at once: the cable may be pulled out right after
  adb shell monkey -p com.aikeychain.app -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1 || true
fi
