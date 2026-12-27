#!/usr/bin/env python3
"""M24-02 / M24-05 quality gate: TAA ghosting on three motion sequences and
the layered pose against an offline weighted reference.

Three sequences, each rendered through the public C ABI on a fresh renderer:

  skinned   a skinned walker (animation_layers.glb nodes 2 / 6) crosses the
            fixed camera horizontally;
  building  the static reference cube slides across the same view;
  sway      the static prototype (instance_stress.glb node 0) scales into a
            bush and oscillates about Z like vegetation in wind.

Every sequence is rendered twice from identical inputs: the reference with
TAA off and the candidate with TAA on. The environment variable
MR_TAA_CAPTURE_HISTORY=1 keeps the TAA history across the capture so the
captured frame is the accumulated one (the default capture resets history for
byte determinism). Metrics compare the candidate against the TAA-off
reference at the same final state:

  ghost pixels   fraction of pixels with |luma(TAA) - luma(ref)| > 32/255
  ghost energy   mean of max(0, |luma(TAA) - luma(ref)| - 16/255)
  sharpness      mean gradient magnitude of the TAA frame over the reference
                 (1.0 = as crisp, lower = blurred by accumulation)

M24-05 adds the layered pose: a 0.7 walk + 0.3 run two-layer blend is compared
with the offline 0.7 * walk + 0.3 * run pixel blend of the two single-layer
renders (linear sRGB composite; the tolerance is a mean, a p99 and a bound on
the changed-pixel region).

Run with the gate's Python (needs numpy and Pillow):
    python tools/verify_taa_quality.py --driver direct3d12
"""

from __future__ import annotations

import argparse
import ctypes
import math
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
os.environ.setdefault("MR_TAA_CAPTURE_HISTORY", "1")

import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402

import abi_ctypes as t  # noqa: E402

GHOST_PIXELS_MAX = 0.035
GHOST_ENERGY_MAX = 0.010
SHARPNESS_MIN = 0.55
SHARPNESS_MAX = 1.15
MEAN_DIFF_MAX = 0.025
BLEND_MEAN_MAX = 0.005
BLEND_P99_MAX = 0.05


def load_luma(path: Path) -> np.ndarray:
    rgb = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32) / 255.0
    return 0.2126 * rgb[..., 0] + 0.7152 * rgb[..., 1] + 0.0722 * rgb[..., 2]


class Session:
    def __init__(self, lib, driver: str, width: int, height: int, out_dir: Path):
        self.lib = lib
        self.driver = driver
        self.width = width
        self.height = height
        self.out_dir = out_dir
        self.failures = 0

    def expect(self, condition: bool, text: str) -> None:
        if not condition:
            print(f"FAIL {text}")
            self.failures += 1

    def make(self, model_name: str, taa: bool):
        args = argparse.Namespace(driver=self.driver, width=self.width, height=self.height,
                                  msaa=1, scene_index=-1)
        desc = t.MrDescRetain()
        model = str(ROOT / "out/build/x64-release/bin/assets/models" / model_name).encode()
        t.fill(desc, args, str(ROOT / "out/build/x64-release/bin").encode(),
               str(ROOT / "out/build/x64-release/abi/shaders").encode(), model)
        handle = self.lib.mr_create(ctypes.byref(desc))
        self.expect(bool(handle), f"mr_create {model_name}: {t.last_error(self.lib)}")
        ok, _ = t.wait_for_scene(self.lib, handle, "taa-quality")
        self.expect(ok, f"scene {model_name} did not arrive")
        # Freeze the clip clock so only the per-frame writes move anything.
        playback_cls = next(e[2] for e in t._GROUP_TYPES_TIER_A if e[0] == "MrPlaybackParams")
        playback = playback_cls()
        playback.size = 20
        self.expect(self.lib.mr_get_playback_params(handle, ctypes.byref(playback)) == t.MR_OK,
                    "playback readback")
        playback.paused = 1
        playback.loop = 1
        playback.speed = 1.0
        self.expect(self.lib.mr_set_playback_params(handle, ctypes.byref(playback)) == t.MR_OK,
                    "playback pause")
        toggles = t._GROUP_TYPES_TIER_B[0][2]()
        toggles.size = t.MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE
        self.expect(self.lib.mr_get_pass_toggle_params(handle, ctypes.byref(toggles)) == t.MR_OK,
                    "toggle readback")
        toggles.fxaa = 0
        toggles.bloom = 0
        toggles.taa = 1 if taa else 0
        self.expect(self.lib.mr_set_pass_toggle_params(handle, ctypes.byref(toggles)) == t.MR_OK,
                    f"toggle write: {t.last_error(self.lib)}")
        if model_name == "animation_layers.glb":
            view = ((0.0, 2.0, 9.0), (0.0, 1.0, 0.0))
        else:
            view = ((0.0, 1.7, 6.0), (0.0, 0.9, 0.0))
        camera = t.MrCameraView()
        camera.size = t.MR_CAMERA_VIEW_V0_SIZE
        camera.position = view[0]
        camera.target = view[1]
        camera.up = (0.0, 1.0, 0.0)
        self.expect(self.lib.mr_set_camera_view(handle, ctypes.byref(camera)) == t.MR_OK,
                    "camera view")
        for _ in range(3):
            self.expect(self.lib.mr_begin_frame(handle, 1.0 / 60.0) == t.MR_OK, "warm frame")
        return handle

    @staticmethod
    def transform(x, y, z, sx=1.0, sy=1.0, sz=1.0, rz=0.0):
        tr = t.MrEntityTransform()
        tr.size = ctypes.sizeof(t.MrEntityTransform)
        tr.translation[0], tr.translation[1], tr.translation[2] = x, y, z
        tr.rotation[3] = math.cos(rz * 0.5)
        tr.rotation[2] = math.sin(rz * 0.5)
        tr.scale[0], tr.scale[1], tr.scale[2] = sx, sy, sz
        return tr

    def run_sequence(self, sequence: str, taa: bool) -> Path:
        if sequence == "skinned":
            handle = self.make("animation_layers.glb", taa)
            nodes = (2, 6)
        elif sequence == "building":
            handle = self.make("animation_layers.glb", taa)
            nodes = (1,)
        else:
            handle = self.make("instance_stress.glb", taa)
            nodes = (0,)
        frames = 24
        try:
            for index in range(frames):
                p = index / (frames - 1)
                if sequence == "skinned":
                    tr = self.transform(-4.2 + 8.4 * p, 0.0, 0.0, 1.3, 1.3, 1.3)
                elif sequence == "building":
                    tr = self.transform(-4.5 + 9.0 * p, 0.55, 0.0, 2.2, 1.1, 1.4)
                else:
                    rz = 0.45 * math.sin(p * 4.0 * math.pi)
                    tr = self.transform(0.0, 0.6, 0.0, 1.4, 1.0, 1.4, rz)
                for node in nodes:
                    self.expect(self.lib.mr_entity_set_transform(
                        handle, node, ctypes.byref(tr)) == t.MR_OK,
                        f"{sequence} transform node {node}: {t.last_error(self.lib)}")
                self.expect(self.lib.mr_begin_frame(handle, 1.0 / 60.0) == t.MR_OK,
                            f"{sequence} frame {index}")
            path = self.out_dir / f"ghost-{sequence}-{'taa' if taa else 'ref'}.bmp"
            self.expect(self.lib.mr_capture(handle, str(path).encode()) == t.MR_OK,
                        f"{sequence} capture: {t.last_error(self.lib)}")
            return path
        finally:
            self.lib.mr_destroy(handle)

    def ghosting(self):
        for sequence in ("skinned", "building", "sway"):
            ref = load_luma(self.run_sequence(sequence, False))
            taa = load_luma(self.run_sequence(sequence, True))
            diff = np.abs(taa - ref)
            ghost_px = float((diff > 32.0 / 255.0).mean())
            ghost_energy = float(np.maximum(0.0, diff - 16.0 / 255.0).mean())
            mean_diff = float(diff.mean())
            gy, gx = np.gradient(ref)
            ref_sharp = float(np.sqrt(gx * gx + gy * gy).mean())
            gy, gx = np.gradient(taa)
            sharp_ratio = float(np.sqrt(gx * gx + gy * gy).mean()) / ref_sharp if ref_sharp > 0 else 0.0
            print(f"taa-quality [{sequence}]: ghost_pixels {ghost_px:.5f} "
                  f"ghost_energy {ghost_energy:.5f} mean_diff {mean_diff:.5f} "
                  f"sharpness_ratio {sharp_ratio:.3f}")
            self.expect(float(ref.max()) > 0.2, f"{sequence} reference is black")
            self.expect(ghost_px <= GHOST_PIXELS_MAX,
                        f"{sequence} ghost pixels {ghost_px:.5f} > {GHOST_PIXELS_MAX}")
            self.expect(ghost_energy <= GHOST_ENERGY_MAX,
                        f"{sequence} ghost energy {ghost_energy:.5f} > {GHOST_ENERGY_MAX}")
            self.expect(mean_diff <= MEAN_DIFF_MAX,
                        f"{sequence} mean diff {mean_diff:.5f} > {MEAN_DIFF_MAX}")
            self.expect(SHARPNESS_MIN <= sharp_ratio <= SHARPNESS_MAX,
                        f"{sequence} sharpness ratio {sharp_ratio:.3f} outside "
                        f"[{SHARPNESS_MIN}, {SHARPNESS_MAX}]")

    def layer_capture(self, name: str, weights: tuple[float, float] | None) -> np.ndarray:
        handle = self.make("animation_layers.glb", False)
        try:
            count = t.query_one(self.lib, "mr_entity_count", handle)
            entity = None
            clips = []
            for candidate in range(count):
                probe = ctypes.c_uint32(0)
                if self.lib.mr_entity_clip_info(handle, candidate, 0, None,
                                                ctypes.byref(probe)) != t.MR_OK:
                    continue
                if probe.value >= 2:
                    info = (t._M24ClipInfo * probe.value)()
                    filled = ctypes.c_uint32(0)
                    if self.lib.mr_entity_clip_info(handle, candidate, probe.value, info,
                                                    ctypes.byref(filled)) == t.MR_OK:
                        clips = [info[i].clip_index for i in range(filled.value)]
                        entity = candidate
                        break
            self.expect(entity is not None, "no multi-clip entity in animation_layers.glb")
            if weights is not None and entity is not None:
                for slot, weight in enumerate(weights):
                    if weight <= 0.0:
                        continue
                    layer = t.m24_layer_params()
                    layer.layer = slot
                    layer.clip_index = clips[slot]
                    layer.flags = 1  # loop
                    layer.speed = 1.0
                    layer.weight = weight
                    self.expect(self.lib.mr_entity_clip_layer_set(
                        handle, entity, ctypes.byref(layer)) == t.MR_OK,
                        f"layer {slot} bind: {t.last_error(self.lib)}")
            for _ in range(23):
                self.expect(self.lib.mr_begin_frame(handle, 1.0 / 60.0) == t.MR_OK,
                            f"{name} frame")
            path = self.out_dir / f"blend-{name}.bmp"
            self.expect(self.lib.mr_capture(handle, str(path).encode()) == t.MR_OK,
                        f"{name} capture")
            rgb = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32) / 255.0
            return rgb
        finally:
            self.lib.mr_destroy(handle)

    def offline_reference(self):
        a = self.layer_capture("walk", (1.0, 0.0))
        b = self.layer_capture("run", (0.0, 1.0))
        ab = self.layer_capture("blend", (0.7, 0.3))
        background = self.layer_capture("bg", None)
        offline = 0.7 * a + 0.3 * b
        diff = np.abs(ab - offline)
        changed = (np.abs(a - b).max(axis=2) > 0.1).sum()
        mask = (np.abs(a - background).max(axis=2) > 0.05) | \
               (np.abs(b - background).max(axis=2) > 0.05)
        region = float(diff[mask].mean()) if mask.any() else 0.0
        print(f"taa-quality [blend]: mean {diff.mean():.5f} p99 "
              f"{np.percentile(diff, 99):.5f} changed_pixels {int(changed)} "
              f"region_mean {region:.5f}")
        self.expect(changed > 2000, "walk and run renders barely differ; blend test is empty")
        self.expect(float(diff.mean()) <= BLEND_MEAN_MAX,
                    f"blend mean diff {diff.mean():.5f} > {BLEND_MEAN_MAX}")
        self.expect(float(np.percentile(diff, 99)) <= BLEND_P99_MAX,
                    f"blend p99 diff {np.percentile(diff, 99):.5f} > {BLEND_P99_MAX}")


def main() -> int:
    parser = argparse.ArgumentParser(description="M24 TAA ghosting / layered blend quality probe")
    parser.add_argument("--driver", default="direct3d12", choices=("direct3d12", "vulkan"))
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--out", default=str(ROOT / "out/taa-quality"))
    args = parser.parse_args()

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    lib = t.bind(ROOT / "out/build/x64-release/abi/mr.dll",
                 ROOT / "out/build/x64-release/api-manifest.txt")
    session = Session(lib, args.driver, args.width, args.height, out_dir)
    session.ghosting()
    session.offline_reference()
    if session.failures:
        print(f"taa-quality: FAIL ({session.failures} problem(s))")
        return 1
    print(f"taa-quality [{args.driver}]: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
