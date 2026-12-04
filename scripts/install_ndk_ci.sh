#!/usr/bin/env bash
# CI-only NDK installation. Reuse a verified installation; retry a failed download.
set -euo pipefail
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
version="${NDK_VERSION:?NDK_VERSION is required}"
[[ -n "$sdk" && "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Invalid SDK path or NDK version'; exit 1; }
ndk="$sdk/ndk/$version"
manager="$sdk/cmdline-tools/latest/bin/sdkmanager"
valid_ndk() {
  [[ -f "$ndk/source.properties" && -x "$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" && -d "$ndk/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include" ]] &&
    grep -Eq "^Pkg\.Revision[[:space:]]*=[[:space:]]*${version//./\\.}[[:space:]]*$" "$ndk/source.properties" &&
    "$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" --version >/dev/null 2>&1
}
if valid_ndk; then echo "Using existing verified NDK $version"; exit 0; fi
[[ -x "$manager" ]] || { echo "SDK manager missing: $manager"; exit 1; }
for attempt in 1 2 3 4; do
  # Quarantine only the invalid version directory; do not touch other SDKs.
  if [[ -e "$ndk" || -L "$ndk" ]]; then
    quarantine="$(mktemp -d "${RUNNER_TEMP:-/tmp}/jpv-ndk-invalid.XXXXXX")"
    mv -- "$ndk" "$quarantine/ndk"
  fi
  # A finite response stream avoids a failing yes process on successful exit.
  echo "Installing NDK $version (attempt $attempt/4)"
  if "$manager" --sdk_root="$sdk" "ndk;$version" < <(for ((i=0;i<100;i++)); do printf 'y\n'; done); then
    if valid_ndk; then echo "Verified NDK $version"; exit 0; fi
  fi
  if [[ "$attempt" != 4 ]]; then sleep "$((attempt * 30))"; fi
done
echo "NDK $version installation could not be verified after four attempts" >&2
exit 1
