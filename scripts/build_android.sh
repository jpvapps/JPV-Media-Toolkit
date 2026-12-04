#!/usr/bin/env bash
# Builds JPV Media Toolkit for Android into dist/ (adapted from the JPV Video
# Editor 1.1.0 script: same NDK / JDK 17 / per-ABI FFmpeg / 16 KB alignment):
#   JPVMediaToolkit-arm64-v8a.apk    primary: almost every phone / tablet since ~2017
#   JPVMediaToolkit-armeabi-v7a.apk  older 32-bit ARM devices
#   JPVMediaToolkit-x86_64.apk       emulators / Chromebooks
#   JPVMediaToolkit-universal.apk    all three ABIs in one (larger)
#   JPVMediaToolkit.aab              Android App Bundle (Play Store)
# Application ID: com.jpvapps.mediatoolkit
# Requirements: Flutter 3.50+, Android SDK + NDK r28, JDK 17, internet.
# FFmpeg: JMT_FFMPEG_ANDROID=<dir from build_ffmpeg_android.sh>; built when unset.
# Signing: android/key.properties (see BUILD_GUIDE.md); debug key otherwise.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [[ -z "${JMT_FFMPEG_ANDROID:-}" ]]; then
  export JMT_FFMPEG_ANDROID="$ROOT/build/ffmpeg-android"
  [[ -d "$JMT_FFMPEG_ANDROID/jniLibs/arm64-v8a" ]] || bash "$ROOT/scripts/build_ffmpeg_android.sh" "$JMT_FFMPEG_ANDROID"
fi
cd "$ROOT/app"

echo "==> Platform scaffolding (only adds missing files)"
flutter create --platforms=android,windows --org com.jpvapps --project-name jpv_media_toolkit . >/dev/null
rm -f test/widget_test.dart # generated Flutter template (the real tests live in packages/media_toolkit/test)
rm -rf android/app/src/main/kotlin/com/jpvapps/jpv_media_toolkit
# app name shown under the launcher icon
sed -i.bak 's/android:label="jpv_media_toolkit"/android:label="JPV Media Toolkit"/' android/app/src/main/AndroidManifest.xml && rm -f android/app/src/main/AndroidManifest.xml.bak

flutter pub get
if [[ "${SKIP_TESTS:-0}" != "1" ]]; then (cd "$ROOT/packages/media_toolkit" && flutter pub get && flutter test); fi

# Flutter's own retry delay can be too short for Maven rate limiting.
flutter_build_retry() {
  local log status attempt delay
  log="$(mktemp)"
  for attempt in 1 2 3 4; do
    if flutter build "$@" 2>&1 | tee "$log"; then
      rm -f "$log"
      return 0
    else
      status=$?
    fi
    if [[ "$attempt" == 4 ]] || ! grep -Eiq '429|Too Many Requests|Gradle threw an error while downloading artifacts|Connection reset|Read timed out|503 Service Unavailable' "$log"; then
      rm -f "$log"
      return "$status"
    fi
    delay=$((30 * attempt))
    echo "Transient dependency download error; retrying in ${delay}s (attempt $((attempt + 1))/4)."
    sleep "$delay"
  done
}

echo "==> Building APKs and the App Bundle"
flutter_build_retry apk --release --split-per-abi --target-platform android-arm64,android-arm,android-x64
mkdir -p "$ROOT/dist"
out=build/app/outputs/flutter-apk
cp "$out/app-arm64-v8a-release.apk" "$ROOT/dist/JPVMediaToolkit-arm64-v8a.apk"
cp "$out/app-armeabi-v7a-release.apk" "$ROOT/dist/JPVMediaToolkit-armeabi-v7a.apk"
cp "$out/app-x86_64-release.apk" "$ROOT/dist/JPVMediaToolkit-x86_64.apk"
flutter_build_retry apk --release --target-platform android-arm64,android-arm,android-x64
cp "$out/app-release.apk" "$ROOT/dist/JPVMediaToolkit-universal.apk"
flutter_build_retry appbundle --release --target-platform android-arm64,android-arm,android-x64
cp build/app/outputs/bundle/release/app-release.aab "$ROOT/dist/JPVMediaToolkit.aab"

echo "==> Checking native libraries inside the APKs"
check() { # apk abi
  local list; list="$(unzip -l "$1")"
  for lib in libjmt_engine.so libavcodec.so libavformat.so libavfilter.so libavutil.so libswscale.so libswresample.so libopenh264.so; do
    grep -q "lib/$2/$lib" <<<"$list" || { echo "MISSING lib/$2/$lib in $1"; exit 1; }
  done
}
check "$ROOT/dist/JPVMediaToolkit-arm64-v8a.apk" arm64-v8a
check "$ROOT/dist/JPVMediaToolkit-armeabi-v7a.apk" armeabi-v7a
check "$ROOT/dist/JPVMediaToolkit-x86_64.apk" x86_64
for abi in arm64-v8a armeabi-v7a x86_64; do check "$ROOT/dist/JPVMediaToolkit-universal.apk" "$abi"; done

BT="$(ls -d "${ANDROID_HOME:-${ANDROID_SDK_ROOT:-/nonexistent}}"/build-tools/* 2>/dev/null | sort -V | tail -1 || true)"
if [[ -n "$BT" ]]; then
  for a in "$ROOT"/dist/*.apk; do
    echo "== $a"
    # 16 KB page alignment of the native libraries (Android 15+)
    "$BT/zipalign" -c -P 16 -v 4 "$a" | grep -q "Verification succesful\|Verification successful" || { echo "Not 16 KB aligned: $a"; exit 1; }
    # offline by design: the release build must not request network access
    if "$BT/aapt2" dump permissions "$a" | grep -q "android.permission.INTERNET"; then echo "INTERNET permission found in $a"; exit 1; fi
    "$BT/apksigner" verify --print-certs "$a" | head -3
  done
fi
ls -lh "$ROOT/dist"
