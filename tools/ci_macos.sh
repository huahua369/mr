#!/bin/bash
# M4-03 macOS CI entry point. One script, called unchanged by the hosted macOS
# runner (.github/workflows/ci.yml) and by the real-Mac arm
# (tools/m4-03-macos-arm.sh), so "CI is green" and "the gate ran the same thing"
# mean the same commands.
#
# The contract is the GPU-free half of the project on Apple Silicon: configure +
# build both presets with zero warnings, ctest 8/8 in both (M7-00 S2 added
# mr_capi, M7-00 S4 added the two pack tests), the metallib product
# census against the configure-time manifest (82 product variants, no DXIL and no
# validator stamp, so --no-stamp), and the `mr --help` smoke. No render smoke:
# a hosted runner does not guarantee a WindowServer session, and the pixel
# baseline is the local Mac gate's job (docs/implementation-checklist.md, M4-03
# table 3).
#
# The script never clones or installs anything. The workflow provides vcpkg via
# VCPKG_ROOT at the manifest baseline and the Xcode command line tools;
# configuring the presets is what runs `vcpkg install` for the manifest.
#
# stdout carries only `ci: key=value` lines plus the final verdict; every step's
# full log goes to --log-dir (default $MR_CI_LOG_DIR, then out/ci-logs).
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd) || exit 1
CONFIG=both
LOG_DIR=${MR_CI_LOG_DIR:-out/ci-logs}
HAS_LOG_DIR=0

usage() {
    cat <<'USAGE'
usage: bash tools/ci_macos.sh [--config release|debug|both] [--log-dir DIR]

  --config   which presets to run (default: both)
  --log-dir  where step logs go (default: $MR_CI_LOG_DIR, then out/ci-logs)

Exit codes: 0 all checks passed, 1 a check failed, 2 bad usage.
USAGE
}

fail() {
    echo "ci: FAIL $*" >&2
    exit 1
}

show_tail() {
    [ -f "$1" ] && tail -n 20 "$1" >&2
}

while [ $# -gt 0 ]; do
    case "$1" in
        --config)
            [ $# -ge 2 ] || { usage >&2; exit 2; }
            CONFIG=$2
            shift 2
            ;;
        --log-dir)
            [ $# -ge 2 ] || { usage >&2; exit 2; }
            LOG_DIR=$2
            HAS_LOG_DIR=1
            shift 2
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "ci: unknown argument: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

case "$CONFIG" in
    release|debug|both) ;;
    *)
        echo "ci: invalid --config '$CONFIG' (expected release, debug or both)" >&2
        exit 2
        ;;
esac
if [ "$HAS_LOG_DIR" = "1" ] && [ -z "$LOG_DIR" ]; then
    echo "ci: --log-dir must not be empty" >&2
    exit 2
fi

case "$(uname -s)" in
    Darwin*) ;;
    *)
        echo "ci: tools/ci_macos.sh targets macOS (host: $(uname -s)); Windows is M4-05, Linux is M4-02" >&2
        exit 1
        ;;
esac

case "$LOG_DIR" in
    /*) ;;
    *) LOG_DIR="$ROOT/$LOG_DIR" ;;
esac
mkdir -p "$LOG_DIR" || exit 1
cd "$ROOT" || exit 1

# ---------------------------------------------------------------------------
# Toolchain presence: readable failure instead of a cryptic cmake error. slangc
# is a vcpkg host tool that only exists after the manifest install, so it is
# reported from the release configure step below (same as ci_linux.sh).
# ---------------------------------------------------------------------------
for tool in cmake ctest ninja python3 xcrun; do
    command -v "$tool" >/dev/null 2>&1 || \
        fail "$tool is not on PATH (the macOS image ships it with the Xcode command line tools)"
done
[ -n "${VCPKG_ROOT:-}" ] || fail "VCPKG_ROOT is not set (the workflow bootstraps vcpkg and exports it)"
[ -x "$VCPKG_ROOT/vcpkg" ] || fail "vcpkg executable not found under VCPKG_ROOT=$VCPKG_ROOT"

METAL=$(xcrun --find metal 2>/dev/null) || \
    fail "xcrun cannot find the Metal compiler (install Xcode or the Command Line Tools)"

echo "ci: cmake=$(cmake --version | head -1)"
echo "ci: ninja=$(ninja --version | head -1)"
echo "ci: ctest=$(ctest --version | head -1)"
echo "ci: python3=$(python3 --version 2>&1 | head -1)"
echo "ci: metal=$METAL"
echo "ci: metal version=$("$METAL" --version 2>&1 | head -1 | tr -d '\r')"
echo "ci: vcpkg=$("$VCPKG_ROOT/vcpkg" version 2>/dev/null | head -1)"

# Generated .glb fixtures are gitignored (.gitignore:365); a fresh checkout
# needs them before ctest's mr_gltf target can pass. Output stays in --log-dir
# so stdout keeps the ci: key=value contract.
( CI_PYTHON=python3 MR_CI_LOG_DIR="$LOG_DIR" \
    bash "$ROOT/tools/ci_ensure_fixtures.sh" ) > "$LOG_DIR/fixtures-step.log" 2>&1
code=$?
echo "ci: fixtures exit=$code $(tail -1 "$LOG_DIR/fixtures-step.log")"
if [ $code -ne 0 ]; then
    cat "$LOG_DIR/fixtures-step.log" >&2
    fail "test fixture generation failed"
fi

# ---------------------------------------------------------------------------
# One configuration: configure, build (0 warnings), ctest, census, help smoke.
# ---------------------------------------------------------------------------
run_config() {
    local cfg=$1
    local preset="arm64-macos-$cfg"
    local build_type=Debug
    [ "$cfg" = "release" ] && build_type=Release
    local build="$ROOT/out/build/$preset"
    local base="$LOG_DIR/$preset"
    local status=0
    local code

    ( cmake --preset "$preset" ) > "$base-configure.log" 2>&1
    code=$?
    echo "ci: configure $cfg exit=$code"
    if [ $code -ne 0 ]; then
        show_tail "$base-configure.log"
        return 1
    fi

    ( cmake --build "$build" ) > "$base-build.log" 2>&1
    code=$?
    local warnings
    warnings=$(grep -a -c -E "warning:" "$base-build.log")
    echo "ci: build $cfg exit=$code warning lines=$warnings"
    if [ $code -ne 0 ] || [ "$warnings" != "0" ]; then
        show_tail "$base-build.log"
        return 1
    fi

    ( ctest --test-dir "$build" --output-on-failure ) > "$base-ctest.log" 2>&1
    code=$?
    echo "ci: ctest $cfg exit=$code $(grep -a 'tests passed' "$base-ctest.log" | tail -1)"
    if [ $code -ne 0 ]; then
        show_tail "$base-ctest.log"
        status=1
    fi

    python3 "$ROOT/tools/ci_shader_census.py" \
        --manifest "$build/shader-manifest.txt" --shaders "$build/shaders" \
        --expect-products 82 --expect-dxil 0 --expect-spv 0 --expect-metallib 82 --no-stamp \
        > "$base-census.log" 2>&1
    code=$?
    echo "ci: shader census $cfg exit=$code $(grep -a '^shader census: manifest=' "$base-census.log" | tail -1)"
    if [ $code -ne 0 ]; then
        cat "$base-census.log" >&2
        status=1
    fi

    python3 "$ROOT/tools/verify_metal_bindings.py" > "$base-bindings.log" 2>&1
    code=$?
    echo "ci: metal bindings $cfg exit=$code $(tail -1 "$base-bindings.log")"
    if [ $code -ne 0 ]; then
        cat "$base-bindings.log" >&2
        status=1
    fi

    "$build/bin/mr" --help > "$base-help.log" 2>&1
    code=$?
    local usage=no
    grep -aq 'Usage: mr \[options\]' "$base-help.log" && usage=yes
    echo "ci: smoke $cfg exit=$code usage=$usage"
    if [ $code -ne 0 ] || [ "$usage" != "yes" ]; then
        show_tail "$base-help.log"
        status=1
    fi

    # The configure output names the slangc the build will actually use; the
    # host tool only exists after the manifest install, so it cannot be probed
    # up front like cmake/ninja.
    if [ "$cfg" = "release" ]; then
        local slangc
        slangc=$(sed -n 's/^-- mr: slangc = //p' "$base-configure.log" | head -1 | tr -d '\r')
        if [ -z "$slangc" ] || [ ! -x "$slangc" ]; then
            echo "ci: slangc exit=1 path='$slangc'"
            status=1
        else
            echo "ci: slangc path=$slangc version=$("$slangc" -version 2>&1 | head -1 | tr -d '\r')"
        fi
    fi

    return $status
}

configs=()
case "$CONFIG" in
    release) configs=(release) ;;
    debug) configs=(debug) ;;
    both) configs=(release debug) ;;
esac

status=0
for cfg in "${configs[@]}"; do
    run_config "$cfg" || status=1
done

echo "ci: configs=$(IFS=,; echo "${configs[*]}")"
echo "ci: log dir=$LOG_DIR"
if [ $status -eq 0 ]; then
    echo "ci: M4-03 macOS CI: PASS"
else
    echo "ci: M4-03 macOS CI: FAIL" >&2
fi
exit $status
