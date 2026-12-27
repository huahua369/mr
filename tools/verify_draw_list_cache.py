"""M25-01 draw-list cache acceptance (D3D12 / Vulkan).

Drives a live renderer through the public C ABI and checks that the cached
draw list is observationally identical to a rebuild:
  * repeated frames of a paused scene keep every scene counter and the image
    byte-identical while the cache hits,
  * a camera move rebuilds, and restoring the camera restores the exact image
    and counters,
  * group visibility, transform replacement, group destroy/recreate and a
    prototype transform round-trip each invalidate and restore byte-identically,
  * a material factor write and a primitive material swap round-trip the same
    way.

The shell gate also greps the captured log for the renderer's
"Draw list: cache hit" transition line.
"""

import argparse
import ctypes
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import abi_ctypes as t  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--driver", default="direct3d12")
    parser.add_argument("--capture-dir", default=str(ROOT / "out" / "draw-list-cache"))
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
        print(f"verify_draw_list_cache: FAIL mr_create: {t.last_error(lib)}")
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

    def counters():
        stats = t.stats_snapshot(lib, handle)
        expect(stats is not None, "mr_scene_stats failed")
        return t.counters_of(stats) if stats is not None else b""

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
        ok, _ = t.wait_for_scene(lib, handle, "draw list cache")
        expect(ok, "scene never became ready")
        freeze_playback()
        begin(4)

        group = create_group(200)
        expect(lib.mr_instance_group_set_transforms(
            handle, group, make_transforms(100), 100) == 0, "set 100 failed")
        begin(3)

        base_image = capture("base.bmp")
        base_counters = counters()
        stats = t.stats_snapshot(lib, handle)
        expect(len(base_image) > 0, "baseline capture empty")
        print(f"verify_draw_list_cache: baseline visible={stats.visible_primitives} "
              f"culled={stats.culled_primitives} casters={stats.shadow_casters} "
              f"batches={stats.batches} draws={stats.draw_calls} "
              f"instances={stats.instances}")

        # 1. Eight hit frames must keep image and every counter identical.
        for index in range(8):
            begin(1)
            expect(counters() == base_counters,
                   f"cached frame {index} changed the scene counters")
            expect(capture(f"hit-{index}.bmp") == base_image,
                   f"cached frame {index} changed the image")

        # 2. Camera round-trip: a moved eye rebuilds, the reset restores bytes.
        view = t.MrCameraView()
        view.size = ctypes.sizeof(view)
        expect(lib.mr_get_camera_view(handle, ctypes.byref(view)) == 0,
               "camera view read failed")
        baseline_view = t.MrCameraView.from_buffer_copy(view)
        moved = t.MrCameraView.from_buffer_copy(view)
        moved.position[0] += 45.0
        expect(lib.mr_set_camera_view(handle, ctypes.byref(moved)) == 0,
               "camera view set failed")
        begin(3)
        moved_image = capture("camera-moved.bmp")
        expect(moved_image != base_image, "camera move did not rebuild the draw list")
        expect(lib.mr_set_camera_view(handle, ctypes.byref(baseline_view)) == 0,
               "camera view restore failed")
        begin(3)
        expect(capture("camera-restored.bmp") == base_image,
               "camera restore did not restore the exact image")
        expect(counters() == base_counters,
               "camera restore did not restore the scene counters")

        # 3. Group visibility round-trip.
        expect(lib.mr_instance_group_set_visible(handle, group, 0) == 0, "hide failed")
        begin(3)
        hidden_image = capture("hidden.bmp")
        expect(hidden_image != base_image, "hidden group is still drawn")
        expect(lib.mr_instance_group_set_visible(handle, group, 1) == 0, "show failed")
        begin(3)
        expect(capture("shown.bmp") == base_image,
               "showing the group did not restore the exact image")
        expect(counters() == base_counters,
               "showing the group did not restore the scene counters")

        # 4. Transform replacement round-trip (also exercises a dirty patch).
        expect(lib.mr_instance_group_update_transforms(
            handle, group, 10, make_transforms(4, shift=11.0), 4) == 0,
            "dirty patch failed")
        begin(3)
        patched_image = capture("patched.bmp")
        expect(patched_image != base_image, "dirty patch did not change the image")
        expect(lib.mr_instance_group_set_transforms(
            handle, group, make_transforms(100), 100) == 0, "restore transforms failed")
        begin(3)
        expect(capture("transforms-restored.bmp") == base_image,
               "restoring transforms did not restore the exact image")
        expect(counters() == base_counters,
               "restoring transforms did not restore the scene counters")

        # 5. Destroy and recreate: the registry revision and the region
        #    reallocation both have to invalidate the cached list.
        expect(lib.mr_instance_group_destroy(handle, group) == 0, "destroy failed")
        begin(3)
        expect(capture("destroyed.bmp") != base_image,
               "destroying the group did not change the image")
        group = create_group(200)
        expect(lib.mr_instance_group_set_transforms(
            handle, group, make_transforms(100), 100) == 0, "recreate set failed")
        begin(3)
        expect(capture("recreated.bmp") == base_image,
               "recreating the group did not restore the exact image")
        expect(counters() == base_counters,
               "recreating the group did not restore the scene counters")

        # 6. Prototype entity transform round-trip (pose version bump).
        original = t.MrEntityTransform()
        original.size = ctypes.sizeof(original)
        expect(lib.mr_entity_get_transform(handle, 0, ctypes.byref(original)) == 0,
               "entity transform read failed")
        moved_entity = t.MrEntityTransform.from_buffer_copy(original)
        moved_entity.translation[1] += 0.8
        expect(lib.mr_entity_set_transform(handle, 0, ctypes.byref(moved_entity)) == 0,
               "entity transform write failed")
        begin(3)
        expect(capture("entity-moved.bmp") != base_image,
               "entity move did not change the image")
        expect(lib.mr_entity_set_transform(handle, 0, ctypes.byref(original)) == 0,
               "entity transform restore failed")
        begin(3)
        expect(capture("entity-restored.bmp") == base_image,
               "entity restore did not restore the exact image")
        expect(counters() == base_counters,
               "entity restore did not restore the scene counters")

        # 7. Material factor write and primitive material swap round-trips.
        primitive = t.MrPrimitiveInfo()
        primitive.size = ctypes.sizeof(primitive)
        expect(lib.mr_scene_primitive_info(handle, 0, ctypes.byref(primitive)) == 0,
               "primitive info failed")
        material = primitive.material
        original_params = t.MrMaterialParams()
        original_params.size = ctypes.sizeof(original_params)
        expect(lib.mr_material_get_params(handle, material,
                                          ctypes.byref(original_params)) == 0,
               "material params read failed")
        repainted = t.MrMaterialParams.from_buffer_copy(original_params)
        repainted.base_color_factor[0] = 0.9
        repainted.base_color_factor[1] = 0.1
        repainted.base_color_factor[2] = 0.7
        repainted.base_color_factor[3] = 1.0
        expect(lib.mr_material_set_params(handle, material,
                                          ctypes.byref(repainted)) == 0,
               "material params write failed")
        begin(3)
        repainted_image = capture("material-repainted.bmp")
        expect(repainted_image != base_image,
               "material factor write did not change the image")
        expect(lib.mr_material_set_params(handle, material,
                                          ctypes.byref(original_params)) == 0,
               "material params restore failed")
        begin(3)
        expect(capture("material-restored.bmp") == base_image,
               "material restore did not restore the exact image")
        expect(counters() == base_counters,
               "material restore did not restore the scene counters")

        material_count = ctypes.c_uint32(0)
        expect(lib.mr_material_count(handle, ctypes.byref(material_count)) == 0,
               "material count failed")
        if material_count.value > 1:
            swapped = (material + 1) % material_count.value
            expect(lib.mr_scene_primitive_set_material(handle, 0, swapped) == 0,
                   "primitive material swap failed")
            begin(3)
            swapped_image = capture("material-swapped.bmp")
            expect(swapped_image != base_image,
                   "primitive material swap did not change the image")
            expect(lib.mr_scene_primitive_reset_material(handle, 0) == 0,
                   "primitive material reset failed")
            begin(3)
            expect(capture("material-reset.bmp") == base_image,
                   "reset material did not restore the exact image")
            expect(counters() == base_counters,
                   "reset material did not restore the scene counters")

        # 8. Structural edit pair invalidates and settles back to the same list.
        created = ctypes.c_uint32(0)
        expect(lib.mr_entity_add(handle, 0, ctypes.byref(created)) == 0,
               "structural add failed")
        begin(3)
        expect(lib.mr_entity_remove(handle, created.value) == 0,
               "structural remove failed")
        begin(3)
        expect(capture("edit-pair.bmp") == base_image,
               "structural edit pair did not restore the exact image")
        expect(counters() == base_counters,
               "structural edit pair did not restore the scene counters")
        print("verify_draw_list_cache: camera/visibility/transform/destroy/"
              "entity/material/structural round-trips byte-identical")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"verify_draw_list_cache: FAIL ({len(failures)} check(s))")
        return 1
    print("verify_draw_list_cache: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
