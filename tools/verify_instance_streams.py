"""M25-01 persistent instance stream acceptance (D3D12 / Vulkan).

Drives a live renderer through the public C ABI and checks that:
  * the static scene stream uploads once and then goes idle,
  * a dirty instance-group patch uploads only its own span bytes,
  * the two frame-in-flight ring slots produce byte-identical frames after a
    full upload, a dirty patch, a visibility round-trip, a growth and a shrink,
  * destroying a group releases its ring region for the next allocations.

The shell gate greps the captured log for the exact byte lines printed by the
renderer ("Instance stream: ..."); this script owns the pixel and API checks.
"""

import argparse
import ctypes
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import abi_ctypes as t  # noqa: E402

STRIDE = 152


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--driver", default="direct3d12")
    parser.add_argument("--capture-dir", default=str(ROOT / "out" / "instance-streams"))
    args = parser.parse_args()

    out_dir = Path(args.capture_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    release = ROOT / "out" / "build" / "x64-release"
    lib = t.bind(release / "abi" / "mr.dll", release / "api-manifest.txt")
    asset_root = (release / "bin").resolve()
    shader_dir = (release / "abi" / "shaders").resolve()
    model = str(asset_root).encode() + b"/assets/models/instance_stress.glb"

    desc_args = argparse.Namespace(driver=args.driver, width=1280, height=720,
                                   msaa=1, scene_index=-1)
    desc = t.MrDescRetain()
    t.fill(desc, desc_args, str(asset_root).encode(),
           str(shader_dir).encode(), model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"verify_instance_streams: FAIL mr_create: {t.last_error(lib)}")
        return 1

    failures = []

    def expect(condition, text):
        if not condition:
            failures.append(text)
            print("FAIL", text)

    def begin(count=1):
        for _ in range(count):
            expect(lib.mr_begin_frame(handle, 1.0 / 60.0) == 0,
                   "mr_begin_frame failed")

    def freeze_playback():
        cls = next(e[2] for e in t._GROUP_TYPES_TIER_A if e[0] == "MrPlaybackParams")
        params = cls()
        params.size = 20
        expect(lib.mr_get_playback_params(handle, ctypes.byref(params)) == 0,
               "playback read failed")
        params.paused = 1
        expect(lib.mr_set_playback_params(handle, ctypes.byref(params)) == 0,
               "playback pause failed")

    def make_transforms(count, shift=0.0):
        array = (t.MrInstanceTransform * count)()
        for i in range(count):
            array[i].translation[0] = (i % 20) * 2.0 - 18.0 + shift
            array[i].translation[2] = (i // 20) * 2.0 - 10.0
            array[i].rotation[3] = 1.0
            array[i].scale[0] = array[i].scale[1] = array[i].scale[2] = 0.5
            array[i].color[0] = array[i].color[1] = array[i].color[2] = array[i].color[3] = 1.0
        return array

    def capture(name):
        path = out_dir / name
        expect(lib.mr_capture(handle, str(path).encode()) == 0,
               f"capture {name} failed")
        return path.read_bytes() if path.exists() else b""

    def create_group(max_instances):
        group_desc = t.m25_group_desc()
        group_desc.prototype_entity = 0
        group_desc.max_instances = max_instances
        group = ctypes.c_uint32(0)
        expect(lib.mr_instance_group_create(handle, ctypes.byref(group_desc),
                                            ctypes.byref(group)) == 0,
               "group create failed")
        return group.value

    try:
        ok, frames = t.wait_for_scene(lib, handle, "instance streams")
        expect(ok, "scene never became ready")
        freeze_playback()
        begin(3)

        # Static stream: paused frames leave the persistent stream untouched.
        expect(capture("static-a.bmp") == capture("static-b.bmp"),
               "static persistent stream changed between idle frames")

        gid = create_group(200)
        expect(lib.mr_instance_group_set_transforms(
            handle, gid, make_transforms(100), 100) == 0, "set 100 failed")
        begin(2)
        a1 = capture("full-a.bmp")
        begin(1)
        a2 = capture("full-b.bmp")
        expect(a1 == a2 and len(a1) > 0, "ring slots disagree on a full upload")

        patch = make_transforms(4, shift=11.0)
        expect(lib.mr_instance_group_update_transforms(
            handle, gid, 10, patch, 4) == 0, "dirty patch failed")
        begin(1)
        b1 = capture("patch-a.bmp")
        begin(1)
        b2 = capture("patch-b.bmp")
        expect(b1 == b2, "ring slots disagree after a dirty patch")
        expect(b1 != a1, "dirty patch did not change the image")
        begin(3)
        b3 = capture("patch-c.bmp")
        expect(b3 == b1, "idle frames changed the patched image")

        expect(lib.mr_instance_group_set_visible(handle, gid, 0) == 0, "hide failed")
        begin(2)
        hidden = capture("hidden.bmp")
        expect(hidden != b1, "hidden group is still drawn")
        expect(lib.mr_instance_group_set_visible(handle, gid, 1) == 0, "show failed")
        begin(2)
        shown = capture("shown.bmp")
        expect(shown == b1, "shown group did not restore the patched image")

        expect(lib.mr_instance_group_set_transforms(
            handle, gid, make_transforms(130, shift=3.0), 130) == 0, "set 130 failed")
        begin(1)
        e1 = capture("grow-a.bmp")
        begin(1)
        e2 = capture("grow-b.bmp")
        expect(e1 == e2, "ring slots disagree after growth")
        expect(e1 != shown, "growth did not change the image")

        expect(lib.mr_instance_group_set_transforms(
            handle, gid, make_transforms(50), 50) == 0, "set 50 failed")
        begin(1)
        f1 = capture("shrink-a.bmp")
        begin(1)
        f2 = capture("shrink-b.bmp")
        expect(f1 == f2, "ring slots disagree after shrink")

        expect(lib.mr_instance_group_destroy(handle, gid) == 0, "destroy failed")
        g2 = create_group(100)
        expect(lib.mr_instance_group_set_transforms(
            handle, g2, make_transforms(60), 60) == 0, "set g2 failed")
        g3 = create_group(100)
        expect(lib.mr_instance_group_set_transforms(
            handle, g3, make_transforms(70, shift=6.0), 70) == 0, "set g3 failed")
        begin(1)
        r1 = capture("reuse-a.bmp")
        begin(1)
        r2 = capture("reuse-b.bmp")
        expect(r1 == r2, "ring slots disagree after allocator reuse")
        expect(r1 != f1, "reused groups did not change the image")
        print(f"verify_instance_streams: full={100 * STRIDE} B, patch={4 * STRIDE} B, "
              f"grow={130 * STRIDE} B, shrink={50 * STRIDE} B, "
              f"reuse={130 * STRIDE} B across 2 ring slot(s)")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"verify_instance_streams: FAIL ({len(failures)} check(s))")
        return 1
    print("verify_instance_streams: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
