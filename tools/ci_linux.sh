#!/bin/bash
# M4-02 Linux CI entry point. One script, called unchanged by the hosted Linux
# runner (.github/workflows/ci.yml) and by the local gate through WSL
# (out/m4-02-linux-arm.sh), so "CI is green" and "the gate ran the same thing"
# mean the same commands.
#
# The contract is the GPU-free half of the project on Linux: configure + build
# both presets with zero warnings, ctest 8/8 in both (M7-00 S2 added mr_capi,
# S4 added the two pack tests),
# the SPIR-V product census
# against the configure-time manifest (82 product variants; Linux has no DXIL and no
# validator, so --no-stamp), the `mr --help` smoke, and one headless render
# through Xvfb on the software Vulkan driver plus a 60-frame hidden run. Pixel
# comparison against a frozen baseline stays on the local gate: a hosted image's
# Mesa/LLVM version drifts, the local baseline is the pixel criterion.
#
# The script never clones or installs anything. The workflow provides vcpkg via
# VCPKG_ROOT at the manifest baseline and the apt packages (build tools, X11/
# Vulkan headers, mesa-vulkan-drivers, xvfb); configuring the presets is what
# runs `vcpkg install` for the manifest.
#
# stdout carries only `ci: key=value` lines plus the final verdict; every step's
# full log goes to --log-dir (default $MR_CI_LOG_DIR, then out/ci-logs).
#
# Environment hooks used by the rootless local arm (unset on CI):
#   MR_CI_BUILD_ROOT   build dirs go there instead of $ROOT/out/build, and the
#                      configure step uses explicit -S/-B instead of --preset
#                      (a preset pins its binaryDir).
#   MR_CI_CMAKE_ARGS   extra -D arguments appended after the preset-shaped
#                      defaults (the arm passes its overlay triplet and the
#                      vcpkg install root on the WSL filesystem).
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd) || exit 1
CONFIG=both
LOG_DIR=${MR_CI_LOG_DIR:-out/ci-logs}
HAS_LOG_DIR=0

usage() {
    cat <<'USAGE'
usage: bash tools/ci_linux.sh [--config release|debug|both] [--log-dir DIR]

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
    Linux*) ;;
    *)
        echo "ci: tools/ci_linux.sh targets Linux (host: $(uname -s)); Windows is M4-05, macOS is M4-03" >&2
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
# Toolchain presence: readable failure instead of a cryptic cmake error.
# ---------------------------------------------------------------------------
for tool in cmake ctest ninja python3 pkg-config xvfb-run; do
    command -v "$tool" >/dev/null 2>&1 || \
        fail "$tool is not on PATH (the workflow installs it with apt; the local arm prepends its sysroot)"
done
[ -n "${VCPKG_ROOT:-}" ] || fail "VCPKG_ROOT is not set (the workflow bootstraps vcpkg and exports it)"
[ -x "$VCPKG_ROOT/vcpkg" ] || fail "vcpkg executable not found under VCPKG_ROOT=$VCPKG_ROOT"

echo "ci: cmake=$(cmake --version | head -1)"
echo "ci: ninja=$(ninja --version | head -1)"
echo "ci: ctest=$(ctest --version | head -1)"
echo "ci: python3=$(python3 --version 2>&1 | head -1)"
echo "ci: pkg-config=$(pkg-config --version 2>&1 | head -1)"
echo "ci: xvfb-run=$(command -v xvfb-run)"
echo "ci: vcpkg=$("$VCPKG_ROOT/vcpkg" version 2>/dev/null | head -1)"

# Generated .glb fixtures are gitignored (.gitignore:365); a fresh checkout
# needs them before ctest's mr_gltf target can pass.
( CI_PYTHON=python3 MR_CI_LOG_DIR="$LOG_DIR" \
    bash "$ROOT/tools/ci_ensure_fixtures.sh" ) > "$LOG_DIR/fixtures-step.log" 2>&1
code=$?
echo "ci: fixtures exit=$code $(tail -1 "$LOG_DIR/fixtures-step.log")"
if [ $code -ne 0 ]; then
    cat "$LOG_DIR/fixtures-step.log" >&2
    fail "test fixture generation failed"
fi

# ---------------------------------------------------------------------------
# Headless presentation: Xvfb plus the software Vulkan driver. The renderer
# only needs an X connection; pixel bytes are compared by the local gate.
# ---------------------------------------------------------------------------
export SDL_VIDEODRIVER=x11
# Mesa renamed the lavapipe manifest: Ubuntu 22.04 shipped lvp_icd.x86_64.json,
# Ubuntu 24.04 (mesa 25.x) ships lvp_icd.json. Pick whichever exists and never
# leave VK_ICD_FILENAMES pointing at a missing file (the loader would find no
# ICD at all and SDL's Vulkan PrepareDriver would report "driver unsupported").
LV_ICD=
for _cand in /usr/share/vulkan/icd.d/lvp_icd.json /usr/share/vulkan/icd.d/lvp_icd.x86_64.json; do
    if [ -f "$_cand" ]; then
        LV_ICD=$_cand
        break
    fi
done
if [ -n "${VK_ICD_FILENAMES:-}" ] && [ ! -f "$VK_ICD_FILENAMES" ]; then
    fail "VK_ICD_FILENAMES points at a missing file: $VK_ICD_FILENAMES"
fi
if [ -z "${VK_ICD_FILENAMES:-}" ] && [ -n "$LV_ICD" ]; then
    export VK_ICD_FILENAMES=$LV_ICD
fi
echo "ci: vulkan icd=${VK_ICD_FILENAMES:-driver default}"

# ---------------------------------------------------------------------------
# One configuration: configure, build (0 warnings), ctest, census, help smoke.
# ---------------------------------------------------------------------------
run_config() {
    local cfg=$1
    local preset="x64-linux-$cfg"
    local build_type=Debug
    [ "$cfg" = "release" ] && build_type=Release
    local build
    if [ -n "${MR_CI_BUILD_ROOT:-}" ]; then
        build="$MR_CI_BUILD_ROOT/$preset"
    else
        build="$ROOT/out/build/$preset"
    fi
    local base="$LOG_DIR/$preset"
    local status=0
    local code

    if [ -n "${MR_CI_BUILD_ROOT:-}" ]; then
        local -a extra=()
        if [ -n "${MR_CI_CMAKE_ARGS:-}" ]; then
            read -r -a extra <<< "$MR_CI_CMAKE_ARGS"
        fi
        ( cmake -S "$ROOT" -B "$build" -G Ninja \
            -DCMAKE_BUILD_TYPE="$build_type" \
            -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
            -DVCPKG_TARGET_TRIPLET="${MR_CI_TRIPLET:-x64-linux}" \
            -DVCPKG_INSTALLED_DIR="${MR_CI_INSTALLED_DIR:-$ROOT/out/vcpkg_installed}" \
            "${extra[@]}" ) > "$base-configure.log" 2>&1
    else
        ( cmake --preset "$preset" ) > "$base-configure.log" 2>&1
    fi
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
        --expect-products 82 --expect-dxil 0 --expect-spv 82 --no-stamp \
        > "$base-census.log" 2>&1
    code=$?
    echo "ci: shader census $cfg exit=$code $(grep -a '^shader census: manifest=' "$base-census.log" | tail -1)"
    if [ $code -ne 0 ]; then
        cat "$base-census.log" >&2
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

# ---------------------------------------------------------------------------
# Headless render: one screenshot with the validation layer, then 60 hidden
# frames. --screenshot exits 0 even when the model fails to load, so the log
# text is the contract: a Vulkan device and no validation errors.
# ---------------------------------------------------------------------------
run_render() {
    local cfg=$1
    local preset="x64-linux-$cfg"
    local build
    if [ -n "${MR_CI_BUILD_ROOT:-}" ]; then
        build="$MR_CI_BUILD_ROOT/$preset"
    else
        build="$ROOT/out/build/$preset"
    fi
    local base="$LOG_DIR/$preset"
    local status=0
    local code

    rm -f "$base-render.bmp"
    xvfb-run -a -s "-screen 0 1280x720x24" \
        "$build/bin/mr" --driver vulkan --gpu-debug \
        --screenshot "$base-render.bmp" --log-file "$base-render.log" \
        > "$base-render.stdout" 2>&1
    code=$?
    local driver=no
    local errors=install-unknown
    local bytes=0
    if [ -f "$base-render.log" ]; then
        grep -aq 'GPU driver: vulkan' "$base-render.log" && driver=yes
        errors=$(grep -a -c 'Validation Error' "$base-render.log")
    fi
    if [ -f "$base-render.bmp" ]; then
        bytes=$(wc -c < "$base-render.bmp" | tr -d ' ')
    fi
    echo "ci: render $cfg exit=$code driver=$driver validation_errors=$errors bmp_bytes=$bytes"
    if [ $code -ne 0 ] || [ "$driver" != "yes" ] || [ "$errors" != "0" ] || [ "$bytes" = "0" ]; then
        show_tail "$base-render.stdout"
        show_tail "$base-render.log"
        status=1
    fi

    xvfb-run -a -s "-screen 0 1280x720x24" \
        "$build/bin/mr" --driver vulkan --gpu-debug --hidden --frames 60 \
        --log-file "$base-frames.log" > "$base-frames.stdout" 2>&1
    code=$?
    errors=$(grep -a -c 'Validation Error' "$base-frames.log" 2>/dev/null)
    echo "ci: frames $cfg exit=$code validation_errors=$errors"
    if [ $code -ne 0 ] || [ "$errors" != "0" ]; then
        show_tail "$base-frames.stdout"
        status=1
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
    run_render "$cfg" || status=1
done

echo "ci: configs=$(IFS=,; echo "${configs[*]}")"
echo "ci: log dir=$LOG_DIR"
if [ $status -eq 0 ]; then
    echo "ci: M4-02 Linux CI: PASS"
else
    echo "ci: M4-02 Linux CI: FAIL" >&2
fi
exit $status
