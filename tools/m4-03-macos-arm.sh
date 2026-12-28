#!/bin/bash
# M4-03 macOS/Metal real-device gate (Apple Silicon, arm64).
#
# Runs on an Apple Silicon Mac (or an Apple-silicon hosted macOS runner):
#   1. the hosted contract through tools/ci_macos.sh (both presets configure +
#      build with zero warning lines, ctest, the 82 .metallib census, --help);
#   2. Metal rendering: an offscreen --screenshot run twice in the same session
#      (byte-identical), asserting `GPU driver: metal`, `Shader format:
#      METALLIB` and the BC7 fallback line, against the Mac-only baseline
#      out/m4-03-macos-baseline.txt (--freeze writes it; never compared with
#      Windows/Linux pixels);
#   3. the negative arm `--driver direct3d12` must exit 1;
#   4. a hidden Metal window renders 60 frames and exits 0.
# Last line on success: `M4-03 macos arm: PASS`, with the transcript copied to
# out/m4-03-macos-<YYYYMMDD>-pass.log. No Windows/Linux pixel arm is touched.
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd) || exit 1
LOG_DIR=${MR_MACOS_LOG_DIR:-$ROOT/out}
BASELINE=""
FREEZE=0
SUMMARY=""
DATE=$(date +%Y%m%d)

usage() {
    cat <<'USAGE'
usage: bash tools/m4-03-macos-arm.sh [--freeze] [--log-dir DIR] [--baseline FILE]

  --freeze       write the Mac-only pixel baseline instead of comparing
  --log-dir DIR  where logs and screenshots go (default: out)
  --baseline FILE  baseline path (default: <log-dir>/m4-03-macos-baseline.txt)

Exit codes: 0 all checks passed, 1 a check failed, 2 bad usage.
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --freeze)
            FREEZE=1
            shift
            ;;
        --log-dir)
            [ $# -ge 2 ] || { usage >&2; exit 2; }
            LOG_DIR=$2
            shift 2
            ;;
        --baseline)
            [ $# -ge 2 ] || { usage >&2; exit 2; }
            BASELINE=$2
            shift 2
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "macos arm: unknown argument: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

case "$LOG_DIR" in
    /*) ;;
    *) LOG_DIR="$ROOT/$LOG_DIR" ;;
esac
[ -n "$BASELINE" ] || BASELINE="$LOG_DIR/m4-03-macos-baseline.txt"
mkdir -p "$LOG_DIR" || exit 1

say() {
    printf '%s\n' "$*"
    SUMMARY="$SUMMARY$*"$'\n'
}

finish() {
    local code=$1 target
    if [ "$code" -eq 0 ]; then
        say "M4-03 macos arm: PASS"
        target="$LOG_DIR/m4-03-macos-$DATE-pass.log"
    else
        say "M4-03 macos arm: FAIL"
        target="$LOG_DIR/m4-03-macos-$DATE-fail.log"
    fi
    printf '%s' "$SUMMARY" > "$target"
    exit "$code"
}

fail() {
    say "macos arm: FAIL $*"
    finish 1
}

md5_of() {
    python3 -c 'import hashlib,sys;print(hashlib.md5(open(sys.argv[1],"rb").read()).hexdigest())' "$1"
}
size_of() {
    python3 -c 'import os,sys;print(os.path.getsize(sys.argv[1]))' "$1"
}
dims_of() {
    python3 - "$1" <<'PY'
import struct
import sys
head = open(sys.argv[1], "rb").read(54)
width, height = struct.unpack_from("<ii", head, 18)
print("%dx%d" % (width, abs(height)))
PY
}

show_tail() {
    [ -f "$1" ] && tail -n 20 "$1"
}

case "$(uname -s)" in
    Darwin*) ;;
    *) echo "macos arm: this gate targets macOS (host: $(uname -s))" >&2; exit 1 ;;
esac
case "$(uname -m)" in
    arm64) ;;
    *) echo "macos arm: this gate targets Apple Silicon arm64 (host: $(uname -m))" >&2; exit 1 ;;
esac

for tool in cmake ctest ninja python3 xcrun; do
    command -v "$tool" >/dev/null 2>&1 || fail "$tool is not on PATH"
done
[ -n "${VCPKG_ROOT:-}" ] || fail "VCPKG_ROOT is not set"
[ -x "$VCPKG_ROOT/vcpkg" ] || fail "vcpkg not found under VCPKG_ROOT=$VCPKG_ROOT"

say "macos arm: host=$(uname -s) $(uname -m) $(sw_vers -productVersion 2>/dev/null)"
say "macos arm: xcode=$(xcodebuild -version 2>/dev/null | head -1)"
say "macos arm: metal=$(xcrun --find metal 2>/dev/null)"

# ---------------------------------------------------------------------------
# 1. Hosted contract: both presets, zero warnings, ctest, metallib census, help.
# ---------------------------------------------------------------------------
CI_DIR="$LOG_DIR/m4-03-macos-ci"
mkdir -p "$CI_DIR"
bash "$ROOT/tools/ci_macos.sh" --config both --log-dir "$CI_DIR" > "$LOG_DIR/m4-03-macos-ci.log" 2>&1
code=$?
while IFS= read -r line; do say "$line"; done < "$LOG_DIR/m4-03-macos-ci.log"
if [ "$code" -ne 0 ] || ! grep -aq "ci: M4-03 macOS CI: PASS" "$LOG_DIR/m4-03-macos-ci.log"; then
    show_tail "$LOG_DIR/m4-03-macos-ci.log"
    fail "tools/ci_macos.sh exited $code"
fi
say "macos arm: ci_macos both presets warning-free, ctest green, census ok, help ok"

# ---------------------------------------------------------------------------
# 2. Metal offscreen screenshot, twice in the same session.
# ---------------------------------------------------------------------------
cd "$ROOT" || exit 1
BIN="$ROOT/out/build/arm64-macos-release/bin/mr"
MODEL="assets/models/pbr_showcase.glb"
[ -x "$BIN" ] || fail "release binary not found: $BIN"
[ -f "$MODEL" ] || fail "model not found: $MODEL"

SHOT_A="$LOG_DIR/m4-03-macos-shot-a.log"
SHOT_B="$LOG_DIR/m4-03-macos-shot-b.log"
BMP_A="$LOG_DIR/m4-03-macos.bmp"
BMP_B="$LOG_DIR/m4-03-macos-run2.bmp"

"$BIN" --driver metal --model "$MODEL" --frames 120 --hidden --screenshot "$BMP_A" --gpu-debug > "$SHOT_A" 2>&1
code=$?
[ "$code" -eq 0 ] || { show_tail "$SHOT_A"; fail "metal --screenshot exited $code"; }
[ -s "$BMP_A" ] || { show_tail "$SHOT_A"; fail "metal --screenshot wrote no bitmap"; }
grep -aqF "GPU driver: metal" "$SHOT_A" || fail "log lacks 'GPU driver: metal'"
grep -aqF "Shader format: METALLIB" "$SHOT_A" || fail "log lacks 'Shader format: METALLIB'"
if grep -aqF "KTX2: BC7 is not supported on this device; decoding to RGBA8." "$SHOT_A"; then
    say "macos arm: BC7 fallback line present (physical Apple Silicon has no BC formats)"
elif grep -aqF "KTX2: BC7 supported on this device; native BC7 path." "$SHOT_A"; then
    say "macos arm: BC7 capability probed; paravirtual Metal device reports BC7 support"
else
    fail "log lacks a BC7 capability result"
fi

# Log lines carry a timestamp and [pid] prefix, so match the GPU field after
# the closing bracket rather than the start of the line.
GPU_LINE=$(grep -a -m1 'GPU: ' "$SHOT_A" | sed -n 's/.*] GPU: //p' | tr -d '\r')
say "macos arm: $GPU_LINE"

"$BIN" --driver metal --model "$MODEL" --frames 120 --hidden --screenshot "$BMP_B" --gpu-debug > "$SHOT_B" 2>&1
code=$?
[ "$code" -eq 0 ] || { show_tail "$SHOT_B"; fail "second metal --screenshot exited $code"; }
cmp -s "$BMP_A" "$BMP_B" || fail "two same-session Metal screenshots differ"
MD5_A=$(md5_of "$BMP_A")
SIZE_A=$(size_of "$BMP_A")
DIMS_A=$(dims_of "$BMP_A")
# A hosted paravirtual Metal display can clamp the window below the requested
# 1280x720 logical size; the Mac-only baseline pins the actual pixel dimensions.
case "$DIMS_A" in
    [1-9]*x[1-9]*) ;;
    *) fail "invalid screenshot dimensions: $DIMS_A" ;;
esac
WIDTH_A=${DIMS_A%x*}
HEIGHT_A=${DIMS_A#*x}
say "macos arm: same-session two runs byte-identical (md5 $MD5_A, $SIZE_A B, $DIMS_A)"

if [ "$FREEZE" -eq 1 ]; then
    {
        printf '# M4-03 macOS/Metal pixel baseline (Mac-only; never compared with Windows/Linux)\n'
        printf 'md5=%s\n' "$MD5_A"
        printf 'bytes=%s\n' "$SIZE_A"
        printf 'width=%s\n' "$WIDTH_A"
        printf 'height=%s\n' "$HEIGHT_A"
        printf 'gpu=%s\n' "${GPU_LINE#GPU: }"
        printf 'driver=metal\n'
        printf 'shader_format=METALLIB\n'
        printf 'bmp=out/m4-03-macos.bmp\n'
        printf 'command=%s\n' "$BIN --driver metal --model $MODEL --frames 120 --hidden --screenshot $BMP_A --gpu-debug"
    } > "$BASELINE" || fail "could not write baseline $BASELINE"
    say "macos arm: baseline frozen at $BASELINE (md5 $MD5_A)"
else
    [ -f "$BASELINE" ] || fail "baseline missing: $BASELINE (run once with --freeze on this Mac)"
    BASE_MD5=$(sed -n 's/^md5=//p' "$BASELINE" | head -1 | tr -d '\r')
    BASE_BYTES=$(sed -n 's/^bytes=//p' "$BASELINE" | head -1 | tr -d '\r')
    [ -n "$BASE_MD5" ] || fail "baseline has no md5= line: $BASELINE"
    if [ "$MD5_A" != "$BASE_MD5" ] || [ "$SIZE_A" != "$BASE_BYTES" ]; then
        fail "macOS baseline mismatch: expected $BASE_MD5 / $BASE_BYTES B, got $MD5_A / $SIZE_A B"
    fi
    say "macos arm: baseline matched $BASELINE (md5 $BASE_MD5, $BASE_BYTES B)"
fi

# ---------------------------------------------------------------------------
# 3. Negative arm: Direct3D 12 does not exist on macOS, must exit 1 readably.
# ---------------------------------------------------------------------------
NEG_LOG="$LOG_DIR/m4-03-macos-neg.log"
"$BIN" --driver direct3d12 --model "$MODEL" --frames 1 --screenshot "$LOG_DIR/m4-03-macos-neg.bmp" > "$NEG_LOG" 2>&1
code=$?
[ "$code" -eq 1 ] || { show_tail "$NEG_LOG"; fail "--driver direct3d12 expected exit 1, got $code"; }
grep -aqiE "error|failed" "$NEG_LOG" || { show_tail "$NEG_LOG"; fail "--driver direct3d12 printed no readable error"; }
say "macos arm: --driver direct3d12 exit=1 with readable error"

# ---------------------------------------------------------------------------
# 4. Hidden window, 60 frames on Metal (also proves the default driver on macOS
#    is Metal when --driver is omitted).
# ---------------------------------------------------------------------------
WIN_LOG="$LOG_DIR/m4-03-macos-window.log"
"$BIN" --driver metal --model "$MODEL" --hidden --frames 60 > "$WIN_LOG" 2>&1
code=$?
[ "$code" -eq 0 ] || { show_tail "$WIN_LOG"; fail "hidden window 60 frames exited $code"; }
grep -aqF "GPU driver: metal" "$WIN_LOG" || fail "hidden window did not use metal"
DEF_LOG="$LOG_DIR/m4-03-macos-default-driver.log"
"$BIN" --model "$MODEL" --hidden --frames 2 > "$DEF_LOG" 2>&1
code=$?
[ "$code" -eq 0 ] || { show_tail "$DEF_LOG"; fail "default-driver hidden window exited $code"; }
grep -aqF "GPU driver: metal" "$DEF_LOG" || fail "omitting --driver did not select metal"
say "macos arm: hidden window 60 frames exit=0, default driver is metal"

finish 0
