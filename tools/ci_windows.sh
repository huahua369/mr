#!/bin/bash
# M4-05 CI entry point. One script, called unchanged by the hosted Windows
# runner (.github/workflows/ci.yml) and by the local gate (out/m4-05-verify.sh),
# so "CI is green" and "the gate ran the same thing" mean the same commands.
#
# The contract here is the GPU-free half of the project: configure + build both
# presets with zero warnings, ctest 8/8 in both (M7-00 S2 added mr_capi, the C
# half of the ABI, and S4 added the two pack tests), the shader product census
# against the configure-time manifest (164 = 82 .dxil + 82 .spv, stamp fresh),
# a fresh dxil.dll validation of all 82 containers, and the `mr.exe --help`
# smoke (returns before SDL_Init,
# so no device is needed). Pixel, performance,
# soak and packaging arms stay on the local gates: hosted runners have no GPU.
#
# The script never clones or installs anything. The workflow provides vcpkg via
# VCPKG_ROOT at the manifest baseline; VsDevCmd is discovered here (MR_VSDEVCMD,
# vswhere, then Program Files) and re-entered through a throwaway .bat, because
# cmd is the only reliable way to inherit its environment (names such as
# ProgramFiles(x86) are not valid bash identifiers).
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
usage: bash tools/ci_windows.sh [--config release|debug|both] [--log-dir DIR]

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
    MINGW*|MSYS*|CYGWIN*) ;;
    *)
        echo "ci: tools/ci_windows.sh targets Windows (host: $(uname -s)); Linux/macOS are M4-02/M4-03" >&2
        exit 1
        ;;
esac

case "$LOG_DIR" in
    /*|[A-Za-z]:[\\/]*) ;;
    *) LOG_DIR="$ROOT/$LOG_DIR" ;;
esac
mkdir -p "$LOG_DIR" || exit 1
cd "$ROOT" || exit 1

# ---------------------------------------------------------------------------
# Visual Studio environment: re-enter through cmd, never copy variables back.
# ---------------------------------------------------------------------------
if [ "${MR_VSDEV_READY:-0}" != "1" ]; then
    VSDEVCMD=${MR_VSDEVCMD:-}
    if [ -z "$VSDEVCMD" ]; then
        VSWHERE="/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe"
        if [ -x "$VSWHERE" ]; then
            installation=$("$VSWHERE" -latest -products '*' \
                -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 \
                -property installationPath 2>/dev/null | tr -d '\r' | head -1)
            if [ -n "$installation" ]; then
                VSDEVCMD="$(cygpath -u "$installation")/Common7/Tools/VsDevCmd.bat"
            fi
        fi
    fi
    if [ -z "$VSDEVCMD" ] || [ ! -f "$VSDEVCMD" ]; then
        VSDEVCMD=
        for candidate in /c/Program\ Files*/Microsoft\ Visual\ Studio/*/*/Common7/Tools/VsDevCmd.bat; do
            [ -f "$candidate" ] && VSDEVCMD=$candidate
        done
    fi
    if [ -z "$VSDEVCMD" ] || [ ! -f "$VSDEVCMD" ]; then
        fail "VsDevCmd.bat not found (set MR_VSDEVCMD to its path)"
    fi

    BASH_EXE=$(cygpath -w "$(command -v bash)")
    VS_SCRIPT=$(cygpath -w "$ROOT/tools/ci_windows.sh")
    VS_LOG=$(cygpath -w "$LOG_DIR")
    BAT=$LOG_DIR/vsdevcmd.bat
    {
        echo '@echo off'
        # VsDevCmd.bat points VCPKG_ROOT at the Visual Studio-bundled vcpkg on
        # runners that ship that workload. Keep the workflow's clone (the one at
        # vcpkg.json's builtin-baseline, with the binary cache and the dynamic
        # SDL3 triplet next to it) as VCPKG_ROOT for every configuration step.
        echo 'if defined VCPKG_ROOT set "MR_WORKFLOW_VCPKG_ROOT=%VCPKG_ROOT%"'
        echo "call \"$(cygpath -w "$VSDEVCMD")\" -arch=x64 -host_arch=x64 >nul"
        echo 'if errorlevel 1 exit /b 1'
        echo 'if defined MR_WORKFLOW_VCPKG_ROOT set "VCPKG_ROOT=%MR_WORKFLOW_VCPKG_ROOT%"'
        echo 'set MR_VSDEV_READY=1'
        echo "cd /d \"$(cygpath -w "$ROOT")\""
        echo "\"$BASH_EXE\" \"$VS_SCRIPT\" --config $CONFIG --log-dir \"$VS_LOG\""
        echo 'exit /b %errorlevel%'
    } > "$BAT" || exit 1
    echo "ci: vsdevcmd=$VSDEVCMD"
    cmd //c "$(cygpath -w "$BAT")"
    exit $?
fi

# ---------------------------------------------------------------------------
# Toolchain presence: readable failure instead of a cryptic cmake error.
# ---------------------------------------------------------------------------
for tool in cmake ctest ninja python; do
    command -v "$tool" >/dev/null 2>&1 || \
        fail "$tool is not on PATH; VsDevCmd should provide cmake/ctest/ninja, python comes from the host"
done
[ -n "${VCPKG_ROOT:-}" ] || fail "VCPKG_ROOT is not set (the workflow bootstraps vcpkg and exports it)"
VCPKG=$VCPKG_ROOT/vcpkg.exe
[ -f "$VCPKG" ] || VCPKG=$VCPKG_ROOT/vcpkg
[ -x "$VCPKG" ] || fail "vcpkg executable not found under VCPKG_ROOT=$VCPKG_ROOT"

echo "ci: cmake=$(cmake --version | head -1)"
echo "ci: ninja=$(ninja --version | head -1)"
echo "ci: ctest=$(ctest --version | head -1)"
echo "ci: python=$(python --version 2>&1 | head -1)"
echo "ci: vcpkg=$("$VCPKG" version 2>/dev/null | head -1)"

# Generated .glb fixtures are gitignored (.gitignore:365); a fresh checkout
# needs them before ctest's mr_gltf target can pass.
( CI_PYTHON=python MR_CI_LOG_DIR="$LOG_DIR" \
    bash "$ROOT/tools/ci_ensure_fixtures.sh" ) > "$LOG_DIR/fixtures-step.log" 2>&1
code=$?
echo "ci: fixtures exit=$code $(tail -1 "$LOG_DIR/fixtures-step.log")"
if [ $code -ne 0 ]; then
    cat "$LOG_DIR/fixtures-step.log" >&2
    fail "test fixture generation failed"
fi

# ---------------------------------------------------------------------------
# One configuration: configure, build (0 warnings), ctest, shaders, smoke.
# ---------------------------------------------------------------------------
run_config() {
    local cfg=$1
    local preset="x64-$cfg"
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

    ( cmake --build --preset "$preset" ) > "$base-build.log" 2>&1
    code=$?
    local warnings
    warnings=$(grep -a -c -E "warning C[0-9]+" "$base-build.log")
    echo "ci: build $cfg exit=$code warning lines=$warnings"
    if [ $code -ne 0 ] || [ "$warnings" != "0" ]; then
        show_tail "$base-build.log"
        return 1
    fi

    ( ctest --preset "$preset" ) > "$base-ctest.log" 2>&1
    code=$?
    echo "ci: ctest $cfg exit=$code $(grep -a 'tests passed' "$base-ctest.log" | tail -1)"
    if [ $code -ne 0 ]; then
        show_tail "$base-ctest.log"
        status=1
    fi

    local manifest="$build/shader-manifest.txt"
    local shaders="$build/shaders"
    python "$ROOT/tools/ci_shader_census.py" --manifest "$manifest" --shaders "$shaders" \
        > "$base-census.log" 2>&1
    code=$?
    echo "ci: shader census $cfg exit=$code $(grep -a '^shader census: manifest=' "$base-census.log" | tail -1)"
    if [ $code -ne 0 ]; then
        cat "$base-census.log" >&2
        status=1
    fi

    local dxil_dll
    dxil_dll=$(sed -n 's/^dxil_dll=//p' "$build/ci-info.txt" 2>/dev/null | head -1 | tr -d '\r')
    local -a dxil_files=()
    if [ -f "$manifest" ]; then
        while IFS= read -r name; do
            name=${name%$'\r'}
            [ -n "$name" ] && dxil_files+=("$shaders/$name")
        done < <(grep -a '\.dxil$' "$manifest")
    fi
    if [ -z "$dxil_dll" ] || [ ! -f "$dxil_dll" ] || [ ${#dxil_files[@]} -eq 0 ]; then
        echo "ci: dxil validator $cfg exit=1 (dxil.dll='$dxil_dll', containers=${#dxil_files[@]})"
        status=1
    else
        "$build/bin/mr_dxil_validate.exe" --dxil "$dxil_dll" --selftest "${dxil_files[@]}" \
            > "$base-dxil.log" 2>&1
        code=$?
        echo "ci: dxil validator $cfg exit=$code containers=${#dxil_files[@]}"
        if [ $code -ne 0 ]; then
            show_tail "$base-dxil.log"
            status=1
        fi
    fi

    "$build/bin/mr.exe" --help > "$base-help.log" 2>&1
    code=$?
    local usage=no
    grep -aq 'Usage: mr \[options\]' "$base-help.log" && usage=yes
    echo "ci: smoke $cfg exit=$code usage=$usage"
    if [ $code -ne 0 ] || [ "$usage" != "yes" ]; then
        show_tail "$base-help.log"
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
done

echo "ci: configs=$(IFS=,; echo "${configs[*]}")"
echo "ci: log dir=$LOG_DIR"
if [ $status -eq 0 ]; then
    echo "ci: M4-05 CI: PASS"
else
    echo "ci: M4-05 CI: FAIL" >&2
fi
exit $status
