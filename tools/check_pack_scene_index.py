#!/usr/bin/env python3
"""Verify per-source scene selection through the Windows package and world C ABI."""

import argparse
import ctypes
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
from types import SimpleNamespace

import abi_ctypes as abi
from check_async_world import path_arg, renderer_log
from check_pack_runtime import ROOT, fixture


def make_fixtures(work, packer):
    assets = work / "assets"
    fixture(assets)
    single = assets / "scene.gltf"
    base = json.loads(single.read_text(encoding="utf-8"))

    def multi(name, count, default):
        model = dict(base, scene=default, scenes=[{"nodes": [i]} for i in range(count)],
                     nodes=[dict(base["nodes"][0], translation=[i, 1, 0]) for i in range(count)])
        path = assets / name
        path.write_text(json.dumps(model), encoding="utf-8")
        return path

    boot = multi("bootstrap.gltf", 3, 0)
    disk = multi("cold-disk.gltf", 3, 0)
    packed = multi("package-multi.gltf", 2, 1)
    package = work / "scene-index.mrpkg"
    entries = [arg for path in (single, packed, assets / "model.bin", assets / "pixel.png")
               for arg in ("--add", f"nested/{path.name}={path}")]
    subprocess.run([str(packer), "--out", str(package), *entries,
                    "--scene", "nested/scene.gltf"], check=True, timeout=30)
    return boot, disk, package


def run(lib, build, driver, boot, disk, package, messages):
    desc = abi.MrDescFull()
    abi.fill(desc, SimpleNamespace(driver=driver, width=320, height=240, msaa=1),
             path_arg(build / "bin"), path_arg(build / "abi/shaders"), path_arg(boot))
    desc.scene_index = 1
    handle = lib.mr_create(ctypes.byref(desc))
    assert handle, abi.last_error(lib)

    def call(name, *args):
        status = getattr(lib, name)(handle, *args)
        assert status == abi.MR_OK, (name, status, abi.last_error(lib))

    def read(name, storage=ctypes.c_uint32):
        value = storage()
        call(name, ctypes.byref(value))
        return value.value

    def generation():
        return read("mr_world_generation", ctypes.c_uint64)

    def settle(label):
        deadline = time.monotonic() + 30
        while read("mr_is_pending_load"):
            assert time.monotonic() < deadline, f"{label}: load never settled"
            call("mr_begin_frame", 0.0)
            time.sleep(0.001)

    def expect_world(expected):
        count = read("mr_world_source_count")
        assert count == len(expected), (count, expected)
        offset = 0
        for source, nodes, selected in expected:
            span = abi.MrWorldSourceInfo()
            span.size = ctypes.sizeof(span)
            call("mr_world_source_info", source, ctypes.byref(span))
            assert (span.first_node, span.node_count) == (offset, nodes), (source, offset, nodes)
            active = []
            for local in range(nodes):
                info = abi.MrNodeInfo()
                info.size = ctypes.sizeof(info)
                call("mr_scene_node_info", span.first_node + local, ctypes.byref(info))
                if info.flags & 1:  # MrNodeInfo.flags bit 0: in_scene
                    active.append(local)
            assert active == [selected], f"source {source}: active nodes {active}, wanted {[selected]}"
            offset += nodes
        assert read("mr_scene_node_count") == offset

    def install(label, counter, start, *signals):
        settle(label)
        logs = messages[start:]
        failures = [line for line in logs if b"Merge rejected:" in line or b"Async load failed:" in line]
        assert generation() == counter + 1, f"{label}: no installation; {failures}"
        for needle in signals:
            assert any(all(part in line for part in needle) for line in logs), (label, needle)

    def change(label, name, *args, signals=()):
        before, start = generation(), len(messages)
        call(name, *args)
        install(label, before, start, *signals)

    def pack_add(pack, entry, label, *signals):
        source = ctypes.c_uint32()
        change(label, "mr_pack_source_add", pack, entry, ctypes.byref(source), signals=signals)
        return source.value

    single_entry = b"nested/scene.gltf"
    multi_entry = b"nested/package-multi.gltf"
    miss = (b"Merge source ", single_entry)
    hit = (b"Asset registry: hit scene.gltf",)

    try:
        settle("startup")
        assert read("mr_is_scene_ready") == 1
        expect_world([(0, 3, 1)])
        pack = ctypes.c_uint32()
        call("mr_pack_mount", path_arg(package), ctypes.byref(pack))

        single = pack_add(pack.value, single_entry, "one-scene package in a nondefault world", miss)
        expect_world([(0, 3, 1), (single, 1, 0)])
        change("remove first package source", "mr_world_load_remove", single)
        expect_world([(0, 3, 1)])

        # The ordered paths are the same after this reload and the next add,
        # but the bootstrap selection changes. The old merge must not be reused.
        change("explicit full reload", "mr_load_model", path_arg(boot), 2)
        expect_world([(0, 3, 2)])
        single = pack_add(pack.value, single_entry, "same paths, different index", miss)
        expect_world([(0, 3, 2), (single, 1, 0)])
        change("remove before a cache hit", "mr_world_load_remove", single)
        single = pack_add(pack.value, single_entry, "identical selections hit the cache", hit)
        expect_world([(0, 3, 2), (single, 1, 0)])

        packed = pack_add(pack.value, multi_entry, "nonzero glTF default")
        mixed = [(0, 3, 2), (single, 1, 0), (packed, 2, 1)]
        expect_world(mixed)

        # No frame between the edits: the failed reload must not publish its
        # index or let the superseded removal change any existing selection.
        before, start = generation(), len(messages)
        call("mr_world_load_remove", single)
        assert read("mr_is_pending_load") == 1
        call("mr_load_model", path_arg(boot), 99)
        settle("failed replacement of mixed world")
        assert generation() == before and read("mr_load_failed") == 0
        assert any(b"Async load failed:" in line and b"Scene index 99 does not exist" in line
                   for line in messages[start:])
        expect_world(mixed)

        call("mr_pack_unmount", pack.value)
        extra = ctypes.c_uint32()
        change("cold add after unmount", "mr_world_load_add", path_arg(disk), ctypes.byref(extra),
               signals=((b"Merge source ", multi_entry), (b"Merge source ", b"cold-disk.gltf")))
        expect_world([(0, 3, 2), (single, 1, 0), (packed, 2, 1), (extra.value, 3, 1)])

        change("cold remove with another unmounted pack source", "mr_world_load_remove", single,
               signals=((b"Merge source ", multi_entry),))
        expect_world([(0, 3, 2), (packed, 2, 1), (extra.value, 3, 1)])
        print("package scene_index: boot, default, cold merges and distinct cache keys: PASS")
    finally:
        lib.mr_destroy(handle)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "out/build/x64-release")
    parser.add_argument("--work-dir", type=Path, required=True)
    parser.add_argument("--driver", choices=("direct3d12", "vulkan"), default="direct3d12")
    args = parser.parse_args()
    args.work_dir.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(dir=args.work_dir.resolve()))
    build = args.build_dir.resolve()
    temp = work / "temp"
    temp.mkdir()
    os.environ.update(TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp))
    boot, disk, package = make_fixtures(work, build / "bin/mr_pack.exe")
    lib = abi.bind(build / "abi/mr.dll", build / "api-manifest.txt")
    with renderer_log(build / "abi/SDL3.dll") as messages:
        run(lib, build, args.driver, boot, disk, package, messages)
    assert not list(temp.iterdir()), f"package files survived renderer destroy: {temp}"


if __name__ == "__main__":
    main()
