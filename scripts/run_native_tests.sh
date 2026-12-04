#!/usr/bin/env bash
# Builds and runs the native engine tests with real decoding / encoding on
# synthetic fixtures (scripts/make_fixtures.sh; the system ffmpeg CLI is used
# ONLY to generate fixtures, never by the engine).
#   scripts/run_native_tests.sh             standard suite
#   scripts/run_native_tests.sh --long      + 30-minute high-motion compression test (about an hour)
#   scripts/run_native_tests.sh --asan      AddressSanitizer + UBSan build: robustness fuzz + safety tests
# JMT_TEST_GROUPS="inspect identify" limits the standard suite to some groups
# (capabilities inspect identify convert compress repair encrypted safety).
# Environment: JMT_FFMPEG_PREFIX=<prefix of the LGPL build from build_ffmpeg_host_lgpl.sh>
# Logs: build/native*/test.log, report.json (and fuzz.log for --asan).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/packages/jmt_engine/src"
MODE="${1:-}"
FFP="${JMT_FFMPEG_PREFIX:?set JMT_FFMPEG_PREFIX to the LGPL FFmpeg build (scripts/build_ffmpeg_host_lgpl.sh)}"
B="$ROOT/build/native${MODE:+-${MODE#--}}"
FIX="$ROOT/build/fixtures"
TMPD="$(mktemp -d)"
# Preserve test evidence even when an assertion or sanitizer run fails.
collect_diagnostics() {
  local status=$?
  trap - EXIT
  mkdir -p "$B/diagnostics"
  if [[ -f "$TMPD/report.json" ]]; then
    cp "$TMPD/report.json" "$B/report.json" || true
  fi
  find "$TMPD" -maxdepth 1 -type f -name 'case_*' -exec cp {} "$B/diagnostics/" \; || true
  if [[ -f "$B/test.log" ]]; then
    grep -F '[FAIL]' "$B/test.log" > "$B/diagnostics/failed-assertions.txt" || true
  fi
  if [[ "$status" != 0 && -f "$B/diagnostics/failed-assertions.txt" ]] && grep -q 'h264-bframes' "$B/diagnostics/failed-assertions.txt"; then
    mkdir -p "$B/diagnostics/h264-reproduction"
    for f in "$FIX/phone_a.mp4" "$FIX/phone_ref.mp4" "$TMPD/interrupted_h264-bframes.mp4" "$TMPD/interrupted_h264-bframes_repaired.mp4"; do
      [[ ! -f "$f" ]] || cp "$f" "$B/diagnostics/h264-reproduction/" || true
    done
    ffmpeg -version > "$B/diagnostics/h264-reproduction/fixture-ffmpeg-version.txt" || true
  fi
  if [[ -f "$B/fuzz.log" ]]; then
    grep -E 'HANG|CRASH / SANITIZER|ENGINE LEAK|UPSTREAM LEAK|robustness:' "$B/fuzz.log" > "$B/diagnostics/fuzz-summary.txt" || true
  fi
  exit "$status"
}
trap collect_diagnostics EXIT
export PKG_CONFIG_PATH="$FFP/lib/pkgconfig" LD_LIBRARY_PATH="$FFP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
FLAGS=(-DCMAKE_BUILD_TYPE=Release)
if [[ "$MODE" == "--asan" ]]; then
  FLAGS=(-DCMAKE_BUILD_TYPE=RelWithDebInfo "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer"
         "-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer" "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined")
  export ASAN_OPTIONS="detect_leaks=1:fast_unwind_on_malloc=0" UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"
  [[ -f "$SRC/tests/lsan.supp" ]] && export LSAN_OPTIONS="suppressions=$SRC/tests/lsan.supp"
fi
cmake -S "$SRC" -B "$B" -G Ninja -DJMT_BUILD_TESTS=ON "${FLAGS[@]}"
cmake --build "$B"
mkdir -p "$FIX"
FIX_ARGS=()
[[ "$MODE" == "--long" ]] && FIX_ARGS+=(--long)
bash "$ROOT/scripts/make_fixtures.sh" "$FIX" "${FIX_ARGS[@]}"
cp "$SRC/tests/fixtures/regression_case_180_click.mp4" "$FIX/regression_case_180_click.mp4"
cp "$SRC/tests/fixtures/h264_overlapping_idr.bin" "$FIX/h264_overlapping_idr.bin"
case "$MODE" in
  --asan)
    fuzz_status=0
    "$B/jmt_fuzz" --fixtures "$FIX" --tmp "$TMPD" --iterations "${JMT_FUZZ_ITERATIONS:-300}" --seed "${JMT_FUZZ_SEED:-20261203}" 2>&1 | tee "$B/fuzz.log" || fuzz_status=$?
    "$B/jmt_tests" --fixtures "$FIX" --tmp "$TMPD" --group safety 2>&1 | tee "$B/test.log"
    if [[ "$fuzz_status" != 0 ]]; then exit "$fuzz_status"; fi
    ;;
  --long)
    "$B/jmt_tests" --fixtures "$FIX" --tmp "$TMPD" --group compress-long --long 2>&1 | tee "$B/test.log"
    ;;
  *)
    G=()
    for g in ${JMT_TEST_GROUPS:-}; do G+=(--group "$g"); done
    "$B/jmt_tests" --fixtures "$FIX" --tmp "$TMPD" "${G[@]}" 2>&1 | tee "$B/test.log"
    ;;
esac
cp "$TMPD/report.json" "$B/report.json" 2>/dev/null || true
echo "Logs: $B"
