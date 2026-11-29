#!/usr/bin/env python3
"""Exercise latest-wins world loading through the real Windows C ABI."""

import argparse
from contextlib import contextmanager
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
from types import SimpleNamespace

import abi_ctypes as abi
from check_pack_runtime import ROOT, fixture


def path_arg(path):
    return str(path).encode("utf-8")


@contextmanager
def renderer_log(dll):
    # The upload slot is deliberately not a separate public query. Observe its
    # first submitted slice via the same SDL runtime the renderer links.
    sdl = ctypes.CDLL(str(dll))
    output = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                             ctypes.c_char_p)
    sdl.SDL_GetLogOutputFunction.argtypes = [ctypes.POINTER(output),
                                             ctypes.POINTER(ctypes.c_void_p)]
    sdl.SDL_GetLogOutputFunction.restype = None
    sdl.SDL_SetLogOutputFunction.argtypes = [output, ctypes.c_void_p]
    sdl.SDL_SetLogOutputFunction.restype = None
    previous, userdata = output(), ctypes.c_void_p()
    messages = []
    sdl.SDL_GetLogOutputFunction(ctypes.byref(previous), ctypes.byref(userdata))

    @output
    def capture(_, category, priority, message):
        messages.append(message)
        if previous:
            previous(userdata, category, priority, message)

    sdl.SDL_SetLogOutputFunction(capture, None)
    try:
        yield messages
    finally:
        sdl.SDL_SetLogOutputFunction(previous, userdata)


def run(lib, build, work, messages):
    desc = abi.MrDescFull()
    model = ROOT / "assets/models/minimal_cube.glb"
    abi.fill(desc, SimpleNamespace(driver="direct3d12", width=320, height=240, msaa=1),
             path_arg(build / "bin"), path_arg(work / "shaders"), path_arg(model))
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        raise AssertionError(abi.last_error(lib))

    def call(name, *args):
        status = getattr(lib, name)(handle, *args)
        if status != abi.MR_OK:
            raise AssertionError(f"{name}: {status}: {abi.last_error(lib)}")

    def read(name, storage=ctypes.c_uint32):
        value = storage()
        call(name, ctypes.byref(value))
        return value.value

    def world():
        return (read("mr_world_generation", ctypes.c_uint64), read("mr_world_source_count"),
                read("mr_entity_count"), read("mr_load_failed"))

    def source_status(source):
        info = abi.MrWorldSourceInfo()
        info.size = ctypes.sizeof(info)
        return lib.mr_world_source_info(handle, source, ctypes.byref(info)), info.node_count

    def pump_until(predicate, label):
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if predicate():
                return
            call("mr_begin_frame", 0.0)
            time.sleep(0.001)
        raise AssertionError(f"timed out waiting for {label}")

    def verify_world(expected):
        actual = world()
        if actual != expected:
            raise AssertionError(f"world changed: generation, sources, entities, fatal: "
                                 f"expected {expected}, got {actual}")

    def pack_edit(pack_id, entry, source):
        return lib.mr_pack_source_add(handle, pack_id, entry, ctypes.byref(source))

    def capture(name):
        path = work / f"{name}.bmp"
        call("mr_capture", path_arg(path))
        return path.read_bytes()

    def log_index(start, *parts):
        return next((i for i, line in enumerate(messages[start:], start)
                     if all(part in line for part in parts)), None)

    def logged(start, *parts):
        return log_index(start, *parts) is not None

    def tune_upload(budget):
        tuning_type = next(item[2] for item in abi._GROUP_TYPES_TIER_A
                           if item[0] == "MrLoadTuningParams")
        tune = tuning_type(ctypes.sizeof(tuning_type), budget, 8)
        call("mr_set_load_tuning_params", ctypes.byref(tune))

    def recover(expected, edit, label):
        def apply():
            verify_world(expected)
            status = edit()
            if status == abi.MR_UNAVAILABLE:
                return False
            if status != abi.MR_OK:
                raise AssertionError(f"{label}: {status}: {abi.last_error(lib)}")
            return True

        pump_until(apply, label)
        verify_world(expected)

    try:
        pump_until(lambda: read("mr_is_scene_ready"), "bootstrap")
        baseline = world()
        assert baseline == (1, 1, 1, 0), baseline
        pak = ctypes.c_uint32()
        call("mr_pack_mount", path_arg(work / "world.mrpkg"), ctypes.byref(pak))
        obsolete = ctypes.c_uint32()
        assert pack_edit(pak, b"scene.gltf", obsolete) == abi.MR_OK
        # No frame between the two requests. With the old loader the worker
        # processes both in order and the first Ready can still be installed.
        call("mr_load_model", path_arg(work / "missing.glb"), -1)
        added = ctypes.c_uint32()
        recover(baseline, lambda: pack_edit(pak, b"scene.gltf", added),
                "a new pack source after the replacement failed")
        assert source_status(obsolete.value)[0] == abi.MR_INVALID_ARGUMENT
        assert added.value != obsolete.value, (added.value, obsolete.value)
        installed = (2, 2, 2, 0)
        pump_until(lambda: world() == installed, "successful pack install")
        assert source_status(added.value) == (abi.MR_OK, 1)
        print("async gate: superseded pack never published; later pack source installed", flush=True)

        # Bootstrap remains cached. Queuing a full reload must not overwrite
        # the live two-source table, and a later failed miss must displace it.
        call("mr_load_model", path_arg(model), -1)
        verify_world(installed)
        call("mr_load_model", path_arg(work / "missing.glb"), -1)
        pump_until(lambda: not read("mr_is_pending_load"), "failed miss that superseded a hit")
        verify_world(installed)
        assert source_status(added.value) == (abi.MR_OK, 1)

        # Force multiple upload frames. Replace the request only after its
        # decode has been adopted and the first upload has been submitted.
        tune_upload(64)
        start = len(messages)
        call("mr_load_model", path_arg(ROOT / "assets/models/load_stress.glb"), -1)
        pump_until(lambda: logged(start, b"Async decode ready:", b"load_stress.glb")
                   and logged(start, b"Upload frame 1:"), "first upload slice")
        verify_world(installed)
        assert read("mr_is_pending_load") == 1
        assert lib.mr_world_load_remove(handle, added.value) == abi.MR_UNAVAILABLE
        call("mr_load_model", path_arg(work / "missing-during-upload.glb"), -1)
        pump_until(lambda: not read("mr_is_pending_load"), "replacement during upload")
        verify_world(installed)
        discarded = log_index(start, b"Pending slot superseded:", b"load_stress.glb")
        failed = log_index(start, b"Async load failed:", b"missing-during-upload.glb")
        assert discarded is not None and failed is not None and discarded < failed, (
            "superseded slot was not discarded before handling the new failure")
        assert not logged(start, b"Upload frame 2:"), "superseded slot still uploaded"
        tune_upload(8192)

        broken = ctypes.c_uint32()
        assert pack_edit(pak, b"broken.gltf", broken) == abi.MR_OK
        assert read("mr_is_pending_load") == 1
        assert lib.mr_world_load_remove(handle, added.value) == abi.MR_UNAVAILABLE
        pump_until(lambda: not read("mr_is_pending_load"), "invalid package scene")
        verify_world(installed)
        assert source_status(broken.value)[0] == abi.MR_INVALID_ARGUMENT
        print("async gate: failed decode preserved both committed sources", flush=True)

        # Fail after decode and upload: this morph variant is not needed by
        # either installed scene, and its shader is absent from the test copy.
        call("mr_entity_set_visible", 0, 0)
        before = capture("before-tail-failure")
        rejected = ctypes.c_uint32()
        start = len(messages)
        assert pack_edit(pak, b"morph.glb", rejected) == abi.MR_OK
        pump_until(lambda: not read("mr_is_pending_load"), "missing morph vertex shader")
        assert logged(start, b"Async decode ready:") and logged(start, b"Upload frame 1:")
        assert logged(start, b"Scene swap failed:", b"scene_morph.vert.dxil")
        verify_world(installed)
        assert source_status(rejected.value)[0] == abi.MR_INVALID_ARGUMENT
        assert source_status(added.value) == (abi.MR_OK, 1)
        visible = ctypes.c_uint32(1)
        call("mr_entity_get_visible", 0, ctypes.byref(visible))
        assert visible.value == 0, "scene edits were lost while rolling back"
        assert before == capture("after-tail-failure"), "display changed after failed install"

        # Same source and same mount, with only the missing shader restored.
        # This also checks that the failed candidate did not poison its cache.
        shutil.copy2(build / "abi/shaders/scene_morph.vert.dxil", work / "shaders")
        morph = ctypes.c_uint32()
        assert pack_edit(pak, b"morph.glb", morph) == abi.MR_OK
        pump_until(lambda: not read("mr_is_pending_load"), "retry with restored shader")
        assert world()[0:2] == (3, 3), world()
        assert source_status(morph.value)[0] == abi.MR_OK
        call("mr_world_load_remove", morph.value)
        pump_until(lambda: world() == (4, 2, 2, 0), "morph source removal")
        call("mr_world_load_remove", added.value)
        pump_until(lambda: world() == (5, 1, 1, 0), "original source removal")
        print("async gate: failed install preserved pixels and edits; retry and removals passed", flush=True)
    finally:
        lib.mr_destroy(handle)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "out/build/x64-release")
    parser.add_argument("--work-dir", type=Path, required=True)
    args = parser.parse_args()
    args.work_dir.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(dir=args.work_dir.resolve()))
    build = args.build_dir.resolve()
    print(f"async gate: fixtures in {work}", flush=True)
    shutil.copytree(build / "abi/shaders", work / "shaders",
                    ignore=shutil.ignore_patterns("scene_morph.vert.dxil"))
    temp = work / "temp"
    temp.mkdir()
    os.environ.update(TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp))
    bundle = work / "bundle"
    fixture(bundle)
    (bundle / "broken.gltf").write_text("not valid glTF", encoding="ascii")
    entries = [arg for name in ("scene.gltf", "model.bin", "pixel.png", "broken.gltf")
               for arg in ("--add", f"{name}={bundle / name}")]
    subprocess.run([str(build / "bin/mr_pack.exe"), "--out", str(work / "world.mrpkg"),
                    *entries, "--add", f"morph.glb={ROOT / 'assets/models/morph_showcase.glb'}",
                    "--scene", "scene.gltf"], check=True, timeout=30)
    lib = abi.bind(build / "abi/mr.dll", build / "api-manifest.txt")
    with renderer_log(build / "abi/SDL3.dll") as messages:
        run(lib, build, work, messages)
    assert not list(temp.iterdir()), f"leaked package materialization: {temp}"
    print("asynchronous world requests: PASS")


if __name__ == "__main__":
    main()
