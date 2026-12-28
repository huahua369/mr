#!/bin/bash
# Regenerate gitignored glTF fixtures on a fresh checkout so ctest's mr_gltf
# target can run on hosted runners (.gitignore:365 ignores *.glb). Skipped when
# the generated fixtures are already present in the working tree.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
PY=${CI_PYTHON:-python3}
LOG_DIR=${MR_CI_LOG_DIR:-out/ci-logs}

if [ -f "$ROOT/tests/fixtures/material_variants.glb" ] && \
   [ -f "$ROOT/assets/models/quantized_showcase.glb" ]; then
    echo "fixtures: present"
    exit 0
fi

mkdir -p "$LOG_DIR"
if ! "$PY" -c 'import PIL' >/dev/null 2>&1; then
    for flags in "--break-system-packages" "--user" ""; do
        # shellcheck disable=SC2086
        "$PY" -m pip install --quiet $flags pillow > "$LOG_DIR/fixtures-pip.log" 2>&1 && \
            "$PY" -c 'import PIL' >/dev/null 2>&1 && break
    done
    if ! "$PY" -c 'import PIL' >/dev/null 2>&1; then
        cat "$LOG_DIR/fixtures-pip.log" >&2
        echo "fixtures: Pillow unavailable for generate_test_assets.py" >&2
        exit 1
    fi
fi

"$PY" "$ROOT/tools/generate_test_assets.py" > "$LOG_DIR/fixtures.log" 2>&1 || {
    cat "$LOG_DIR/fixtures.log" >&2
    echo "fixtures: generate_test_assets.py failed" >&2
    exit 1
}
echo "fixtures: generated"
