#!/usr/bin/env python3
"""M7-00 S4 / M8-01 E1+E2+E3 ctypes arm: drive libmr's C ABI from a scripting host.

This is the "C ABI is also the script seam" criterion (docs/implementation-checklist.md,
M7-00 table 5) reduced to what a foreign host can actually observe, plus the tier A
knob round trip M8-00 table 6 asks for. ctypes is in the standard library, so the arm
needs no new dependency and no C compiler: it mirrors MrDesc, the knob groups and the
counter struct itself and passes size = ctypes.sizeof(mirror), which is exactly the
situation every FFI binding is in -- the layout is re-declared, not inherited.

Twelve arms. The first two share a process, the way they did before E1:

  1. v0 shape. A host compiled against the header before shader_dir passes sizeof
     of its own struct, 56 bytes -- two more than the 52 byte v0 span the library
     gates on, because the v0 layout already had four bytes of tail padding. So
     the boundary pair pinned here is 51 refused with the frozen sentence and the
     v0 object accepted. The accepted run hands over the sixteen bytes past its own
     span poisoned: a library that read either appended tail field would dereference
     garbage and die here, rather than quietly work on a machine that happens to
     have shaders/ next to the interpreter.
  2. Full layout. The mirror carries shader_dir, so an FFI host whose executable
     directory is its own interpreter can still load the renderer. create, N frames,
     mr_capture into a BMP, destroy. The BMP is compared against the CLI and the C
     spike host by out/m7-00-verify.sh -- that comparison is the criterion, this
     script only produces the file.
  3. Tier A round trips (--arm tier). Per group: a get, a write of the fields this
     batch names, two begin_frame calls, a second get. The undersized struct runs
     first and must be refused by the span gate without moving a knob, which the
     read-back then proves. sizeof(mirror) is pinned against the header's _V0_SIZE
     before anything loads, so a tail append or a reorder is named here rather than
     surfacing as a wrong value read back from a renderer.
  4. The read-only face and the model swap (--arm read-only, M8-01 batch E2). The
     four queries and MrSceneStats report what the renderer already holds, so this
     arm creates nothing to measure: it waits for the scene with the same bounded
     loop the C host uses, reads the ten counters twice and compares the two mirror
     images byte for byte -- a query that consumed a counter would show up there and
     nowhere else. Then it asks mr_load_model for the path the descriptor handed
     over, which is the asset-registry hit path, so the wait is deterministic.
  5. The tier B requests and the load tail (--arm tier-b, M8-01 batch E3). Five more
     groups and the string pair round trip the way the tier A nine do, but a tier B
     write is a request until a channel lands it, and the channel that is not a
     per-frame pass gate is the tail mr_load_model reaches. So this arm writes the
     requests, queues the path its own descriptor already handed over, waits for the
     swap and reads the groups back: a tail that re-derived the members from the
     startup config instead of consuming the requests would show up in that read-back
     and nowhere else. The clip-less fixture keeps the string half on the request side
     of the ABI -- mr_get_animation_selection reports what was asked, so a name the
     scene never heard of is safe as long as the swap carries the cleared request.
  6. The interop tail (--arm interop, M8-01 batch E6). MrDesc grew a second appended
     field, so the span gate now has a middle value to sit at, and the struct behind
     that field declares a span of its own. This arm pins the three mirrors and the
     two refusals under the tail -- all of it device-free, because mr_create answers
     about the descriptor before the video subsystem is touched -- and then hands a
     64 byte descriptor with a poisoned interop slot, which is what an S4 host still
     compiles to. Adopting real SDL handles is not an FFI arm at all: sample/interop/
     host.c does it in the static form, the only form where a handle means the same
     thing on both sides.
  7. The outbound half (--arm events, M8-01 batch E7). The MrEvent mirror with its
     ten offsets, the two borrowed-handle getters and the four input entries'
     convenience refusals, all on a convenience renderer. What a pushed event does
     to the camera needs real SDL handles on both sides, so that half lives in
     sample/interop/host.c --events; this arm pins the split and the frozen texts.
  8. The runtime entity face (--arm entities, M7-03). The MrEntityTransform mirror
     with its five offsets, a write that lifts minimal_cube out of the camera cull
     while the shadow fit follows it, the restore, and the ten refusals -- each
     answered with the frozen sentence and followed by a byte comparison of the
     stored baseline, because a refused write must not half-land.
  9. The editor-backend face (--arm viewport, M11-01 batch E1). The three mirrors
     (MrViewportDesc, MrViewParams, MrViewportTexture), the default present mode,
     and the refusals a convenience renderer earns: HOST presenting, every viewport
     entry outside HOST mode, and the argument guards in front of that gate. The
     part that needs a host-owned window and GPU device -- rendering, the lent
     targets, the byte-for-byte match with mr_capture -- lives in sample/interop/
     host.c --viewport for the same reason the event push does.
 10. The scene-introspection face (--arm introspect, M11-02 batch E2). The three
     mirrors (MrNodeInfo, MrPrimitiveInfo, MrMaterialInfo) with every offset
     pinned, the world generation, the counts, the fixture's ten names and nine
     material flags / parsed texture masks, a node TRS compared field for field
     with mr_entity_get_transform, and the twenty-eight refusals. The static
     showcase fixture makes the pose the frame draws the stored baseline, so the
     two read paths have to agree exactly.
 11. The writable material face (--arm material, M11-03 batch E3). The 172-byte
     MrMaterialParams mirror with its 42 floats, the read-modify-write a host has
     to do itself, the four fields that do not move because the load owns them, and
     the eight refusals. The screenshot half of the criterion -- paint the one
     material in minimal_cube and the frame must change -- is the C host's, because
     from here there is no reference BMP to compare against.
 12. The scene-editor geometry queries (--arm pick, M11-04 batch E4). Three
     lifetimes over one fixture: retain 0 answers UNAVAILABLE for the ray while the
     box still answers, the E6 span declaring 72 of 80 bytes gets the E6 answer with
     the 0xDD tail unread, and retain 1 gets the analytic centre hit, the cleared
     miss record, the capacity arithmetic and the twelve refusals. The move that
     makes the box follow a write belongs to the C host, which is the only one of
     the two that also has the entity arm.
 13. The host line list (--arm lines, M11-05 batch E5). The 32-byte record, the
     ceiling restated as a number, four refusals and one rewrite-in-place: the
     array is Python-owned, so the capture taken after every byte of it went to
     zero is the copy the contract promises rather than a claim about it. The
     byte comparison of the two captures is the gate's.

bind() declares argtypes for every exported name and compares that set against the
configured api-manifest.txt, so a symbol that reached the register without a mirror
here fails at import time rather than as a mystery AttributeError mid-run.

Nothing here validates pixels, sizes or the export table; tools/check_capi.py owns
the symbol census and the gate owns the byte comparisons.

The window stays visible: under --hidden the Vulkan path has no swapchain images and
the arms would measure a degenerate renderer (architecture section 12, item 45). The
driver is pinned explicitly to direct3d12 so a default-backend change cannot silently
move the pixel baseline.

Run from the repository root:  python tools/abi_ctypes.py --capture out/m7-00/pixel/ctypes.bmp
                        or:    python tools/abi_ctypes.py --arm tier
                        or:    python tools/abi_ctypes.py --arm tier-b
                        or:    python tools/abi_ctypes.py --arm read-only
                        or:    python tools/abi_ctypes.py --arm entities
                        or:    python tools/abi_ctypes.py --arm viewport
                        or:    python tools/abi_ctypes.py --arm introspect
                        or:    python tools/abi_ctypes.py --arm material
                        or:    python tools/abi_ctypes.py --arm pick
                        or:    python tools/abi_ctypes.py --arm lines
"""

import argparse
import ctypes
import math
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
V0_REFUSAL = "mr_create: MrDesc.size is below the v0 layout size."
INTEROP_SPAN_REFUSAL = "mr_create: MrInteropDesc.size is below the v0 layout size."
INTEROP_WINDOW_REFUSAL = "mr_create: an adopted GPU device needs the window it presents to."

# Measured from the header, restated here because a foreign host re-declares the
# layout rather than inheriting it. The v0 struct's nine fields span 52 bytes,
# but its sizeof is 56: the four padding bytes before the tail are part of the
# v0 object, so a v0 host reports 56 and the library's gate sits at 52.
#
# Three generations have been appended since: S4's shader_dir ends its span at
# 64, E6's interop pointer at 72 and E4's retain_geometry uint32 at 76. Each of
# the four mirrors below is a real host of its own generation, which is why all
# four stay in the file: an arm that only ever used the newest mirror would never
# exercise the rule that the library reads no field past the span it was handed.
# E4 is also the first generation whose span is shorter than its own struct --
# the uint32 tail leaves the four alignment bytes the two pointers already
# needed, so sizeof is 80 where the published span stops at 76.
MR_DESC_V0_SIZE = 52
MR_DESC_V0_SIZEOF = 56
MR_DESC_SHADER_DIR_SIZE = 64
MR_DESC_INTEROP_SIZE = 72
MR_DESC_LATEST_SIZE = 76
MR_DESC_LATEST_SIZEOF = 80
SHADER_DIR_OFFSET = 56
INTEROP_OFFSET = 64
RETAIN_GEOMETRY_OFFSET = 72

# The interop tail's own size-first layout: a uint32, four bytes of padding, and
# two void* that name no SDL type across the boundary. v0 is the whole struct
# today; a later append gets its own span here, exactly as MrDesc's did.
MR_INTEROP_V0_SIZE = 24

# The ten fields of the current layout, in order. The v0 mirror stops before the
# tail, so the two classes disagree by exactly the eight bytes S4 appended.
_BASE_FIELDS = [
    ("size", ctypes.c_uint32),
    ("model_path", ctypes.c_char_p),
    ("asset_root", ctypes.c_char_p),
    ("driver", ctypes.c_char_p),
    ("width", ctypes.c_uint32),
    ("height", ctypes.c_uint32),
    ("msaa", ctypes.c_uint32),
    ("scene_index", ctypes.c_int32),
    ("hidden", ctypes.c_uint32),
]


class MrDescV0(ctypes.Structure):
    _fields_ = _BASE_FIELDS


class MrInteropDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("sdl_window", ctypes.c_void_p),
        ("sdl_gpu_device", ctypes.c_void_p),
    ]


class MrDescFull(ctypes.Structure):
    _fields_ = _BASE_FIELDS + [("shader_dir", ctypes.c_char_p)]


class MrDescInterop(ctypes.Structure):
    _fields_ = _BASE_FIELDS + [
        ("shader_dir", ctypes.c_char_p),
        ("interop", ctypes.c_void_p),
    ]


# The fourth generation: E4's uint32 tail. sizeof is 80 and not 76, because the
# two pointers above it make the struct 8-byte aligned; the mirror spells the
# padding out so ctypes lands retain_geometry on the header's offset 72.
class MrDescRetain(ctypes.Structure):
    _fields_ = _BASE_FIELDS + [
        ("shader_dir", ctypes.c_char_p),
        ("interop", ctypes.c_void_p),
        ("retain_geometry", ctypes.c_uint32),
    ]


# The nine tier A groups (M8-01 E1), re-declared rather than inherited, exactly
# as MrDesc is here. The spans are the header's _V0_SIZE values restated as
# numbers: every field is four bytes, so each sizeof must equal its span. A field
# appended to the tail or a reorder moves one of these and this arm says so, which
# is the only way an FFI host learns the layout changed without compiling anything.
#
# Each entry carries the values to write and the subset the read-back has to
# match. An empty subset means "assert every field written"; it is only spelled
# out where the library is allowed to decline, which is the clip-less scene case:
# pause, loop and seek are no-ops without a clip, so requiring them would make
# this arm depend on which model happens to be loaded.
_GROUPS = [
    (
        "MrPostParams",
        16,
        [
            ("size", ctypes.c_uint32),
            ("exposure", ctypes.c_float),
            ("bloom_threshold", ctypes.c_float),
            ("bloom_intensity", ctypes.c_float),
        ],
        {"exposure": 1.25, "bloom_threshold": 0.75, "bloom_intensity": 0.2},
        "post",
        (),
    ),
    (
        "MrShadowParams",
        28,
        [
            ("size", ctypes.c_uint32),
            ("shadows", ctypes.c_uint32),
            ("shadow_debug", ctypes.c_uint32),
            ("shadow_map_debug", ctypes.c_uint32),
            ("bias", ctypes.c_float),
            ("normal_offset_texels", ctypes.c_float),
            ("pcf_radius", ctypes.c_float),
            # M21-00 appended the cascade tail beyond the V0 span; the mirror
            # carries all 40 bytes so the round trip exercises the tail too.
            ("cascade_lambda", ctypes.c_float),
            ("cascade_max_distance", ctypes.c_float),
            ("cascade_blend", ctypes.c_float),
        ],
        {
            "shadows": 0,
            "shadow_debug": 0,
            "shadow_map_debug": 0,
            "bias": 0.002,
            "normal_offset_texels": 3.0,
            "pcf_radius": 2.0,
            "cascade_lambda": 0.75,
            "cascade_max_distance": 60.0,
            "cascade_blend": 0.2,
        },
        "shadow",
        (),
    ),
    (
        "MrAoParams",
        12,
        [("size", ctypes.c_uint32), ("intensity", ctypes.c_float), ("radius", ctypes.c_float)],
        {"intensity": 0.5, "radius": 0.75},
        "ao",
        (),
    ),
    (
        "MrLodParams",
        12,
        [
            ("size", ctypes.c_uint32),
            ("enabled", ctypes.c_uint32),
            ("max_level", ctypes.c_int32),
        ],
        {"enabled": 0, "max_level": 1},
        "lod",
        (),
    ),
    (
        "MrPlaybackParams",
        20,
        [
            ("size", ctypes.c_uint32),
            ("paused", ctypes.c_uint32),
            ("loop", ctypes.c_uint32),
            ("time", ctypes.c_float),
            ("speed", ctypes.c_float),
        ],
        {"paused": 1, "loop": 0, "time": 0.25, "speed": 2.0},
        "playback",
        ("speed",),
    ),
    (
        "MrCameraParams",
        8,
        [("size", ctypes.c_uint32), ("mode", ctypes.c_uint32)],
        {"mode": 1},
        "camera",
        (),
    ),
    (
        "MrDiagnosticsParams",
        8,
        [("size", ctypes.c_uint32), ("pass_timings", ctypes.c_uint32)],
        {"pass_timings": 1},
        "diagnostics",
        (),
    ),
    (
        "MrBatchingParams",
        8,
        [("size", ctypes.c_uint32), ("instancing", ctypes.c_uint32)],
        {"instancing": 0},
        "batching",
        (),
    ),
    (
        "MrLoadTuningParams",
        12,
        [
            ("size", ctypes.c_uint32),
            ("budget_kib", ctypes.c_uint32),
            ("time_slice_ms", ctypes.c_uint32),
        ],
        {"budget_kib": 1024, "time_slice_ms": 8},
        "load_tuning",
        (),
    ),
]

# The five tier B groups (M8-01 batch E3), restated the same way. The spans are the
# header's _V0_SIZE values again, and every field is four bytes, so a mirror whose
# sizeof differs from its span is a layout the host read wrong -- which is the only
# thing an FFI binding can check before it calls anything.
#
# The values are the ones the shipped defaults are not, so the read-back discriminates
# and the load tail that follows has a request to consume rather than a no-op: bloom,
# fxaa, oit, transmission, skinning, morph and ibl are all on at create, the shadow
# map is 2048, the light scale is 1.0, the debug view is none and both overlay lines
# are off. required is empty for all five because every getter in this group reports
# the request as written -- nothing here is allowed to decline, so unlike playback
# there is no field whose landing depends on the model loaded.
_GROUPS_TIER_B = [
    (
        "MrPassToggleParams",
        20,
        [
            ("size", ctypes.c_uint32),
            ("bloom", ctypes.c_uint32),
            ("fxaa", ctypes.c_uint32),
            ("oit", ctypes.c_uint32),
            ("transmission", ctypes.c_uint32),
            # M16-05 appended taa beyond the V0 span, M25 appended
            # occlusion_culling: the mirror carries the full struct
            # (sizeof 28 > span 20) and both writes stay 0 -- taa=1 needs
            # MrDesc.msaa == 1 (M16-05's arm) and occlusion_culling is the
            # M25 instances arm's territory.
            ("taa", ctypes.c_uint32),
            ("occlusion_culling", ctypes.c_uint32),
            # M25-03 appended occlusion_culling_cpu: explicit opt-in CPU coarse
            # fallback (sizeof 32 > span 20), 0 means the legacy behaviour.
            ("occlusion_culling_cpu", ctypes.c_uint32),
        ],
        {"bloom": 0, "fxaa": 0, "oit": 0, "transmission": 0, "taa": 0,
         "occlusion_culling": 0, "occlusion_culling_cpu": 0},
        "pass_toggle",
        (),
    ),
    (
        "MrSceneResourceParams",
        20,
        [
            ("size", ctypes.c_uint32),
            ("skinning", ctypes.c_uint32),
            ("morph", ctypes.c_uint32),
            ("ibl", ctypes.c_uint32),
            ("shadow_map_size", ctypes.c_int32),
            # M21-00 appended the cascade count beyond the V0 span.
            ("shadow_cascades", ctypes.c_uint32),
        ],
        {"skinning": 0, "morph": 0, "ibl": 0, "shadow_map_size": 1024, "shadow_cascades": 3},
        "scene_resource",
        (),
    ),
    (
        "MrAnimationParams",
        8,
        [("size", ctypes.c_uint32), ("enabled", ctypes.c_uint32)],
        {"enabled": 0},
        "animation",
        (),
    ),
    (
        "MrOverlayParams",
        16,
        [
            ("size", ctypes.c_uint32),
            ("lod_debug", ctypes.c_uint32),
            ("debug_view", ctypes.c_uint32),
            ("shadow_frustum_debug", ctypes.c_uint32),
        ],
        {"lod_debug": 1, "debug_view": 3, "shadow_frustum_debug": 1},
        "overlay",
        (),
    ),
    (
        "MrLightTuningParams",
        8,
        [("size", ctypes.c_uint32), ("scale", ctypes.c_float)],
        {"scale": 0.5},
        "light_tuning",
        (),
    ),
]

# The one tier C group (M8-01 batch E4). Six four-byte fields, so the mirror is 24 bytes
# and the header's _V0_SIZE -- the span up to and including gltf_lights -- is the same
# number; a mirror that disagrees read the wrong layout.
#
# changes is empty where the other two tables name values, because nothing here is a
# literal a scripting host may copy. Four of the fields ask for stages and pipelines the
# create path did not build, so the value that discriminates is the opposite of the one
# mr_get_pipeline_params just reported, and the fifth is not a request at all: it is the
# count the support probe chose and the pipelines already bake. run_tier_c_arm derives
# both, and the load window the setter demands is why no tier A round_trip shape fits.
_GROUPS_TIER_C = [
    (
        "MrPipelineParams",
        24,
        [
            ("size", ctypes.c_uint32),
            ("msaa", ctypes.c_uint32),
            ("screen_ao", ctypes.c_uint32),
            ("material_tier", ctypes.c_uint32),
            ("forward_plus", ctypes.c_uint32),
            ("gltf_lights", ctypes.c_uint32),
        ],
        {},
        "pipeline",
        (),
    ),
]

# The fixed-step group (M9-01), a fourth list for the same reason the other two
# exist: the tick arm drives it and the tier A tally keeps counting tier A. Its
# mirror is the 24-byte record above, and the arm owns the round trip because a
# generic one cannot express the range refusals or the accumulator.
_GROUPS_TICKS = [
    (
        "MrTickParams",
        24,
        [
            ("size", ctypes.c_uint32),
            ("fixed_dt_seconds", ctypes.c_float),
            ("max_ticks_per_frame", ctypes.c_uint32),
            ("reserved", ctypes.c_uint32),
            ("seed", ctypes.c_uint64),
        ],
        {},
        "tick",
        (),
    ),
]


# The class name and the entry-point stem are written out rather than derived: a
# scripting host that guessed "MrLoadTuningParams" into "loadtuning" would bind a
# name that does not exist, and the arm is here to catch exactly that class of
# mistake.
def _mirrors(entries):
    return [
        (
            name,
            span,
            type(name, (ctypes.Structure,), {"_fields_": fields}),
            changes,
            f"mr_set_{stem}_params",
            f"mr_get_{stem}_params",
            required,
        )
        for name, span, fields, changes, stem, required in entries
    ]


# Three lists because three arms read them, and the tier A tally line out/m8-01-verify.sh
# pins counts its own list. _GROUP_TYPES is the union and exists for bind() alone: the
# register census is the one place the batches have to agree.
_GROUP_TYPES_TIER_A = _mirrors(_GROUPS)
_GROUP_TYPES_TIER_B = _mirrors(_GROUPS_TIER_B)
_GROUP_TYPES_TIER_C = _mirrors(_GROUPS_TIER_C)
_GROUP_TYPES_TICKS = _mirrors(_GROUPS_TICKS)
_GROUP_TYPES = (
    _GROUP_TYPES_TIER_A + _GROUP_TYPES_TIER_B + _GROUP_TYPES_TIER_C + _GROUP_TYPES_TICKS
)

# M23: four new PODs appended to the published ABI. Every offset is restated as a
# number because an FFI host cannot read C's offsetof; --arm fog-particles checks
# all of them before the first renderer exists.
MR_FOG_PARAMS_V0_SIZE = 44
MR_WEATHER_PARAMS_V0_SIZE = 28
MR_PARTICLE_EMITTER_DESC_V0_SIZE = 144
MR_PARTICLE_STATS_V0_SIZE = 24
MR_PARTICLE_MAX_PER_EMITTER = 16384
MR_PARTICLE_MAX_TOTAL = 65536
MR_PARTICLE_MAX_EMITTERS = 64
MR_FOG_MODE_OFF = 0
MR_FOG_MODE_EXP = 1
MR_FOG_MODE_EXP2 = 2
MR_FOG_MODE_HEIGHT = 3
MR_PARTICLE_FLAG_ADDITIVE = 1 << 0
MR_PARTICLE_FLAG_LIT = 1 << 1
MR_PARTICLE_FLAG_STRETCH = 1 << 2
MR_PARTICLE_FLAG_SOFT = 1 << 3
MR_PARTICLE_FLAG_DISABLED = 1 << 4


class MrFogParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("mode", ctypes.c_uint32),
        ("density", ctypes.c_float),
        ("height_falloff", ctypes.c_float),
        ("base_height", ctypes.c_float),
        ("start_distance", ctypes.c_float),
        ("max_opacity", ctypes.c_float),
        ("color", ctypes.c_float * 3),
        ("sun_scatter", ctypes.c_float),
    ]


class MrWeatherParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("wind_x", ctypes.c_float),
        ("wind_z", ctypes.c_float),
        ("wetness", ctypes.c_float),
        ("snow_cover", ctypes.c_float),
        ("rain", ctypes.c_float),
        ("snow", ctypes.c_float),
    ]


class MrParticleEmitterDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("max_particles", ctypes.c_uint32),
        ("atlas_columns", ctypes.c_uint32),
        ("atlas_rows", ctypes.c_uint32),
        ("position", ctypes.c_float * 3),
        ("direction", ctypes.c_float * 3),
        ("spread", ctypes.c_float),
        ("rate", ctypes.c_float),
        ("lifetime_min", ctypes.c_float),
        ("lifetime_max", ctypes.c_float),
        ("size_start", ctypes.c_float),
        ("size_end", ctypes.c_float),
        ("velocity_min", ctypes.c_float),
        ("velocity_max", ctypes.c_float),
        ("gravity", ctypes.c_float * 3),
        ("drag", ctypes.c_float),
        ("rotation_min", ctypes.c_float),
        ("rotation_max", ctypes.c_float),
        ("color_start", ctypes.c_float * 4),
        ("color_end", ctypes.c_float * 4),
        ("reserved", ctypes.c_uint32),
        ("texture_path", ctypes.c_char_p),
    ]


class MrParticleStats(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("emitters", ctypes.c_uint32),
        ("active_particles", ctypes.c_uint32),
        ("max_particles", ctypes.c_uint32),
        ("dropped_spawns", ctypes.c_uint64),
    ]


MR_SKY_PARAMS_V0_SIZE = 68
MR_SKY_STATUS_V0_SIZE = 20
MR_SKY_MODE_LEGACY = 0
MR_SKY_MODE_RUNTIME = 1
MR_SKY_BAKE_QUICK = 0
MR_SKY_BAKE_FULL = 1


class MrSkyParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("mode", ctypes.c_uint32),
        ("sun_direction", ctypes.c_float * 3),
        ("sun_color", ctypes.c_float * 3),
        ("zenith_color", ctypes.c_float * 3),
        ("horizon_color", ctypes.c_float * 3),
        ("ground_color", ctypes.c_float * 3),
    ]


class MrSkyStatus(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("pending", ctypes.c_uint32),
        ("generation", ctypes.c_uint32),
        ("baked_generation", ctypes.c_uint32),
        ("last_bake_ms", ctypes.c_float),
    ]


def m26_sky_params() -> MrSkyParams:
    value = MrSkyParams()
    value.size = MR_SKY_PARAMS_V0_SIZE
    value.mode = MR_SKY_MODE_LEGACY
    value.sun_direction[0], value.sun_direction[1], value.sun_direction[2] = 0.0, 1.0, 0.0
    value.sun_color[0] = value.sun_color[1] = value.sun_color[2] = 1.0
    value.zenith_color[0], value.zenith_color[1], value.zenith_color[2] = 0.05, 0.12, 0.35
    value.horizon_color[0], value.horizon_color[1], value.horizon_color[2] = 0.55, 0.68, 0.85
    value.ground_color[0], value.ground_color[1], value.ground_color[2] = 0.10, 0.09, 0.08
    return value


def m26_sky_status() -> MrSkyStatus:
    value = MrSkyStatus()
    value.size = MR_SKY_STATUS_V0_SIZE
    return value


MR_WATER_MAX_BODIES = 8
MR_WATER_MAX_WAVE_HEIGHT = 4.0
MR_WATER_MAX_FLOW = 50.0
MR_WATER_MAX_ABSORPTION = 20.0
MR_WATER_FLAG_WAVES = 1
MR_WATER_FLAG_FLOW = 1 << 1
MR_WATER_FLAG_FOAM = 1 << 2
MR_WATER_FLAG_REFRACTION = 1 << 3
MR_WATER_FLAG_REFLECTION = 1 << 4
MR_WATER_FLAG_RECEIVE_SHADOWS = 1 << 5
MR_WATER_DESC_V0_SIZE = 100
MR_WATER_PARAMS_V0_SIZE = 36
MR_WATER_SAMPLE_V0_SIZE = 28


class MrWaterDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("min_x", ctypes.c_float),
        ("min_z", ctypes.c_float),
        ("max_x", ctypes.c_float),
        ("max_z", ctypes.c_float),
        ("level", ctypes.c_float),
        ("bed_height", ctypes.c_float),
        ("flow_x", ctypes.c_float),
        ("flow_z", ctypes.c_float),
        ("wave_height", ctypes.c_float),
        ("wave_length", ctypes.c_float),
        ("wave_speed", ctypes.c_float),
        ("shallow_color", ctypes.c_float * 3),
        ("deep_color", ctypes.c_float * 3),
        ("absorption", ctypes.c_float),
        ("roughness", ctypes.c_float),
        ("refraction", ctypes.c_float),
        ("foam_width", ctypes.c_float),
        ("foam_intensity", ctypes.c_float),
        ("reserved", ctypes.c_uint32),
    ]


class MrWaterParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("visible", ctypes.c_uint32),
        ("level", ctypes.c_float),
        ("flow_x", ctypes.c_float),
        ("flow_z", ctypes.c_float),
        ("wave_height", ctypes.c_float),
        ("wave_speed", ctypes.c_float),
        ("foam_intensity", ctypes.c_float),
        ("roughness", ctypes.c_float),
    ]


class MrWaterSample(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("inside", ctypes.c_uint32),
        ("surface_y", ctypes.c_float),
        ("depth", ctypes.c_float),
        ("normal", ctypes.c_float * 3),
    ]


# M24: TAA resolve parameters, animation layer / clip event PODs.
MR_TAA_PARAMS_V0_SIZE = 12
MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE = 28
MR_CLIP_EVENT_DESC_V0_SIZE = 16
MR_CLIP_EVENT_TRIGGER_V0_SIZE = 20
MR_ENTITY_CLIP_MAX_LAYERS = 4
MR_CLIP_EVENT_MAX_PER_CLIP = 64
MR_CLIP_EVENT_MAX_TOTAL = 1024
MR_ENTITY_CLIP_EVENT_QUEUE = 64
MR_ENTITY_CLIP_LAYER_ALL = 0xFFFFFFFF
MR_ENTITY_CLIP_LAYER_FLAG_LOOP = 1 << 0
MR_ENTITY_CLIP_LAYER_FLAG_PAUSED = 1 << 1
MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE = 1 << 2

# M25: instance group descriptor, array element and frozen ceilings.
MR_INSTANCE_GROUP_DESC_V0_SIZE = 16
MR_INSTANCE_TRANSFORM_STRIDE = 56
MR_INSTANCE_GROUP_MAX_INSTANCES = 65536
MR_INSTANCE_GROUP_MAX_GROUPS = 64
MR_INSTANCE_GROUP_TOTAL_MAX = 262144
MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE = 28
MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE = 32


class MrTaaParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("history_weight", ctypes.c_float),
        ("sharpening", ctypes.c_float),
    ]


class MrEntityClipLayerParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("layer", ctypes.c_uint32),
        ("clip_index", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("time", ctypes.c_float),
        ("speed", ctypes.c_float),
        ("weight", ctypes.c_float),
    ]


class MrClipEventDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("clip_index", ctypes.c_uint32),
        ("event_id", ctypes.c_uint32),
        ("time_seconds", ctypes.c_float),
    ]


class MrClipEventTrigger(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("clip_index", ctypes.c_uint32),
        ("event_id", ctypes.c_uint32),
        ("layer", ctypes.c_uint32),
        ("clip_time", ctypes.c_float),
    ]


class MrInstanceGroupDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("prototype_entity", ctypes.c_uint32),
        ("max_instances", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
    ]


class MrInstanceTransform(ctypes.Structure):
    _fields_ = [
        ("translation", ctypes.c_float * 3),
        ("rotation", ctypes.c_float * 4),
        ("scale", ctypes.c_float * 3),
        ("color", ctypes.c_float * 4),
    ]


def m24_taa_params() -> MrTaaParams:
    value = MrTaaParams()
    value.size = MR_TAA_PARAMS_V0_SIZE
    value.history_weight = 0.9
    value.sharpening = 0.0
    return value


def m24_layer_params() -> MrEntityClipLayerParams:
    value = MrEntityClipLayerParams()
    value.size = MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE
    value.flags = MR_ENTITY_CLIP_LAYER_FLAG_LOOP
    value.speed = 1.0
    value.weight = 1.0
    return value


def m24_event_desc() -> MrClipEventDesc:
    value = MrClipEventDesc()
    value.size = MR_CLIP_EVENT_DESC_V0_SIZE
    return value


def m24_event_trigger() -> MrClipEventTrigger:
    value = MrClipEventTrigger()
    value.size = MR_CLIP_EVENT_TRIGGER_V0_SIZE
    return value


def m25_group_desc() -> MrInstanceGroupDesc:
    value = MrInstanceGroupDesc()
    value.size = MR_INSTANCE_GROUP_DESC_V0_SIZE
    return value


def m25_transform(x: float, y: float, z: float) -> MrInstanceTransform:
    value = MrInstanceTransform()
    value.translation[0], value.translation[1], value.translation[2] = x, y, z
    value.rotation[3] = 1.0
    value.scale[0] = value.scale[1] = value.scale[2] = 1.0
    value.color[0] = value.color[1] = value.color[2] = value.color[3] = 1.0
    return value


def m27_water_desc() -> MrWaterDesc:
    value = MrWaterDesc()
    value.size = MR_WATER_DESC_V0_SIZE
    value.flags = (MR_WATER_FLAG_WAVES | MR_WATER_FLAG_FLOW | MR_WATER_FLAG_FOAM |
                   MR_WATER_FLAG_REFRACTION | MR_WATER_FLAG_REFLECTION |
                   MR_WATER_FLAG_RECEIVE_SHADOWS)
    value.min_x, value.min_z, value.max_x, value.max_z = -20.0, -20.0, 20.0, 20.0
    value.level, value.bed_height = 0.0, -3.0
    value.flow_x, value.flow_z = 0.0, 1.0
    value.wave_height, value.wave_length, value.wave_speed = 0.25, 8.0, 2.0
    value.shallow_color[0], value.shallow_color[1], value.shallow_color[2] = 0.18, 0.55, 0.48
    value.deep_color[0], value.deep_color[1], value.deep_color[2] = 0.01, 0.09, 0.19
    value.absorption, value.roughness, value.refraction = 0.35, 0.12, 0.35
    value.foam_width, value.foam_intensity = 1.2, 0.6
    return value


def m27_water_params() -> MrWaterParams:
    value = MrWaterParams()
    value.size = MR_WATER_PARAMS_V0_SIZE
    value.visible = 1
    value.level, value.flow_x, value.flow_z = 0.0, 0.0, 1.0
    value.wave_height, value.wave_speed = 0.25, 2.0
    value.foam_intensity, value.roughness = 0.6, 0.12
    return value


def m27_water_sample() -> MrWaterSample:
    value = MrWaterSample()
    value.size = MR_WATER_SAMPLE_V0_SIZE
    return value


def m23_fog_params() -> MrFogParams:
    value = MrFogParams()
    value.size = MR_FOG_PARAMS_V0_SIZE
    return value


def m23_weather_params() -> MrWeatherParams:
    value = MrWeatherParams()
    value.size = MR_WEATHER_PARAMS_V0_SIZE
    return value


def m23_emitter_desc(texture_path: bytes) -> MrParticleEmitterDesc:
    value = MrParticleEmitterDesc()
    value.size = MR_PARTICLE_EMITTER_DESC_V0_SIZE
    value.max_particles = 64
    value.atlas_columns = 1
    value.atlas_rows = 1
    value.direction[1] = 1.0
    value.lifetime_min = 1.0
    value.lifetime_max = 2.0
    value.color_start[0] = 1.0
    value.color_start[1] = 1.0
    value.color_start[2] = 1.0
    value.color_start[3] = 1.0
    value.color_end[0] = 1.0
    value.color_end[1] = 1.0
    value.color_end[2] = 1.0
    value.color_end[3] = 1.0
    value.texture_path = texture_path
    return value


# The span gate's own sentence, pinned the way the create arm pins its v0 text.
GROUP_REFUSAL = "{entry}: struct size is below the v0 layout size."

# The read-only layout (M8-01 batch E2). It is the one published struct a host
# never fills in: mr_scene_stats writes it and nothing reads it, so the size field
# is the host's own and must come back unchanged. Eleven four-byte fields, so
# sizeof and the header span are again the same number.
MR_SCENE_STATS_SIZE = 44
_SCENE_STATS_FIELDS = [
    ("size", ctypes.c_uint32),
    ("draw_calls", ctypes.c_uint32),
    ("shadow_draw_calls", ctypes.c_uint32),
    ("instances", ctypes.c_uint32),
    ("shadow_instances", ctypes.c_uint32),
    ("batches", ctypes.c_uint32),
    ("culled_primitives", ctypes.c_uint32),
    ("visible_primitives", ctypes.c_uint32),
    ("shadow_casters", ctypes.c_uint32),
    ("frame_skipped", ctypes.c_uint32),
    ("retired_target_groups", ctypes.c_uint32),
]


class MrSceneStats(ctypes.Structure):
    _fields_ = _SCENE_STATS_FIELDS


# The event POD of M8-01 batch E7, re-declared the way the descriptors are: flat,
# four uint32 words and six floats, 40 bytes. Nothing is padded, so the span ended
# by wheel_y equals the struct; the offsets are asserted by --arm events before
# any call, which is how an FFI host notices a moved field without compiling.
MR_EVENT_V0_SIZE = 40
_EVENT_FIELDS = [
    ("size", ctypes.c_uint32),
    ("type", ctypes.c_uint32),
    ("key", ctypes.c_uint32),
    ("button", ctypes.c_uint32),
    ("x", ctypes.c_float),
    ("y", ctypes.c_float),
    ("xrel", ctypes.c_float),
    ("yrel", ctypes.c_float),
    ("wheel_x", ctypes.c_float),
    ("wheel_y", ctypes.c_float),
]


class MrEvent(ctypes.Structure):
    _fields_ = _EVENT_FIELDS


# The runtime entity POD of M7-03, re-declared the way every other layout is:
# two uint32 words then three float vectors, 48 bytes with no padding. The
# offsets the --arm entities run asserts before a renderer exists are the same
# numbers a host written in another language has to reproduce.
MR_ENTITY_TRANSFORM_V0_SIZE = 48
_ENTITY_TRANSFORM_FIELDS = [
    ("size", ctypes.c_uint32),
    ("has_matrix", ctypes.c_uint32),
    ("translation", ctypes.c_float * 3),
    ("rotation", ctypes.c_float * 4),
    ("scale", ctypes.c_float * 3),
]


class MrEntityTransform(ctypes.Structure):
    _fields_ = _ENTITY_TRANSFORM_FIELDS


# The editor-backend layouts of M11-01 batch E1, re-declared the way every other
# struct is. The two inputs are size-first and the output is too; the spans are the
# header's _V0_SIZE values restated as numbers. --arm viewport asserts every offset
# before any renderer exists.
MR_VIEWPORT_DESC_V0_SIZE = 12
MR_VIEW_PARAMS_V0_SIZE = 60
MR_VIEWPORT_TEXTURE_V0_SIZE = 24

# The two published enum orders, because a foreign host writes numbers: the mode
# the host can choose, the projection MrViewParams carries, and the format each
# borrowed target reports.
MR_PRESENT_LIBRARY = 0
MR_PRESENT_HOST = 1
MR_PROJECTION_PERSPECTIVE = 0
MR_PROJECTION_ORTHOGRAPHIC = 1
MR_VIEWPORT_FORMAT_RGBA8_UNORM = 0
MR_VIEWPORT_FORMAT_D32_FLOAT = 1


class MrViewportDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("width", ctypes.c_uint32),
        ("height", ctypes.c_uint32),
    ]


class MrViewParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("projection", ctypes.c_uint32),
        ("fov_y_radians", ctypes.c_float),
        ("near_plane", ctypes.c_float),
        ("far_plane", ctypes.c_float),
        ("ortho_height", ctypes.c_float),
        ("position", ctypes.c_float * 3),
        ("target", ctypes.c_float * 3),
        ("up", ctypes.c_float * 3),
    ]


class MrViewportTexture(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("format", ctypes.c_uint32),
        ("width", ctypes.c_uint32),
        ("height", ctypes.c_uint32),
        ("texture", ctypes.c_void_p),
    ]


# The scene-introspection layouts of M11-02 batch E2, re-declared the way every
# other struct is. MrNodeInfo and MrMaterialInfo have no padding, so the span and
# sizeof agree; MrPrimitiveInfo carries a 64-bit id that forces 8-byte alignment,
# so its published span ends at 60 while sizeof rounds to 64 -- the tail four
# bytes are never read or written, and the span constant is what a foreign host
# declares in the size field.
MR_NODE_INFO_V0_SIZE = 152
MR_PRIMITIVE_INFO_V0_SIZE = 60
MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE = 1 << 2
MR_MATERIAL_INFO_V0_SIZE = 184
MR_MATERIAL_PARAMS_V0_SIZE = 172
MR_ENTITY_ID_NONE = (1 << 64) - 1
# The slot form of the same statement, and what a ray miss answers with.
MR_ENTITY_INDEX_NONE = (1 << 32) - 1

# MrMaterialInfo.alpha_mode restates the internal AlphaMode order.
MR_ALPHA_MODE_OPAQUE = 0
MR_ALPHA_MODE_MASK = 1
MR_ALPHA_MODE_BLEND = 2


class MrNodeInfo(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("id", ctypes.c_uint64),
        ("parent", ctypes.c_uint64),
        ("translation", ctypes.c_float * 3),
        ("rotation", ctypes.c_float * 4),
        ("scale", ctypes.c_float * 3),
        ("world_matrix", ctypes.c_float * 16),
        ("world_aabb_min", ctypes.c_float * 3),
        ("world_aabb_max", ctypes.c_float * 3),
    ]


class MrPrimitiveInfo(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("node_id", ctypes.c_uint64),
        ("node_index", ctypes.c_uint32),
        ("material", ctypes.c_uint32),
        ("first_index", ctypes.c_uint32),
        ("index_count", ctypes.c_uint32),
        ("vertex_count", ctypes.c_uint32),
        ("world_aabb_min", ctypes.c_float * 3),
        ("world_aabb_max", ctypes.c_float * 3),
    ]


class MrMaterialInfo(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("alpha_mode", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("texture_mask", ctypes.c_uint32),
        ("base_color_factor", ctypes.c_float * 4),
        ("emissive_factor", ctypes.c_float * 3),
        ("emissive_strength", ctypes.c_float),
        ("metallic_factor", ctypes.c_float),
        ("roughness_factor", ctypes.c_float),
        ("alpha_cutoff", ctypes.c_float),
        ("normal_scale", ctypes.c_float),
        ("occlusion_strength", ctypes.c_float),
        ("ior", ctypes.c_float),
        ("specular_factor", ctypes.c_float),
        ("specular_color_factor", ctypes.c_float * 3),
        ("clearcoat_factor", ctypes.c_float),
        ("clearcoat_roughness_factor", ctypes.c_float),
        ("clearcoat_normal_scale", ctypes.c_float),
        ("sheen_color_factor", ctypes.c_float * 3),
        ("sheen_roughness_factor", ctypes.c_float),
        ("anisotropy_strength", ctypes.c_float),
        ("anisotropy_rotation", ctypes.c_float),
        ("iridescence_factor", ctypes.c_float),
        ("iridescence_ior", ctypes.c_float),
        ("iridescence_thickness_minimum", ctypes.c_float),
        ("iridescence_thickness_maximum", ctypes.c_float),
        ("transmission_factor", ctypes.c_float),
        ("thickness_factor", ctypes.c_float),
        ("attenuation_distance", ctypes.c_float),
        ("attenuation_color", ctypes.c_float * 3),
        ("diffuse_transmission_factor", ctypes.c_float),
        ("diffuse_transmission_color_factor", ctypes.c_float * 3),
        ("dispersion", ctypes.c_float),
    ]


# The writable factor record of M11-03 batch E3: MrMaterialInfo's factors with
# the four header words removed, so every offset is the info layout's minus 16.
class MrMaterialParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("base_color_factor", ctypes.c_float * 4),
        ("emissive_factor", ctypes.c_float * 3),
        ("emissive_strength", ctypes.c_float),
        ("metallic_factor", ctypes.c_float),
        ("roughness_factor", ctypes.c_float),
        ("alpha_cutoff", ctypes.c_float),
        ("normal_scale", ctypes.c_float),
        ("occlusion_strength", ctypes.c_float),
        ("ior", ctypes.c_float),
        ("specular_factor", ctypes.c_float),
        ("specular_color_factor", ctypes.c_float * 3),
        ("clearcoat_factor", ctypes.c_float),
        ("clearcoat_roughness_factor", ctypes.c_float),
        ("clearcoat_normal_scale", ctypes.c_float),
        ("sheen_color_factor", ctypes.c_float * 3),
        ("sheen_roughness_factor", ctypes.c_float),
        ("anisotropy_strength", ctypes.c_float),
        ("anisotropy_rotation", ctypes.c_float),
        ("iridescence_factor", ctypes.c_float),
        ("iridescence_ior", ctypes.c_float),
        ("iridescence_thickness_minimum", ctypes.c_float),
        ("iridescence_thickness_maximum", ctypes.c_float),
        ("transmission_factor", ctypes.c_float),
        ("thickness_factor", ctypes.c_float),
        ("attenuation_distance", ctypes.c_float),
        ("attenuation_color", ctypes.c_float * 3),
        ("diffuse_transmission_factor", ctypes.c_float),
        ("diffuse_transmission_color_factor", ctypes.c_float * 3),
        ("dispersion", ctypes.c_float),
    ]


# The picking records of M11-04 batch E4. The spans are the header's _V0_SIZE
# values restated as numbers, and the four mirrors below re-declare them the way
# every FFI binding has to. MrRayHit is 8-byte aligned by its MrEntityId, so its
# span is its sizeof even though every other field is four bytes wide;
# MrEntityList carries the pointer at the host's own array, which is why its 24
# bytes include the four the two uint32 counters leave behind.
MR_RAY_V0_SIZE = 28
MR_RAY_HIT_V0_SIZE = 72
MR_BOX_V0_SIZE = 28
MR_ENTITY_LIST_V0_SIZE = 24


class MrRay(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("origin", ctypes.c_float * 3),
        ("direction", ctypes.c_float * 3),
    ]


class MrRayHit(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("hit", ctypes.c_uint32),
        ("entity_id", ctypes.c_uint64),
        ("entity_index", ctypes.c_uint32),
        ("primitive", ctypes.c_uint32),
        ("triangle", ctypes.c_uint32),
        ("t", ctypes.c_float),
        ("barycentric", ctypes.c_float * 2),
        ("position", ctypes.c_float * 3),
        ("normal", ctypes.c_float * 3),
        ("uv", ctypes.c_float * 2),
    ]


class MrBox(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("center", ctypes.c_float * 3),
        ("half_extent", ctypes.c_float * 3),
    ]


class MrEntityList(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("capacity", ctypes.c_uint32),
        ("count", ctypes.c_uint32),
        ("entities", ctypes.POINTER(ctypes.c_uint64)),
    ]


# The host line vertex of M11-05 batch E5. There is no size slot here: the record
# is two float4s and the array length is the argument, so the mirror is the whole
# layout and the ceiling below is the header's MR_OVERLAY_MAX_VERTICES restated as
# a number rather than read out of the register.
MR_OVERLAY_MAX_VERTICES = 1048576
MR_LINE_VERTEX_SIZE = 32


class MrLineVertex(ctypes.Structure):
    _fields_ = [
        ("position", ctypes.c_float * 4),
        ("color", ctypes.c_float * 4),
    ]


# The main-camera pose of M12-01 batch E1: size first, then position / target / up.
MR_CAMERA_VIEW_V0_SIZE = 40


class MrCameraView(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("position", ctypes.c_float * 3),
        ("target", ctypes.c_float * 3),
        ("up", ctypes.c_float * 3),
    ]


# M12-03 E3: the light record. Identity (type, node_index) and the five writable
# values, in source units -- the mirror a second language re-derives.
class MrLightParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("type", ctypes.c_uint32),
        ("node_index", ctypes.c_int32),
        ("color", ctypes.c_float * 3),
        ("intensity", ctypes.c_float),
        ("range", ctypes.c_float),
        ("inner_cone_cos", ctypes.c_float),
        ("outer_cone_cos", ctypes.c_float),
    ]


# M7-06: the world-source record. Size first, then the stable id and the node
# range; the path is deliberately absent, so the mirror is four words.
MR_WORLD_SOURCE_INFO_V0_SIZE = 16


class MrWorldSourceInfo(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("id", ctypes.c_uint32),
        ("first_node", ctypes.c_uint32),
        ("node_count", ctypes.c_uint32),
    ]


# M9-01: the fixed-step records. The parameter record is 24 bytes, with a
# four-byte reserved word between the tick cap and the 64-bit seed. The context
# is library-filled and 32 bytes, and its published span stops at
# fixed_dt_seconds (28), so the tail padding is the only byte a host must not
# read. The system record is two pointer-width slots behind the size word:
# step lands at 8 and user at 16.
MR_TICK_PARAMS_V0_SIZE = 24
MR_TICK_CONTEXT_V0_SIZE = 28
MR_SYSTEM_DESC_V0_SIZE = 24

# M21-00: both shadow-related groups grew a tail beyond their V0 span. The
# cascade arm restates the spans so a mirror that stops at the old fields or
# skips the tail cannot silently pass.
MR_SHADOW_PARAMS_V0_SIZE = 28
MR_SHADOW_PARAMS_CASCADE_SIZE = 40
MR_SCENE_RESOURCE_PARAMS_V0_SIZE = 20
MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE = 24


# The parameter mirror is the class _GROUPS_TICKS built above: bind() annotates
# the setter and getter with that class, and a second class of the same name
# would make ctypes reject every byref as the wrong pointer type.
MrTickParams = _GROUP_TYPES_TICKS[0][2]


class MrTickContext(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("world_generation", ctypes.c_uint32),
        ("tick_index", ctypes.c_uint64),
        ("seed", ctypes.c_uint64),
        ("fixed_dt_seconds", ctypes.c_float),
    ]


class MrSystemDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("step", ctypes.c_void_p),
        ("user", ctypes.c_void_p),
    ]


# M13-01 E1: the sprite instance. Like MrLineVertex it is an array element with
# no size preamble, so the whole layout is the mirror and the stride / ceiling
# below restate the header's two macros.
MR_SPRITE_INSTANCE_STRIDE = 56
MR_SPRITE_MAX_INSTANCES = 65536


class MrSpriteInstance(ctypes.Structure):
    _fields_ = [
        ("position", ctypes.c_float * 3),
        ("size", ctypes.c_float * 2),
        ("rotation", ctypes.c_float),
        ("color", ctypes.c_float * 4),
        ("uv_rect", ctypes.c_float * 4),
    ]


# M22: the terrain descriptor and per-frame parameters. Every field through
# layer_roughness is inside the 152-byte v0 span; the M22-04 package source
# (pack_id / pack_reserved / pack_entry) extends the descriptor to 168 bytes.
# The layer arrays are fixed four-wide C arrays, matching the header.
MR_TERRAIN_DESC_V0_SIZE = 152
MR_TERRAIN_DESC_PACK_SIZE = 168
MR_TERRAIN_PARAMS_V0_SIZE = 16
MR_TERRAIN_MAX_HEIGHT = 2048
MR_TERRAIN_MAX_SPLAT = 1024
MR_TERRAIN_MAX_LAYERS = 4
MR_TERRAIN_MAX_COUNT = 1
MR_TERRAIN_DESC_INIT = 168
MR_TERRAIN_PARAMS_INIT = 16


class MrTerrainDesc(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("height_width", ctypes.c_uint32),
        ("height_height", ctypes.c_uint32),
        ("splat_width", ctypes.c_uint32),
        ("splat_height", ctypes.c_uint32),
        ("layer_count", ctypes.c_uint32),
        ("reserved", ctypes.c_uint32),
        ("spacing", ctypes.c_float),
        ("origin_x", ctypes.c_float),
        ("origin_z", ctypes.c_float),
        ("heights", ctypes.POINTER(ctypes.c_float)),
        ("splat_rgba", ctypes.POINTER(ctypes.c_uint8)),
        ("layer_albedo", ctypes.c_char_p * 4),
        ("layer_normal", ctypes.c_char_p * 4),
        ("layer_tiling", ctypes.c_float * 4),
        ("layer_roughness", ctypes.c_float * 4),
        ("pack_id", ctypes.c_uint32),
        ("pack_reserved", ctypes.c_uint32),
        ("pack_entry", ctypes.c_char_p),
    ]


class MrTerrainParams(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("visible", ctypes.c_uint32),
        ("cast_shadows", ctypes.c_uint32),
        ("lod_bias", ctypes.c_float),
    ]


# The counter fields, without the size slot the library never owns.
STATS_COUNTERS = tuple(field for field, _type in _SCENE_STATS_FIELDS[1:])

# MrResult, restated: a foreign host compares numbers, not enumerators. The third is
# the string output convention's answer -- mr_get_animation_selection copies what fits
# and says the buffer was too small, rather than failing without a partial result.
MR_OK = 0
MR_INVALID_ARGUMENT = 1
MR_OUT_OF_MEMORY = 2
# M17-01: the structural-edit parent sentinel.
MR_ENTITY_INDEX_NONE = 0xFFFFFFFF
# "The path does not exist in this state or build" (M11-01 E1): the convenience
# form asking to present to a host, a mode switch after the first frame, and any
# viewport call outside HOST mode all answer this rather than an argument error.
MR_UNAVAILABLE = 6

# Frames between a write and the read-back, not args.frames: see run_tier_arm.
TIER_FRAMES = 2

# The scene-wait budget of the E2 arms, frames rather than seconds, for the same
# reason the C host uses one: it tells a stuck renderer from a slow machine.
WAIT_FRAMES = 600

# Every exported name, so bind() can prove it declared them all. The two entries
# without a struct sit with their group, and so do the five of batch E2: three
# queries report into one host-owned integer, one reports the counter struct above
# and one takes a path. Batch E3 adds the string pair that carries the other half of
# group 12, and they sit last because that is where the register lists them. An
# untyped c_void_p would let a wrong argument width pass the manifest census and
# corrupt the call, so each restates its own signature.
_PLAIN_FUNCTIONS = {
    "mr_create": (ctypes.c_void_p, [ctypes.c_void_p]),
    "mr_begin_frame": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_float]),
    "mr_destroy": (None, [ctypes.c_void_p]),
    "mr_get_last_error": (ctypes.c_uint32, [ctypes.c_char_p, ctypes.c_uint32]),
    "mr_capture": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_char_p]),
    "mr_reset_animation": (ctypes.c_uint32, [ctypes.c_void_p]),
    "mr_mark_camera_user_adjusted": (ctypes.c_uint32, [ctypes.c_void_p]),
    "mr_load_model": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int32]),
    "mr_is_scene_ready": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]),
    "mr_is_pending_load": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]),
    "mr_load_failed": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]),
    "mr_scene_stats": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.POINTER(MrSceneStats)]),
    "mr_select_animation": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_char_p]),
    "mr_get_animation_selection": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_char_p,
                                                     ctypes.c_uint32]),
    # Batch E7: the event push, the three window notifications and the two
    # borrowed-handle getters. The six restate their own widths because an
    # untyped c_void_p would let a wrong argument width pass the census.
    "mr_push_event": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.POINTER(MrEvent)]),
    "mr_notify_resize": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                           ctypes.c_uint32]),
    "mr_notify_focus": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_notify_minimize": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_get_native_window": (ctypes.c_uint32, [ctypes.c_void_p,
                                               ctypes.POINTER(ctypes.c_void_p)]),
    "mr_get_native_device": (ctypes.c_uint32, [ctypes.c_void_p,
                                               ctypes.POINTER(ctypes.c_void_p)]),
    # M7-03: the runtime entity face. The count reports into one host-owned
    # integer; the read and the write share the 48-byte struct above.
    "mr_entity_count": (ctypes.c_uint32, [ctypes.c_void_p,
                                          ctypes.POINTER(ctypes.c_uint32)]),
    "mr_entity_get_transform": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                  ctypes.POINTER(MrEntityTransform)]),
    "mr_entity_set_transform": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                  ctypes.POINTER(MrEntityTransform)]),
    # M17-01: the structural-edit face. The two "create" entries answer a table
    # index, the other two take one; the parent sentinel is a plain uint32.
    "mr_entity_add": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                       ctypes.POINTER(ctypes.c_uint32)]),
    "mr_entity_duplicate": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.POINTER(ctypes.c_uint32)]),
    "mr_entity_remove": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_entity_reparent": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                             ctypes.c_uint32]),
    # M18-01: the per-entity animation face. The info entry fills a struct
    # array plus a count, bind/unbind take the entity alone, and playback
    # reuses the size-first MrPlaybackParams POD.
    "mr_entity_clip_info": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.c_uint32,
                                              ctypes.c_void_p,
                                              ctypes.POINTER(ctypes.c_uint32)]),
    "mr_entity_clip_bind": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.c_uint32]),
    "mr_entity_clip_set_playback": (ctypes.c_uint32, [ctypes.c_void_p,
                                                      ctypes.c_uint32,
                                                      ctypes.c_void_p]),
    "mr_entity_clip_unbind": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    # M20-03: the .mrpkg package face. mount/unmount/entry_count/entry_info
    # never touch the world; source_add feeds the regular merge pipeline and
    # carries the same UNAVAILABLE guards as mr_world_load_add.
    "mr_pack_mount": (ctypes.c_uint32, [ctypes.c_void_p,
                                        ctypes.c_char_p,
                                        ctypes.POINTER(ctypes.c_uint32)]),
    "mr_pack_unmount": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_pack_entry_count": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.POINTER(ctypes.c_uint32)]),
    "mr_pack_entry_info": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                             ctypes.c_uint32,
                                             ctypes.c_void_p]),
    "mr_pack_source_add": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                             ctypes.c_char_p,
                                             ctypes.POINTER(ctypes.c_uint32)]),
    # M11-01 E1: the editor-backend face. The three descriptor entries take a
    # struct pointer, the two getters report one, and the opaque viewport handle
    # crosses as void* exactly like MrRenderer does.
    "mr_set_present_mode": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_get_present_mode": (ctypes.c_uint32, [ctypes.c_void_p,
                                              ctypes.POINTER(ctypes.c_uint32)]),
    "mr_viewport_create": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrViewportDesc),
                                             ctypes.POINTER(ctypes.c_void_p)]),
    "mr_viewport_destroy": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_void_p]),
    "mr_viewport_resize": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_void_p,
                                             ctypes.c_uint32, ctypes.c_uint32]),
    "mr_viewport_set_view": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_void_p,
                                               ctypes.POINTER(MrViewParams)]),
    "mr_viewport_render": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_void_p]),
    "mr_viewport_get_color_texture": (
        ctypes.c_uint32,
        [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(MrViewportTexture)]),
    "mr_viewport_get_depth_texture": (
        ctypes.c_uint32,
        [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(MrViewportTexture)]),
    "mr_viewport_wait": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_void_p]),
    # M11-02 E2: the scene-introspection face. The three counts and the world
    # generation report into host-owned integers; the two info entries take the
    # PODs above; the two name entries follow the mr_get_last_error convention,
    # so the buffer crosses as char* and the capacity as uint32.
    "mr_world_generation": (ctypes.c_uint32, [ctypes.c_void_p,
                                              ctypes.POINTER(ctypes.c_uint64)]),
    "mr_scene_node_count": (ctypes.c_uint32, [ctypes.c_void_p,
                                              ctypes.POINTER(ctypes.c_uint32)]),
    "mr_scene_node_info": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                             ctypes.POINTER(MrNodeInfo)]),
    "mr_scene_node_name": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                             ctypes.c_char_p, ctypes.c_uint32]),
    "mr_scene_primitive_count": (ctypes.c_uint32, [ctypes.c_void_p,
                                                   ctypes.POINTER(ctypes.c_uint32)]),
    "mr_scene_primitive_info": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                  ctypes.POINTER(MrPrimitiveInfo)]),
    "mr_material_count": (ctypes.c_uint32, [ctypes.c_void_p,
                                            ctypes.POINTER(ctypes.c_uint32)]),
    "mr_material_info": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                           ctypes.POINTER(MrMaterialInfo)]),
    "mr_material_name": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                           ctypes.c_char_p, ctypes.c_uint32]),
    # M11-03 E3: the writable factor record. The getter writes the record and
    # the setter reads it back; both take the same 172-byte struct pointer.
    "mr_material_get_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                 ctypes.POINTER(MrMaterialParams)]),
    "mr_material_set_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                 ctypes.POINTER(MrMaterialParams)]),
    # M7-04: the primitive material reference. The setter takes two plain
    # uint32 indices; the reset takes the primitive index alone.
    "mr_scene_primitive_set_material": (ctypes.c_uint32, [ctypes.c_void_p,
                                                          ctypes.c_uint32,
                                                          ctypes.c_uint32]),
    "mr_scene_primitive_reset_material": (ctypes.c_uint32, [ctypes.c_void_p,
                                                            ctypes.c_uint32]),
    # M11-04 E4: the picking face. Each entry takes one input POD and writes one
    # output POD; the box list is in/out rather than out, because the host owns
    # the array the ids land in and its capacity is what the query is told.
    "mr_query_ray": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.POINTER(MrRay),
                                       ctypes.POINTER(MrRayHit)]),
    "mr_query_box": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.POINTER(MrBox),
                                       ctypes.POINTER(MrEntityList)]),
    # M11-05 E5: the host line list. The array crosses as a pointer to the
    # record above and its length as a uint32 -- the two widths that decide
    # whether a host on a 32-bit Python would corrupt the call.
    "mr_overlay_set_lines": (ctypes.c_uint32, [ctypes.c_void_p,
                                               ctypes.POINTER(MrLineVertex),
                                               ctypes.c_uint32]),
    "mr_overlay_clear": (ctypes.c_uint32, [ctypes.c_void_p]),
    # M12-01 E1: the main-camera pose override. The setter reads the record and
    # the getter writes it; the reset takes the handle alone.
    "mr_set_camera_view": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrCameraView)]),
    "mr_get_camera_view": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrCameraView)]),
    "mr_reset_camera_view": (ctypes.c_uint32, [ctypes.c_void_p]),
    # M12-02 E2: per-node visibility. The write takes the index and the flag as
    # scalars; the read reports into a host-owned uint32.
    "mr_entity_set_visible": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                ctypes.c_uint32]),
    "mr_entity_get_visible": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                ctypes.POINTER(ctypes.c_uint32)]),
    # M12-03 E3: the imported light table. The count reports into a uint32, the
    # pair reads / writes the 40-byte record.
    "mr_light_count": (ctypes.c_uint32, [ctypes.c_void_p,
                                         ctypes.POINTER(ctypes.c_uint32)]),
    "mr_light_get_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.POINTER(MrLightParams)]),
    "mr_light_set_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.POINTER(MrLightParams)]),
    # M7-05: the runtime add/remove pair. Add takes the same 40-byte record and
    # reports the new index; remove takes the index.
    "mr_light_add": (ctypes.c_uint32, [ctypes.c_void_p,
                                       ctypes.POINTER(MrLightParams),
                                       ctypes.POINTER(ctypes.c_uint32)]),
    "mr_light_remove": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    # M7-06: the runtime world source table. Add takes a path and reports the
    # stable id; remove takes that id; the two read entries report into a host
    # integer / the 16-byte record above.
    "mr_world_load_add": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_char_p,
                                             ctypes.POINTER(ctypes.c_uint32)]),
    "mr_world_load_remove": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_world_source_count": (ctypes.c_uint32, [ctypes.c_void_p,
                                                ctypes.POINTER(ctypes.c_uint32)]),
    "mr_world_source_info": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                               ctypes.POINTER(MrWorldSourceInfo)]),
    # M13-01 E1: the sprite batch. The texture entry takes a path, the instance
    # entry a record array plus its length, and the clear takes the handle.
    "mr_sprite_set_texture": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_char_p]),
    "mr_sprite_set_instances": (ctypes.c_uint32, [ctypes.c_void_p,
                                                  ctypes.POINTER(MrSpriteInstance),
                                                  ctypes.c_uint32]),
    "mr_sprite_clear": (ctypes.c_uint32, [ctypes.c_void_p]),
    # M9-01: the fixed-step system table and its counter. The register entry
    # reports the id into a host-owned word, the unregister takes one by value,
    # and the count is 64 bits.
    "mr_system_register": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrSystemDesc),
                                             ctypes.POINTER(ctypes.c_uint32)]),
    "mr_system_unregister": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_tick_count": (ctypes.c_uint32, [ctypes.c_void_p,
                                        ctypes.POINTER(ctypes.c_uint64)]),
    # M22: the terrain face. Six entries appended last; the descriptor is an
    # input POD, the params pair read/write one POD, and the raycast reuses the
    # MrRay / MrRayHit mirrors above.
    "mr_terrain_create": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrTerrainDesc),
                                             ctypes.POINTER(ctypes.c_uint32)]),
    "mr_terrain_destroy": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_terrain_set_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                 ctypes.POINTER(MrTerrainParams)]),
    "mr_terrain_get_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                 ctypes.POINTER(MrTerrainParams)]),
    "mr_terrain_sample_height": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                                   ctypes.c_float, ctypes.c_float,
                                                   ctypes.POINTER(ctypes.c_float)]),
    "mr_terrain_raycast": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                             ctypes.POINTER(MrRay),
                                             ctypes.POINTER(MrRayHit)]),
    # M23: two global tier-A knobs and the five-entry CPU particle face. Every
    # pointer is typed with its own POD so a wrong width cannot pass the census.
    "mr_set_fog_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrFogParams)]),
    "mr_get_fog_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrFogParams)]),
    "mr_set_weather_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                                 ctypes.POINTER(MrWeatherParams)]),
    "mr_get_weather_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                                 ctypes.POINTER(MrWeatherParams)]),
    "mr_particle_emitter_create": (ctypes.c_uint32, [ctypes.c_void_p,
                                                      ctypes.POINTER(MrParticleEmitterDesc),
                                                      ctypes.POINTER(ctypes.c_uint32)]),
    "mr_particle_emitter_set_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                                          ctypes.c_uint32,
                                                          ctypes.POINTER(MrParticleEmitterDesc)]),
    "mr_particle_emitter_destroy": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_particle_emit": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                           ctypes.c_uint32]),
    "mr_particle_stats": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrParticleStats)]),
    # M26: tier-A runtime sky parameters and the amortised environment rebake.
    "mr_set_sky_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrSkyParams)]),
    "mr_get_sky_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                             ctypes.POINTER(MrSkyParams)]),
    "mr_sky_bake": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_sky_status": (ctypes.c_uint32, [ctypes.c_void_p,
                                        ctypes.POINTER(MrSkyStatus)]),
    # M27: water bodies and synchronous CPU water sampling.
    "mr_water_create": (ctypes.c_uint32, [ctypes.c_void_p,
                                          ctypes.POINTER(MrWaterDesc),
                                          ctypes.POINTER(ctypes.c_uint32)]),
    "mr_water_destroy": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32]),
    "mr_water_set_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.POINTER(MrWaterParams)]),
    "mr_water_get_params": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                              ctypes.POINTER(MrWaterParams)]),
    "mr_water_sample": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_uint32,
                                          ctypes.c_float, ctypes.c_float,
                                          ctypes.POINTER(MrWaterSample)]),
    # M24: TAA resolve parameters, animation layers and deterministic clip events.
    "mr_set_taa_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                            ctypes.POINTER(MrTaaParams)]),
    "mr_get_taa_params": (ctypes.c_uint32, [ctypes.c_void_p,
                                            ctypes.POINTER(MrTaaParams)]),
    "mr_entity_clip_layer_set": (ctypes.c_uint32, [ctypes.c_void_p,
                                                   ctypes.c_uint32,
                                                   ctypes.POINTER(MrEntityClipLayerParams)]),
    "mr_entity_clip_layer_clear": (ctypes.c_uint32, [ctypes.c_void_p,
                                                     ctypes.c_uint32,
                                                     ctypes.c_uint32]),
    "mr_entity_clip_crossfade": (ctypes.c_uint32, [ctypes.c_void_p,
                                                   ctypes.c_uint32,
                                                   ctypes.c_uint32,
                                                   ctypes.c_void_p,
                                                   ctypes.c_float]),
    "mr_clip_event_add": (ctypes.c_uint32, [ctypes.c_void_p,
                                            ctypes.POINTER(MrClipEventDesc),
                                            ctypes.POINTER(ctypes.c_uint32)]),
    "mr_entity_clip_poll_events": (ctypes.c_uint32, [ctypes.c_void_p,
                                                     ctypes.c_uint32,
                                                     ctypes.POINTER(MrClipEventTrigger),
                                                     ctypes.c_uint32,
                                                     ctypes.POINTER(ctypes.c_uint32)]),
    # M25: static instance groups and incremental transform / visibility edits.
    "mr_instance_group_create": (ctypes.c_uint32, [ctypes.c_void_p,
                                                   ctypes.POINTER(MrInstanceGroupDesc),
                                                   ctypes.POINTER(ctypes.c_uint32)]),
    "mr_instance_group_destroy": (ctypes.c_uint32, [ctypes.c_void_p,
                                                    ctypes.c_uint32]),
    "mr_instance_group_set_transforms": (ctypes.c_uint32, [ctypes.c_void_p,
                                                           ctypes.c_uint32,
                                                           ctypes.POINTER(MrInstanceTransform),
                                                           ctypes.c_uint32]),
    "mr_instance_group_update_transforms": (ctypes.c_uint32, [ctypes.c_void_p,
                                                              ctypes.c_uint32,
                                                              ctypes.c_uint32,
                                                              ctypes.POINTER(MrInstanceTransform),
                                                              ctypes.c_uint32]),
    "mr_instance_group_set_visible": (ctypes.c_uint32, [ctypes.c_void_p,
                                                        ctypes.c_uint32,
                                                        ctypes.c_uint32]),
}


def bind(dll: Path, manifest: Path):
    if not dll.is_file():
        raise SystemExit(f"abi_ctypes: no module at {dll} (build Release first)")
    lib = ctypes.CDLL(str(dll))
    for name, (restype, argtypes) in _PLAIN_FUNCTIONS.items():
        function = getattr(lib, name)
        function.restype = restype
        function.argtypes = argtypes
    for _name, _span, struct, _changes, setter, getter, _required in _GROUP_TYPES:
        for name in (setter, getter):
            function = getattr(lib, name)
            function.restype = ctypes.c_uint32
            function.argtypes = [ctypes.c_void_p, ctypes.POINTER(struct)]
    declared = len(_PLAIN_FUNCTIONS) + 2 * len(_GROUP_TYPES)
    # The census and this arm read the same register, so a symbol added to the
    # build file without being bound here fails before the first call.
    if not manifest.is_file():
        raise SystemExit(f"abi_ctypes: no manifest at {manifest} (configure first)")
    registered = [
        line.strip() for line in manifest.read_text(encoding="utf-8").splitlines() if line.strip()
    ]
    bound = set(_PLAIN_FUNCTIONS) | {
        name for entry in _GROUP_TYPES for name in (entry[4], entry[5])
    }
    if set(registered) != bound or len(registered) != declared:
        print(f"abi_ctypes: FAIL the manifest holds {len(registered)} symbol(s), "
              f"this arm binds {declared}")
        print(f"abi_ctypes: unbound {sorted(set(registered) - bound)} "
              f"unknown {sorted(bound - set(registered))}")
        raise SystemExit(1)
    print(f"abi_ctypes: {declared} symbol(s) bound with argtypes, manifest agrees")
    return lib


def last_error(lib) -> str:
    buffer = ctypes.create_string_buffer(1024)
    lib.mr_get_last_error(buffer, ctypes.sizeof(buffer))
    return buffer.value.decode("utf-8", errors="replace")


def fill(desc, args, asset_root: bytes, shader_dir: bytes | None, model: bytes | None = None) -> None:
    desc.size = ctypes.sizeof(desc)
    desc.asset_root = asset_root
    desc.driver = args.driver.encode("utf-8")
    desc.width = args.width
    desc.height = args.height
    desc.msaa = args.msaa
    desc.scene_index = -1
    if shader_dir is not None:
        desc.shader_dir = shader_dir
    if model is not None:
        desc.model_path = model


def run_v0_arm(lib, args, asset_root: bytes) -> int:
    """A v0-sized descriptor must reach the library, and one byte less must not.

    The mirror is 56 bytes but the gate sits at 52, so the interesting pair is
    51 refused / 52 accepted. 56 is what a host compiled against the old header
    actually passes, and it is the arm that carries the poisoned tail.
    """
    failures = 0

    # sizeof(v0 mirror) and the gate threshold are pinned before anything runs,
    # so a layout change in the header shows up here rather than as a mystery
    # refusal three calls later.
    if ctypes.sizeof(MrDescV0) != MR_DESC_V0_SIZEOF:
        print(f"abi_ctypes: FAIL the v0 mirror is {ctypes.sizeof(MrDescV0)} bytes, "
              f"not {MR_DESC_V0_SIZEOF}")
        failures += 1

    # One byte under the v0 span: the frozen sentence, before SDL_Init.
    desc = MrDescV0()
    fill(desc, args, asset_root, None)
    desc.size = MR_DESC_V0_SIZE - 1
    if lib.mr_create(ctypes.byref(desc)) is not None:
        print("abi_ctypes: FAIL a 51 byte descriptor created a renderer")
        failures += 1
    elif last_error(lib) != V0_REFUSAL:
        print(f"abi_ctypes: FAIL the refusal text changed: {last_error(lib)}")
        failures += 1
    else:
        print(f"abi_ctypes: {MR_DESC_V0_SIZE - 1} bytes refused with the frozen text: "
              f"{V0_REFUSAL}")

    # The whole v0 object, with the sixteen bytes behind it that it never owned
    # set to a pattern no pointer can be. If the library read either appended
    # field it would dereference 0xDDDD... and take the process down; returning
    # at all is the proof it read neither, which is what "never reads fields an
    # older struct could not have had" costs in practice.
    desc = MrDescV0()
    fill(desc, args, asset_root, None)
    block = ctypes.create_string_buffer(b"\xDD" * MR_DESC_LATEST_SIZE)
    ctypes.memmove(block, ctypes.byref(desc), MR_DESC_V0_SIZEOF)
    handle = lib.mr_create(ctypes.cast(block, ctypes.c_void_p))
    message = last_error(lib)

    if handle:
        # Not a criterion failure: it only means the interpreter's own directory
        # happens to carry a shaders/ folder. Say so, then release.
        print("abi_ctypes: note the v0 span created a renderer; the executable "
              "directory resolved a shader folder")
        lib.mr_destroy(handle)
    elif V0_REFUSAL in message:
        print(f"abi_ctypes: FAIL the v0 span was refused by the size gate: {message[:120]}")
        failures += 1
    else:
        print(f"abi_ctypes: v0 span passed the size gate and the poisoned tail was "
              f"never read; failed later: {message[:120]}")
    return failures


def run_interop_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The interop tail's own span rule, and the refusals that sit under it.

    Nothing here opens a window: mr_create answers about the tail before the
    video subsystem is touched, so this contract is checkable on a machine with
    no GPU at all. Handing over real SDL handles is the other host's job --
    sample/interop/host.c, in the static form, because from here there is no SDL
    runtime that could own a handle. That is the constraint mr_interop.h states,
    and this arm is where the void* half of it is measured.
    """
    failures = 0

    # The algebra, pinned before any call: four mirrors, three generations of
    # appended tail, and the interop struct's own field order. A header edit that
    # moves a field shows up here rather than as a refusal nobody can explain.
    for label, got, want in (
        ("MrDesc v0 sizeof", ctypes.sizeof(MrDescV0), MR_DESC_V0_SIZEOF),
        ("MrDesc S4 sizeof", ctypes.sizeof(MrDescFull), MR_DESC_SHADER_DIR_SIZE),
        ("MrDesc E6 sizeof", ctypes.sizeof(MrDescInterop), MR_DESC_INTEROP_SIZE),
        ("MrDesc E4 sizeof", ctypes.sizeof(MrDescRetain), MR_DESC_LATEST_SIZEOF),
        ("shader_dir offset", MrDescInterop.shader_dir.offset, SHADER_DIR_OFFSET),
        ("interop offset", MrDescInterop.interop.offset, INTEROP_OFFSET),
        ("retain_geometry offset", MrDescRetain.retain_geometry.offset,
         RETAIN_GEOMETRY_OFFSET),
        ("interop mirror size", ctypes.sizeof(MrInteropDesc), MR_INTEROP_V0_SIZE),
        # The window pointer sits eight bytes in, not four: the uint32 size keeps
        # the alignment it has in C, so the padding is part of the layout a
        # foreign host has to re-declare. The header's own offsetof asserts match.
        ("sdl_window offset", MrInteropDesc.sdl_window.offset, 8),
        ("sdl_gpu_device offset", MrInteropDesc.sdl_gpu_device.offset, 16),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1

    def handle_of(value) -> int:
        return ctypes.cast(ctypes.byref(value), ctypes.c_void_p).value

    # Both refusals, one at a time, then together. The library only ever tests
    # the two slots against NULL, so a pointer at this Python struct stands in
    # for a handle it must not dereference on a path that refuses.
    for size, window, device, want in (
        (MR_INTEROP_V0_SIZE - 1, False, False, INTEROP_SPAN_REFUSAL),
        (MR_INTEROP_V0_SIZE, False, True, INTEROP_WINDOW_REFUSAL),
        (MR_INTEROP_V0_SIZE - 1, False, True, INTEROP_SPAN_REFUSAL),
    ):
        interop = MrInteropDesc()
        interop.size = size
        interop.sdl_window = handle_of(interop) if window else None
        interop.sdl_gpu_device = handle_of(interop) if device else None
        desc = MrDescInterop()
        fill(desc, args, asset_root, shader_dir)
        desc.interop = handle_of(interop)
        renderer = lib.mr_create(ctypes.byref(desc))
        message = last_error(lib)
        if renderer is not None:
            print(f"abi_ctypes: FAIL an interop tail that had to be refused "
                  f"(size {size}, device without window={device}) created a renderer")
            lib.mr_destroy(renderer)
            failures += 1
        elif message != want:
            print(f"abi_ctypes: FAIL interop refusal text is {message!r}, wanted {want!r}")
            failures += 1
        else:
            print(f"abi_ctypes: interop tail (size {size}, window={window}, "
                  f"device={device}) refused with the frozen text")

    # The other half of the span rule: an S4 host that declared 64 bytes with the
    # 8 behind them poisoned. shader_dir is inside the declared span, so it is
    # honoured and the convenience window/device path is taken; interop is
    # outside it, so the poisoned quadword is never read. The same shape as the
    # v0 arm, one generation later -- which is what a field append has to cost.
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir)
    block = ctypes.create_string_buffer(b"\xDD" * MR_DESC_LATEST_SIZE)
    ctypes.memmove(block, ctypes.byref(desc), MR_DESC_SHADER_DIR_SIZE)
    tail = ctypes.cast(ctypes.addressof(block) + INTEROP_OFFSET, ctypes.POINTER(ctypes.c_uint64))
    if tail.contents.value is None:
        print("abi_ctypes: FAIL the poisoned interop slot read back as NULL")
        failures += 1
    renderer = lib.mr_create(ctypes.cast(block, ctypes.c_void_p))
    if renderer:
        # The renderer exists because the declared half of the descriptor was
        # honoured, not because anything in the tail was read. This arm runs as
        # its own process, so the release stays inside it.
        lib.mr_destroy(renderer)
        print("abi_ctypes: S4 span honoured, interop slot poisoned and never read")
    else:
        print(f"abi_ctypes: FAIL the S4 span with a poisoned tail was refused: "
              f"{last_error(lib)[:120]}")
        failures += 1
    return failures


def run_events_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The outbound half of the interop contract (M8-01 batch E7).

    The event POD, both borrowed-handle getters and the four input entries'
    refusals are all checkable from a convenience renderer. The attached half --
    where a pushed key actually moves the camera, a resize changes the readable
    size and a minimize skips a frame -- needs real SDL handles on both sides of
    one runtime, so sample/interop/host.c measures it. What this arm pins is the
    split itself: the getters answer in both forms, the four input entries refuse
    with their frozen sentences even on a fully live renderer, and the two
    argument guards sit ahead of the attached gate (a host that misreads the
    event layout hears about the layout, not about ownership).
    """
    failures = 0

    for label, got, want in (
        ("MrEvent sizeof", ctypes.sizeof(MrEvent), MR_EVENT_V0_SIZE),
        ("size offset", MrEvent.size.offset, 0),
        ("type offset", MrEvent.type.offset, 4),
        ("key offset", MrEvent.key.offset, 8),
        ("button offset", MrEvent.button.offset, 12),
        ("x offset", MrEvent.x.offset, 16),
        ("y offset", MrEvent.y.offset, 20),
        ("xrel offset", MrEvent.xrel.offset, 24),
        ("yrel offset", MrEvent.yrel.offset, 28),
        ("wheel_x offset", MrEvent.wheel_x.offset, 32),
        ("wheel_y offset", MrEvent.wheel_y.offset, 36),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1

    desc = MrDescInterop()
    fill(desc, args, asset_root, shader_dir)
    renderer = lib.mr_create(ctypes.byref(desc))
    if not renderer:
        print(f"abi_ctypes: FAIL the convenience renderer did not start: "
              f"{last_error(lib)[:120]}")
        return failures + 1

    def expect(entry: str, call, want: int, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != want or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {want} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    window = ctypes.c_void_p()
    device = ctypes.c_void_p()
    if lib.mr_get_native_window(renderer, ctypes.byref(window)) != MR_OK \
            or not window.value:
        print("abi_ctypes: FAIL the convenience window handle came back null")
        failures += 1
    else:
        print("abi_ctypes: convenience window handle borrowed, non-null")
    if lib.mr_get_native_device(renderer, ctypes.byref(device)) != MR_OK \
            or not device.value:
        print("abi_ctypes: FAIL the convenience device handle came back null")
        failures += 1
    else:
        print("abi_ctypes: convenience device handle borrowed, non-null")

    failures += expect(
        "mr_get_native_window null out",
        lambda: lib.mr_get_native_window(renderer, None),
        MR_INVALID_ARGUMENT, "mr_get_native_window: out is null.")
    failures += expect(
        "mr_get_native_device null out",
        lambda: lib.mr_get_native_device(renderer, None),
        MR_INVALID_ARGUMENT, "mr_get_native_device: out is null.")

    event = MrEvent()
    event.size = MR_EVENT_V0_SIZE
    event.type = 1  # MR_EVENT_KEY_DOWN
    event.key = 1   # MR_KEY_W
    short = MrEvent()
    short.size = MR_EVENT_V0_SIZE - 1
    short.type = 1

    failures += expect(
        "mr_push_event null event",
        lambda: lib.mr_push_event(renderer, None),
        MR_INVALID_ARGUMENT, "mr_push_event: event is null.")
    failures += expect(
        "mr_push_event short span",
        lambda: lib.mr_push_event(renderer, ctypes.byref(short)),
        MR_INVALID_ARGUMENT, "mr_push_event: struct size is below the v0 layout size.")
    failures += expect(
        "mr_push_event",
        lambda: lib.mr_push_event(renderer, ctypes.byref(event)),
        MR_INVALID_ARGUMENT, "mr_push_event: only an attached renderer takes host events.")
    failures += expect(
        "mr_notify_resize",
        lambda: lib.mr_notify_resize(renderer, 640, 360),
        MR_INVALID_ARGUMENT,
        "mr_notify_resize: only an attached renderer takes a host window size.")
    failures += expect(
        "mr_notify_focus",
        lambda: lib.mr_notify_focus(renderer, 1),
        MR_INVALID_ARGUMENT,
        "mr_notify_focus: only an attached renderer takes host window notifications.")
    failures += expect(
        "mr_notify_minimize",
        lambda: lib.mr_notify_minimize(renderer, 1),
        MR_INVALID_ARGUMENT,
        "mr_notify_minimize: only an attached renderer takes host window notifications.")

    lib.mr_destroy(renderer)
    if not failures:
        print("abi_ctypes: events: layout pinned, getters borrowed, four input "
              "entries refused")
    return failures


def run_viewport_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The editor-backend face (M11-01 batch E1).

    A convenience renderer is the whole of this face an FFI host can reach: HOST
    presenting needs the host's own window and device, and those live in
    sample/interop/host.c --viewport, the one place both sides share one SDL
    runtime. What this arm pins is the published layout (three mirrors), the
    default mode, and every refusal a host sees when it asks for the path without
    the handles: HOST from the convenience form, each viewport entry outside HOST
    mode, and the argument guards that sit in front of the state gate.
    """
    failures = 0

    for label, got, want in (
        ("MrViewportDesc sizeof", ctypes.sizeof(MrViewportDesc),
         MR_VIEWPORT_DESC_V0_SIZE),
        ("MrViewParams sizeof", ctypes.sizeof(MrViewParams), MR_VIEW_PARAMS_V0_SIZE),
        ("MrViewportTexture sizeof", ctypes.sizeof(MrViewportTexture),
         MR_VIEWPORT_TEXTURE_V0_SIZE),
        ("MrViewportDesc width offset", MrViewportDesc.width.offset, 4),
        ("MrViewportDesc height offset", MrViewportDesc.height.offset, 8),
        ("MrViewParams projection offset", MrViewParams.projection.offset, 4),
        ("MrViewParams fov offset", MrViewParams.fov_y_radians.offset, 8),
        ("MrViewParams near offset", MrViewParams.near_plane.offset, 12),
        ("MrViewParams far offset", MrViewParams.far_plane.offset, 16),
        ("MrViewParams ortho_height offset", MrViewParams.ortho_height.offset, 20),
        ("MrViewParams position offset", MrViewParams.position.offset, 24),
        ("MrViewParams target offset", MrViewParams.target.offset, 36),
        ("MrViewParams up offset", MrViewParams.up.offset, 48),
        ("MrViewportTexture format offset", MrViewportTexture.format.offset, 4),
        ("MrViewportTexture width offset", MrViewportTexture.width.offset, 8),
        ("MrViewportTexture height offset", MrViewportTexture.height.offset, 12),
        ("MrViewportTexture texture offset", MrViewportTexture.texture.offset, 16),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1

    desc = MrDescInterop()
    fill(desc, args, asset_root, shader_dir)
    renderer = lib.mr_create(ctypes.byref(desc))
    if not renderer:
        print(f"abi_ctypes: FAIL the convenience renderer did not start: "
              f"{last_error(lib)[:120]}")
        return failures + 1

    def expect(entry: str, call, want: int, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != want or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {want} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    mode = ctypes.c_uint32(7)
    if lib.mr_get_present_mode(renderer, ctypes.byref(mode)) != MR_OK \
            or mode.value != MR_PRESENT_LIBRARY:
        print(f"abi_ctypes: FAIL the default present mode is {mode.value}, "
              f"wanted {MR_PRESENT_LIBRARY}")
        failures += 1
    else:
        print("abi_ctypes: default present mode is MR_PRESENT_LIBRARY")

    viewport = ctypes.c_void_p()
    viewport_desc = MrViewportDesc()
    viewport_desc.size = ctypes.sizeof(MrViewportDesc)
    short_desc = MrViewportDesc()
    short_desc.size = MR_VIEWPORT_DESC_V0_SIZE - 1
    view = MrViewParams()
    view.size = ctypes.sizeof(MrViewParams)
    view.projection = MR_PROJECTION_ORTHOGRAPHIC
    texture = MrViewportTexture()
    texture.size = ctypes.sizeof(MrViewportTexture)

    failures += expect(
        "mr_set_present_mode value range",
        lambda: lib.mr_set_present_mode(renderer, 7),
        MR_INVALID_ARGUMENT,
        "mr_set_present_mode: mode is not a MrPresentMode value.")
    failures += expect(
        "mr_set_present_mode convenience HOST",
        lambda: lib.mr_set_present_mode(renderer, MR_PRESENT_HOST),
        MR_UNAVAILABLE,
        "mr_set_present_mode: MR_PRESENT_HOST requires the attached form.")
    failures += expect(
        "mr_viewport_create null desc",
        lambda: lib.mr_viewport_create(renderer, None, ctypes.byref(viewport)),
        MR_INVALID_ARGUMENT, "mr_viewport_create: params is null.")
    failures += expect(
        "mr_viewport_create short span",
        lambda: lib.mr_viewport_create(renderer, ctypes.byref(short_desc),
                                       ctypes.byref(viewport)),
        MR_INVALID_ARGUMENT,
        "mr_viewport_create: struct size is below the v0 layout size.")
    failures += expect(
        "mr_viewport_create null out",
        lambda: lib.mr_viewport_create(renderer, ctypes.byref(viewport_desc), None),
        MR_INVALID_ARGUMENT, "mr_viewport_create: out_viewport is null.")
    failures += expect(
        "mr_viewport_create outside HOST",
        lambda: lib.mr_viewport_create(renderer, ctypes.byref(viewport_desc),
                                       ctypes.byref(viewport)),
        MR_UNAVAILABLE, "mr_viewport_create: HOST present mode is not active.")
    failures += expect(
        "mr_viewport_destroy null handle",
        lambda: lib.mr_viewport_destroy(renderer, None),
        MR_INVALID_ARGUMENT, "mr_viewport_destroy: viewport is null.")
    failures += expect(
        "mr_viewport_destroy foreign handle",
        lambda: lib.mr_viewport_destroy(renderer, ctypes.c_void_p(1)),
        MR_INVALID_ARGUMENT,
        "mr_viewport_destroy: viewport does not belong to this renderer.")
    failures += expect(
        "mr_viewport_resize null handle",
        lambda: lib.mr_viewport_resize(renderer, None, 640, 360),
        MR_INVALID_ARGUMENT, "mr_viewport_resize: viewport is null.")
    failures += expect(
        "mr_viewport_set_view null params",
        lambda: lib.mr_viewport_set_view(renderer, None, None),
        MR_INVALID_ARGUMENT, "mr_viewport_set_view: params is null.")
    failures += expect(
        "mr_viewport_render null handle",
        lambda: lib.mr_viewport_render(renderer, None),
        MR_INVALID_ARGUMENT, "mr_viewport_render: viewport is null.")
    failures += expect(
        "mr_viewport_get_color_texture null handle",
        lambda: lib.mr_viewport_get_color_texture(renderer, None, ctypes.byref(texture)),
        MR_INVALID_ARGUMENT,
        "mr_viewport_get_color_texture: viewport is null.")
    failures += expect(
        "mr_viewport_get_depth_texture null handle",
        lambda: lib.mr_viewport_get_depth_texture(renderer, None, ctypes.byref(texture)),
        MR_INVALID_ARGUMENT,
        "mr_viewport_get_depth_texture: viewport is null.")
    failures += expect(
        "mr_viewport_wait null handle",
        lambda: lib.mr_viewport_wait(renderer, None),
        MR_INVALID_ARGUMENT, "mr_viewport_wait: viewport is null.")

    lib.mr_destroy(renderer)
    if not failures:
        print("abi_ctypes: viewport: layout pinned, default mode LIBRARY, "
              "fourteen refusals frozen")
    return failures


def run_entities_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The runtime entity face (M7-03), one renderer lifetime.

    minimal_cube.glb is one TRS node and no clip: lifting it 100 units leaves
    the main camera's cull, and the shadow fit has to follow the moved bounds or
    its caster count would be zero. The restore proves the write is reversible.
    The ten refusals are each answered with the frozen sentence, and the stored
    baseline is compared byte for byte before and after them, because a refused
    write is not allowed to half-land or set the pending-flush flag.
    """
    failures = 0

    for label, got, want in (
        ("MrEntityTransform sizeof", ctypes.sizeof(MrEntityTransform),
         MR_ENTITY_TRANSFORM_V0_SIZE),
        ("size offset", MrEntityTransform.size.offset, 0),
        ("has_matrix offset", MrEntityTransform.has_matrix.offset, 4),
        ("translation offset", MrEntityTransform.translation.offset, 8),
        ("rotation offset", MrEntityTransform.rotation.offset, 20),
        ("scale offset", MrEntityTransform.scale.offset, 36),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    try:
        ok, waited = wait_for_scene(lib, handle, "entities")
        if not ok:
            return failures + 1

        count = ctypes.c_uint32(0)
        if lib.mr_entity_count(handle, ctypes.byref(count)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_entity_count: {last_error(lib)}")
            return failures + 1
        if count.value != 1:
            print(f"abi_ctypes: FAIL minimal_cube reports {count.value} entities, not 1")
            return failures + 1

        original = MrEntityTransform()
        original.size = ctypes.sizeof(original)
        if lib.mr_entity_get_transform(handle, 0, ctypes.byref(original)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_entity_get_transform: {last_error(lib)}")
            return failures + 1

        if not frames(TIER_FRAMES):
            return failures + 1
        baseline = stats_snapshot(lib, handle)
        if baseline is None:
            return failures + 1
        baseline_visible = baseline.visible_primitives
        if baseline_visible == 0:
            print("abi_ctypes: FAIL the baseline frame drew no primitive")
            return failures + 1

        moved = MrEntityTransform.from_buffer_copy(original)
        moved.translation[1] += 100.0
        if lib.mr_entity_set_transform(handle, 0, ctypes.byref(moved)) != MR_OK:
            print(f"abi_ctypes: FAIL the move write: {last_error(lib)}")
            return failures + 1
        readback = MrEntityTransform()
        readback.size = ctypes.sizeof(readback)
        if lib.mr_entity_get_transform(handle, 0, ctypes.byref(readback)) != MR_OK:
            print(f"abi_ctypes: FAIL the move read-back: {last_error(lib)}")
            return failures + 1
        if abs(readback.translation[1] - moved.translation[1]) > 1e-5:
            print("abi_ctypes: FAIL the write did not reach the stored baseline")
            failures += 1

        if not frames(TIER_FRAMES):
            return failures + 1
        moved_stats = stats_snapshot(lib, handle)
        if moved_stats is None:
            return failures + 1
        if moved_stats.visible_primitives != 0:
            print(f"abi_ctypes: FAIL the moved scene kept {moved_stats.visible_primitives} "
                  f"visible primitive(s)")
            failures += 1
        if moved_stats.shadow_casters == 0:
            print("abi_ctypes: FAIL the shadow fit did not follow the move")
            failures += 1

        if lib.mr_entity_set_transform(handle, 0, ctypes.byref(original)) != MR_OK:
            print(f"abi_ctypes: FAIL the restore write: {last_error(lib)}")
            return failures + 1
        if not frames(TIER_FRAMES):
            return failures + 1
        restored = stats_snapshot(lib, handle)
        if restored is None:
            return failures + 1
        if restored.visible_primitives != baseline_visible:
            print(f"abi_ctypes: FAIL the restored scene shows "
                  f"{restored.visible_primitives} primitive(s), not {baseline_visible}")
            failures += 1
        if restored.shadow_casters == 0:
            print("abi_ctypes: FAIL the restored shadow fit lost its casters")
            failures += 1
        print(f"abi_ctypes: entities: count {count.value}, visible {baseline_visible} -> "
              f"{moved_stats.visible_primitives} -> {restored.visible_primitives}, "
              f"shadow casters {moved_stats.shadow_casters} -> {restored.shadow_casters}")

        before = MrEntityTransform()
        before.size = ctypes.sizeof(before)
        if lib.mr_entity_get_transform(handle, 0, ctypes.byref(before)) != MR_OK:
            print(f"abi_ctypes: FAIL the pre-refusal read: {last_error(lib)}")
            return failures + 1
        before_bytes = ctypes.string_at(ctypes.byref(before), ctypes.sizeof(before))

        tiny = MrEntityTransform()
        tiny.size = MR_ENTITY_TRANSFORM_V0_SIZE - 4
        zero_rotation = MrEntityTransform()
        zero_rotation.size = ctypes.sizeof(zero_rotation)
        non_finite = MrEntityTransform.from_buffer_copy(original)
        non_finite.translation[0] = float("inf")

        # The count and the read share the handle guard; the two null-output
        # arms below sit on a live renderer and are the ones the C host cannot
        # run device-free.
        failures += refuse(
            "mr_entity_count null handle",
            lambda: lib.mr_entity_count(None, ctypes.byref(count)),
            "mr_entity_count: renderer is null.")
        failures += refuse(
            "mr_entity_count null out",
            lambda: lib.mr_entity_count(handle, None),
            "mr_entity_count: out is null.")
        failures += refuse(
            "mr_entity_get_transform null out",
            lambda: lib.mr_entity_get_transform(handle, 0, None),
            "mr_entity_get_transform: params is null.")
        failures += refuse(
            "mr_entity_set_transform null transform",
            lambda: lib.mr_entity_set_transform(handle, 0, None),
            "mr_entity_set_transform: params is null.")
        failures += refuse(
            "mr_entity_get_transform short span",
            lambda: lib.mr_entity_get_transform(handle, 0, ctypes.byref(tiny)),
            "mr_entity_get_transform: struct size is below the v0 layout size.")
        failures += refuse(
            "mr_entity_set_transform short span",
            lambda: lib.mr_entity_set_transform(handle, 0, ctypes.byref(tiny)),
            "mr_entity_set_transform: struct size is below the v0 layout size.")
        failures += refuse(
            "mr_entity_get_transform past the table",
            lambda: lib.mr_entity_get_transform(handle, count.value, ctypes.byref(before)),
            "mr_entity_get_transform: entity is at or past the node table size.")
        failures += refuse(
            "mr_entity_set_transform past the table",
            lambda: lib.mr_entity_set_transform(handle, count.value, ctypes.byref(moved)),
            "mr_entity_set_transform: entity is at or past the node table size.")
        failures += refuse(
            "mr_entity_set_transform zero quaternion",
            lambda: lib.mr_entity_set_transform(handle, 0, ctypes.byref(zero_rotation)),
            "mr_entity_set_transform: rotation has zero length.")
        failures += refuse(
            "mr_entity_set_transform non-finite component",
            lambda: lib.mr_entity_set_transform(handle, 0, ctypes.byref(non_finite)),
            "mr_entity_set_transform: transform has a non-finite component.")

        after = MrEntityTransform()
        after.size = ctypes.sizeof(after)
        if lib.mr_entity_get_transform(handle, 0, ctypes.byref(after)) != MR_OK:
            print(f"abi_ctypes: FAIL the post-refusal read: {last_error(lib)}")
            return failures + 1
        after_bytes = ctypes.string_at(ctypes.byref(after), ctypes.sizeof(after))
        if after_bytes != before_bytes:
            print("abi_ctypes: FAIL a refused write moved the stored baseline")
            failures += 1
        print("abi_ctypes: entities: guards refused 10 call(s)")
        if not failures:
            print("abi_ctypes: entities: layout pinned, move folded into the shadow "
                  "fit, restore returned")
    finally:
        # Destroy on every path: the ledger line the gate greps comes out of here.
        lib.mr_destroy(handle)
    return failures


def run_introspect_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The scene-introspection face (M11-02 E2), one renderer lifetime.

    material_layers_showcase.glb is ten TRS-only root nodes, nine meshes one per
    node, and nine materials whose extension flags and parsed TextureRefs are
    pinned here from the file itself. The static scene makes the pose the frame
    draws coincide with the stored baseline, so every node's published TRS has
    to equal mr_entity_get_transform of the same index field for field. The
    light node carries no geometry and reports the zero-size box at its origin.
    The twenty-eight refusals each answer with the frozen sentence.
    """
    failures = 0

    def expect(condition, text: str) -> None:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL introspect: {text}")
            failures += 1

    for label, got, want in (
        ("MrNodeInfo sizeof", ctypes.sizeof(MrNodeInfo), MR_NODE_INFO_V0_SIZE),
        ("MrNodeInfo.size offset", MrNodeInfo.size.offset, 0),
        ("MrNodeInfo.flags offset", MrNodeInfo.flags.offset, 4),
        ("MrNodeInfo.id offset", MrNodeInfo.id.offset, 8),
        ("MrNodeInfo.parent offset", MrNodeInfo.parent.offset, 16),
        ("MrNodeInfo.translation offset", MrNodeInfo.translation.offset, 24),
        ("MrNodeInfo.rotation offset", MrNodeInfo.rotation.offset, 36),
        ("MrNodeInfo.scale offset", MrNodeInfo.scale.offset, 52),
        ("MrNodeInfo.world_matrix offset", MrNodeInfo.world_matrix.offset, 64),
        ("MrNodeInfo.world_aabb_min offset", MrNodeInfo.world_aabb_min.offset, 128),
        ("MrNodeInfo.world_aabb_max offset", MrNodeInfo.world_aabb_max.offset, 140),
        # The 64-bit id forces 8-byte alignment, so the published span ends at
        # 60 while sizeof rounds up to 64 -- the tail is never read or written.
        ("MrPrimitiveInfo sizeof", ctypes.sizeof(MrPrimitiveInfo), 64),
        ("MrPrimitiveInfo.size offset", MrPrimitiveInfo.size.offset, 0),
        ("MrPrimitiveInfo.flags offset", MrPrimitiveInfo.flags.offset, 4),
        ("MrPrimitiveInfo.node_id offset", MrPrimitiveInfo.node_id.offset, 8),
        ("MrPrimitiveInfo.node_index offset", MrPrimitiveInfo.node_index.offset, 16),
        ("MrPrimitiveInfo.material offset", MrPrimitiveInfo.material.offset, 20),
        ("MrPrimitiveInfo.first_index offset", MrPrimitiveInfo.first_index.offset, 24),
        ("MrPrimitiveInfo.index_count offset", MrPrimitiveInfo.index_count.offset, 28),
        ("MrPrimitiveInfo.vertex_count offset", MrPrimitiveInfo.vertex_count.offset, 32),
        ("MrPrimitiveInfo.world_aabb_min offset", MrPrimitiveInfo.world_aabb_min.offset, 36),
        ("MrPrimitiveInfo.world_aabb_max offset", MrPrimitiveInfo.world_aabb_max.offset, 48),
        ("MrMaterialInfo sizeof", ctypes.sizeof(MrMaterialInfo), MR_MATERIAL_INFO_V0_SIZE),
        ("MrMaterialInfo.size offset", MrMaterialInfo.size.offset, 0),
        ("MrMaterialInfo.alpha_mode offset", MrMaterialInfo.alpha_mode.offset, 4),
        ("MrMaterialInfo.flags offset", MrMaterialInfo.flags.offset, 8),
        ("MrMaterialInfo.texture_mask offset", MrMaterialInfo.texture_mask.offset, 12),
        ("MrMaterialInfo.base_color_factor offset",
         MrMaterialInfo.base_color_factor.offset, 16),
        ("MrMaterialInfo.emissive_factor offset",
         MrMaterialInfo.emissive_factor.offset, 32),
        ("MrMaterialInfo.specular_color_factor offset",
         MrMaterialInfo.specular_color_factor.offset, 76),
        ("MrMaterialInfo.sheen_color_factor offset",
         MrMaterialInfo.sheen_color_factor.offset, 100),
        ("MrMaterialInfo.attenuation_color offset",
         MrMaterialInfo.attenuation_color.offset, 152),
        ("MrMaterialInfo.dispersion offset", MrMaterialInfo.dispersion.offset, 180),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    node_names = (
        "Ground node", "Plain node", "Clearcoat gloss node",
        "Clearcoat rough node", "Sheen node", "Anisotropy node",
        "Iridescence node", "Coated fabric node", "Full layered node", "Sun node",
    )
    material_names = (
        "Ground", "Plain", "Clearcoat gloss", "Clearcoat rough", "Sheen",
        "Anisotropy", "Iridescence", "Coated fabric", "Full layered",
    )
    material_flags = (0x00, 0x00, 0x10, 0x10, 0x20, 0x40, 0x80, 0x30, 0xF0)
    material_masks = (0x0000, 0x0000, 0x0000, 0x0200, 0x0400,
                      0x1000, 0x4000, 0x0480, 0x5200)

    model = asset_root + b"/assets/models/material_layers_showcase.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    def name_of(entry, index: int) -> str:
        buffer = ctypes.create_string_buffer(128)
        result = entry(handle, index, buffer, ctypes.sizeof(buffer))
        if result != MR_OK:
            print(f"abi_ctypes: FAIL a name read answered {result}: {last_error(lib)}")
            return ""
        return buffer.value.decode("utf-8", errors="replace")

    try:
        ok, waited = wait_for_scene(lib, handle, "introspect")
        if not ok:
            return failures + 1
        if not frames(TIER_FRAMES):
            return failures + 1

        generation = ctypes.c_uint64(0)
        if lib.mr_world_generation(handle, ctypes.byref(generation)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_world_generation: {last_error(lib)}")
            return failures + 1
        expect(generation.value == 1,
               f"the first successful load reported generation {generation.value}")

        nodes = ctypes.c_uint32(0)
        primitives = ctypes.c_uint32(0)
        materials = ctypes.c_uint32(0)
        for entry, out in ((lib.mr_scene_node_count, nodes),
                           (lib.mr_scene_primitive_count, primitives),
                           (lib.mr_material_count, materials)):
            if entry(handle, ctypes.byref(out)) != MR_OK:
                print(f"abi_ctypes: FAIL a count entry: {last_error(lib)}")
                return failures + 1
        expect(nodes.value == 10, f"the fixture reports {nodes.value} nodes, not 10")
        expect(primitives.value == 9,
               f"the fixture reports {primitives.value} primitives, not 9")
        expect(materials.value == 9,
               f"the fixture reports {materials.value} materials, not 9")
        if failures:
            return failures

        for index in range(nodes.value):
            info = MrNodeInfo()
            info.size = ctypes.sizeof(info)
            if lib.mr_scene_node_info(handle, index, ctypes.byref(info)) != MR_OK:
                print(f"abi_ctypes: FAIL mr_scene_node_info({index}): {last_error(lib)}")
                failures += 1
                continue
            expect(info.size == ctypes.sizeof(info),
                   f"node {index} wrote the host's size field")
            expect(info.id == index, f"node {index} id is {info.id}")
            expect(info.parent == MR_ENTITY_ID_NONE,
                   f"node {index} parent is {info.parent}, not the absent id")
            expect(info.flags == 1, f"node {index} flags are 0x{info.flags:x}")
            transform = MrEntityTransform()
            transform.size = ctypes.sizeof(transform)
            if lib.mr_entity_get_transform(handle, index,
                                           ctypes.byref(transform)) != MR_OK:
                print(f"abi_ctypes: FAIL mr_entity_get_transform({index}): "
                      f"{last_error(lib)}")
                failures += 1
                continue
            for field in ("translation", "rotation", "scale"):
                source = getattr(info, field)
                target = getattr(transform, field)
                for slot in range(len(source)):
                    if abs(source[slot] - target[slot]) > 1e-5:
                        expect(False,
                               f"node {index} {field}[{slot}] differs from "
                               f"mr_entity_get_transform")
            length = sum(value * value for value in info.rotation)
            expect(abs(length - 1.0) < 1e-3,
                   f"node {index} rotation has length squared {length}")
            for slot in range(3):
                expect(abs(info.world_matrix[12 + slot] - info.translation[slot]) < 1e-5,
                       f"node {index} world matrix column 4 differs from its translation")
            expect(name_of(lib.mr_scene_node_name, index) == node_names[index],
                   f"node {index} name is not the fixture's")
            if index == 9:
                expect(info.world_aabb_min[0] == info.world_aabb_max[0] and
                       info.world_aabb_min[1] == info.world_aabb_max[1] and
                       info.world_aabb_min[2] == info.world_aabb_max[2] and
                       abs(info.world_aabb_min[0] - info.world_matrix[12]) < 1e-5 and
                       abs(info.world_aabb_min[1] - info.world_matrix[13]) < 1e-5 and
                       abs(info.world_aabb_min[2] - info.world_matrix[14]) < 1e-5,
                       "the light node's empty subtree box is not the node origin")

        short_name = ctypes.create_string_buffer(8)
        got = lib.mr_scene_node_name(handle, 0, short_name, ctypes.sizeof(short_name))
        expect(got == MR_OUT_OF_MEMORY,
               f"a short node-name buffer answered {got}, not {MR_OUT_OF_MEMORY}")
        expect(short_name.value == b"Ground ",
               f"the truncated node name is {short_name.value!r}")

        for index in range(primitives.value):
            primitive = MrPrimitiveInfo()
            primitive.size = ctypes.sizeof(primitive)
            if lib.mr_scene_primitive_info(handle, index,
                                           ctypes.byref(primitive)) != MR_OK:
                print(f"abi_ctypes: FAIL mr_scene_primitive_info({index}): "
                      f"{last_error(lib)}")
                failures += 1
                continue
            expect(primitive.size == ctypes.sizeof(primitive),
                   f"primitive {index} wrote the host's size field")
            expect(primitive.flags == 0,
                   f"primitive {index} flags are 0x{primitive.flags:x}, not a static mesh")
            expect(primitive.node_index == index,
                   f"primitive {index} belongs to node {primitive.node_index}")
            expect(primitive.node_id == index,
                   f"primitive {index} id is {primitive.node_id}")
            expect(primitive.material == index,
                   f"primitive {index} names material {primitive.material}")
            expect(primitive.index_count > 0 and primitive.vertex_count > 0,
                   f"primitive {index} is empty")
            for slot in range(3):
                expect(primitive.world_aabb_min[slot] <= primitive.world_aabb_max[slot],
                       f"primitive {index} has an inverted box")

        for index in range(materials.value):
            material = MrMaterialInfo()
            material.size = ctypes.sizeof(material)
            if lib.mr_material_info(handle, index,
                                    ctypes.byref(material)) != MR_OK:
                print(f"abi_ctypes: FAIL mr_material_info({index}): {last_error(lib)}")
                failures += 1
                continue
            expect(material.size == ctypes.sizeof(material),
                   f"material {index} wrote the host's size field")
            expect(material.alpha_mode <= MR_ALPHA_MODE_BLEND,
                   f"material {index} alpha mode is {material.alpha_mode}")
            expect(material.flags == material_flags[index],
                   f"material {index} flags are 0x{material.flags:x}, "
                   f"not 0x{material_flags[index]:x}")
            expect(material.texture_mask == material_masks[index],
                   f"material {index} mask is 0x{material.texture_mask:x}, "
                   f"not 0x{material_masks[index]:x}")
            expect(material.attenuation_distance == float("inf"),
                   f"material {index} attenuation distance is not the default")
            expect(name_of(lib.mr_material_name, index) == material_names[index],
                   f"material {index} name is not the fixture's")

        short_name = ctypes.create_string_buffer(10)
        got = lib.mr_material_name(handle, 3, short_name, ctypes.sizeof(short_name))
        expect(got == MR_OUT_OF_MEMORY,
               f"a short material-name buffer answered {got}, not {MR_OUT_OF_MEMORY}")
        expect(short_name.value == b"Clearcoat",
               f"the truncated material name is {short_name.value!r}")

        stats = stats_snapshot(lib, handle)
        if stats is None:
            return failures + 1
        expect(0 < stats.visible_primitives <= primitives.value,
               f"the last frame reported {stats.visible_primitives} visible "
               f"primitive(s) for a nine-primitive scene")
        print(f"abi_ctypes: introspect: generation {generation.value} | "
              f"{nodes.value} node(s), {primitives.value} primitive(s), "
              f"{materials.value} material(s) | visible {stats.visible_primitives}")

        count = ctypes.c_uint32(0)
        tiny_node = MrNodeInfo()
        tiny_node.size = MR_NODE_INFO_V0_SIZE - 4
        tiny_primitive = MrPrimitiveInfo()
        tiny_primitive.size = MR_PRIMITIVE_INFO_V0_SIZE - 4
        tiny_material = MrMaterialInfo()
        tiny_material.size = MR_MATERIAL_INFO_V0_SIZE - 4
        node = MrNodeInfo()
        node.size = ctypes.sizeof(node)
        primitive = MrPrimitiveInfo()
        primitive.size = ctypes.sizeof(primitive)
        material = MrMaterialInfo()
        material.size = ctypes.sizeof(material)
        buffer = ctypes.create_string_buffer(128)

        refusal_arms = (
            ("mr_world_generation null handle",
             lambda: lib.mr_world_generation(None, ctypes.byref(generation)),
             "mr_world_generation: renderer is null."),
            ("mr_world_generation null out",
             lambda: lib.mr_world_generation(handle, None),
             "mr_world_generation: out is null."),
            ("mr_scene_node_count null handle",
             lambda: lib.mr_scene_node_count(None, ctypes.byref(count)),
             "mr_scene_node_count: renderer is null."),
            ("mr_scene_node_count null out",
             lambda: lib.mr_scene_node_count(handle, None),
             "mr_scene_node_count: out is null."),
            ("mr_scene_node_info null handle",
             lambda: lib.mr_scene_node_info(None, 0, ctypes.byref(node)),
             "mr_scene_node_info: renderer is null."),
            ("mr_scene_node_info null out",
             lambda: lib.mr_scene_node_info(handle, 0, None),
             "mr_scene_node_info: params is null."),
            ("mr_scene_node_info short span",
             lambda: lib.mr_scene_node_info(handle, 0, ctypes.byref(tiny_node)),
             "mr_scene_node_info: struct size is below the v0 layout size."),
            ("mr_scene_node_info past the table",
             lambda: lib.mr_scene_node_info(handle, nodes.value, ctypes.byref(node)),
             "mr_scene_node_info: node is at or past the node table size."),
            ("mr_scene_node_name null handle",
             lambda: lib.mr_scene_node_name(None, 0, buffer, ctypes.sizeof(buffer)),
             "mr_scene_node_name: renderer is null."),
            ("mr_scene_node_name null out",
             lambda: lib.mr_scene_node_name(handle, 0, None, ctypes.sizeof(buffer)),
             "mr_scene_node_name: out is null."),
            ("mr_scene_node_name zero capacity",
             lambda: lib.mr_scene_node_name(handle, 0, buffer, 0),
             "mr_scene_node_name: out is null."),
            ("mr_scene_node_name past the table",
             lambda: lib.mr_scene_node_name(handle, nodes.value, buffer,
                                            ctypes.sizeof(buffer)),
             "mr_scene_node_name: node is at or past the node table size."),
            ("mr_scene_primitive_count null handle",
             lambda: lib.mr_scene_primitive_count(None, ctypes.byref(count)),
             "mr_scene_primitive_count: renderer is null."),
            ("mr_scene_primitive_count null out",
             lambda: lib.mr_scene_primitive_count(handle, None),
             "mr_scene_primitive_count: out is null."),
            ("mr_scene_primitive_info null handle",
             lambda: lib.mr_scene_primitive_info(None, 0, ctypes.byref(primitive)),
             "mr_scene_primitive_info: renderer is null."),
            ("mr_scene_primitive_info null out",
             lambda: lib.mr_scene_primitive_info(handle, 0, None),
             "mr_scene_primitive_info: params is null."),
            ("mr_scene_primitive_info short span",
             lambda: lib.mr_scene_primitive_info(handle, 0, ctypes.byref(tiny_primitive)),
             "mr_scene_primitive_info: struct size is below the v0 layout size."),
            ("mr_scene_primitive_info past the table",
             lambda: lib.mr_scene_primitive_info(handle, primitives.value,
                                                 ctypes.byref(primitive)),
             "mr_scene_primitive_info: primitive is at or past the primitive table size."),
            ("mr_material_count null handle",
             lambda: lib.mr_material_count(None, ctypes.byref(count)),
             "mr_material_count: renderer is null."),
            ("mr_material_count null out",
             lambda: lib.mr_material_count(handle, None),
             "mr_material_count: out is null."),
            ("mr_material_info null handle",
             lambda: lib.mr_material_info(None, 0, ctypes.byref(material)),
             "mr_material_info: renderer is null."),
            ("mr_material_info null out",
             lambda: lib.mr_material_info(handle, 0, None),
             "mr_material_info: params is null."),
            ("mr_material_info short span",
             lambda: lib.mr_material_info(handle, 0, ctypes.byref(tiny_material)),
             "mr_material_info: struct size is below the v0 layout size."),
            ("mr_material_info past the table",
             lambda: lib.mr_material_info(handle, materials.value,
                                          ctypes.byref(material)),
             "mr_material_info: material is at or past the material table size."),
            ("mr_material_name null handle",
             lambda: lib.mr_material_name(None, 0, buffer, ctypes.sizeof(buffer)),
             "mr_material_name: renderer is null."),
            ("mr_material_name null out",
             lambda: lib.mr_material_name(handle, 0, None, ctypes.sizeof(buffer)),
             "mr_material_name: out is null."),
            ("mr_material_name zero capacity",
             lambda: lib.mr_material_name(handle, 0, buffer, 0),
             "mr_material_name: out is null."),
            ("mr_material_name past the table",
             lambda: lib.mr_material_name(handle, materials.value, buffer,
                                          ctypes.sizeof(buffer)),
             "mr_material_name: material is at or past the material table size."),
        )
        refused_count = 0
        for entry, call, text_want in refusal_arms:
            refused_count += refuse(entry, call, text_want)
        failures += refused_count
        print(f"abi_ctypes: introspect: guards refused {len(refusal_arms) - refused_count} "
              f"call(s)")

        # A refused call must not have moved anything either: the two reads after
        # the refusal block carry the same bytes as the reads before it.
        again_generation = ctypes.c_uint64(0)
        again_nodes = ctypes.c_uint32(0)
        lib.mr_world_generation(handle, ctypes.byref(again_generation))
        lib.mr_scene_node_count(handle, ctypes.byref(again_nodes))
        expect(again_generation.value == generation.value,
               "a refused call moved the world generation")
        expect(again_nodes.value == nodes.value,
               "a refused call moved the node count")
        if not failures:
            print("abi_ctypes: introspect: layout pinned, names and masks round-tripped, "
                  "counters consistent")
    finally:
        lib.mr_destroy(handle)
    return failures


def run_material_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The material-factor face (M11-03 E3), one renderer lifetime.

    minimal_cube.glb carries one material -- "Orange", baseColorFactor
    (0.9, 0.35, 0.08, 1). The arm reads it, paints it, requires the read-back
    to equal the written record byte for byte, checks that the flags, alpha
    mode and texture mask did not move, restores the original record and
    requires the same equality again. The eight refusals each answer with the
    frozen sentence, and the read after them proves none of them landed.
    """
    failures = 0

    def expect(condition, text: str) -> None:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL material: {text}")
            failures += 1

    for label, got, want in (
        ("MrMaterialParams sizeof", ctypes.sizeof(MrMaterialParams),
         MR_MATERIAL_PARAMS_V0_SIZE),
        ("MrMaterialParams.size offset", MrMaterialParams.size.offset, 0),
        ("MrMaterialParams.base_color_factor offset",
         MrMaterialParams.base_color_factor.offset, 4),
        ("MrMaterialParams.emissive_factor offset",
         MrMaterialParams.emissive_factor.offset, 20),
        ("MrMaterialParams.specular_color_factor offset",
         MrMaterialParams.specular_color_factor.offset, 64),
        ("MrMaterialParams.attenuation_color offset",
         MrMaterialParams.attenuation_color.offset, 140),
        ("MrMaterialParams.dispersion offset", MrMaterialParams.dispersion.offset, 168),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    def raw(value) -> bytes:
        return ctypes.string_at(ctypes.addressof(value), ctypes.sizeof(value))

    def read(entry: str):
        value = MrMaterialParams()
        value.size = ctypes.sizeof(value)
        if getattr(lib, entry)(handle, 0, ctypes.byref(value)) != MR_OK:
            print(f"abi_ctypes: FAIL {entry}: {last_error(lib)}")
            return None
        return value

    try:
        ok, waited = wait_for_scene(lib, handle, "material")
        if not ok:
            return 1
        print(f"abi_ctypes: material: scene ready after {waited} frame(s)")
        count = ctypes.c_uint32(0)
        if lib.mr_material_count(handle, ctypes.byref(count)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_material_count: {last_error(lib)}")
            return 1
        expect(count.value == 1, f"the fixture table has {count.value} materials")
        if count.value == 0:
            return 1

        baseline = read("mr_material_get_params")
        if baseline is None:
            return 1
        info_before = MrMaterialInfo()
        info_before.size = ctypes.sizeof(info_before)
        if lib.mr_material_info(handle, 0, ctypes.byref(info_before)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_material_info: {last_error(lib)}")
            return 1
        expect(abs(baseline.base_color_factor[0] - 0.9) < 1e-5 and
               abs(baseline.base_color_factor[1] - 0.35) < 1e-5 and
               abs(baseline.base_color_factor[2] - 0.08) < 1e-5 and
               abs(baseline.base_color_factor[3] - 1.0) < 1e-5,
               "the baseline base color is not the fixture's")
        print("abi_ctypes: material: count 1, base color "
              "(0.900000, 0.350000, 0.080000, 1.000000)")

        if not frames(2):
            return 1
        painted = MrMaterialParams()
        ctypes.memmove(ctypes.addressof(painted), ctypes.addressof(baseline),
                       ctypes.sizeof(painted))
        painted.base_color_factor[0] = 0.05
        painted.base_color_factor[1] = 0.20
        painted.base_color_factor[2] = 0.90
        painted.base_color_factor[3] = 1.0
        expect(lib.mr_material_set_params(handle, 0, ctypes.byref(painted)) == MR_OK,
               f"the paint write failed: {last_error(lib)}")
        back = read("mr_material_get_params")
        if back is None:
            return 1
        expect(raw(back) == raw(painted),
               "the paint read-back does not match the written record")
        info_after = MrMaterialInfo()
        info_after.size = ctypes.sizeof(info_after)
        expect(lib.mr_material_info(handle, 0, ctypes.byref(info_after)) == MR_OK,
               f"the painted info read failed: {last_error(lib)}")
        expect(info_after.flags == info_before.flags and
               info_after.alpha_mode == info_before.alpha_mode and
               info_after.texture_mask == info_before.texture_mask,
               "a factor write moved the flags, alpha mode or texture mask")
        if not frames(2):
            return 1

        expect(lib.mr_material_set_params(handle, 0, ctypes.byref(baseline)) == MR_OK,
               f"the restore write failed: {last_error(lib)}")
        restored = read("mr_material_get_params")
        if restored is None:
            return 1
        expect(raw(restored) == raw(baseline),
               "the restore read-back does not match the original record")
        if not frames(2):
            return 1
        if not failures:
            print("abi_ctypes: material: painted then restored, readback equal on "
                  "42 factors")

        before = read("mr_material_get_params")
        if before is None:
            return 1
        tiny = MrMaterialParams()
        tiny.size = MR_MATERIAL_PARAMS_V0_SIZE - 4
        refusal_arms = (
            ("mr_material_get_params null handle",
             lambda: lib.mr_material_get_params(None, 0, ctypes.byref(before)),
             "mr_material_get_params: renderer is null."),
            ("mr_material_get_params null out",
             lambda: lib.mr_material_get_params(handle, 0, None),
             "mr_material_get_params: params is null."),
            ("mr_material_set_params null handle",
             lambda: lib.mr_material_set_params(None, 0, ctypes.byref(baseline)),
             "mr_material_set_params: renderer is null."),
            ("mr_material_set_params null params",
             lambda: lib.mr_material_set_params(handle, 0, None),
             "mr_material_set_params: params is null."),
            ("mr_material_get_params short span",
             lambda: lib.mr_material_get_params(handle, 0, ctypes.byref(tiny)),
             "mr_material_get_params: struct size is below the v0 layout size."),
            ("mr_material_set_params short span",
             lambda: lib.mr_material_set_params(handle, 0, ctypes.byref(tiny)),
             "mr_material_set_params: struct size is below the v0 layout size."),
            ("mr_material_get_params past the table",
             lambda: lib.mr_material_get_params(handle, count.value,
                                                ctypes.byref(before)),
             "mr_material_get_params: material is at or past the material table size."),
            ("mr_material_set_params past the table",
             lambda: lib.mr_material_set_params(handle, count.value,
                                                ctypes.byref(painted)),
             "mr_material_set_params: material is at or past the material table size."),
        )
        refused_count = 0
        for entry, call, text_want in refusal_arms:
            refused_count += refuse(entry, call, text_want)
        failures += refused_count
        print(f"abi_ctypes: material: guards refused "
              f"{len(refusal_arms) - refused_count} call(s)")

        after = read("mr_material_get_params")
        if after is None:
            return 1
        expect(raw(after) == raw(before), "a refused call moved the stored factors")
        if not failures:
            print("abi_ctypes: material: layout pinned, factors round-tripped both ways")
    finally:
        lib.mr_destroy(handle)
    return failures


def read_group(lib, handle, struct, entry: str):
    """get into a struct whose size the caller owns.

    The library never writes the size field, so a host that left it zero would be
    refused by its own read. That is the read-first rule the header states,
    exercised on the way in rather than as an arm of its own.
    """
    value = struct()
    value.size = ctypes.sizeof(value)
    if getattr(lib, entry)(handle, ctypes.byref(value)) != MR_OK:
        print(f"abi_ctypes: FAIL {entry}: {last_error(lib)}")
        return None
    return value


def round_trip(lib, handle, name, span, struct, changes, setter, getter, required):
    """get, write, two frames, get again -- the group contract in five calls.

    The outgoing struct is the one the get returned, changed in place: that is
    what a read-modify-write knob looks like from a scripting host, and it is the
    only way to leave the fields this arm does not name at whatever the renderer
    was actually configured with.
    """
    before = read_group(lib, handle, struct, getter)
    if before is None:
        return 1, 0
    baseline = ", ".join(f"{field} {getattr(before, field):g}" for field in changes)

    # Undersize runs before the real write: a struct one byte short of the span
    # must be refused, and must not move a knob. The proof it did not is that the
    # round trip below still reads back exactly what this call asked for.
    tiny = struct()
    tiny.size = span - 1
    for field, value in changes.items():
        setattr(tiny, field, value)
    if getattr(lib, setter)(handle, ctypes.byref(tiny)) != MR_INVALID_ARGUMENT:
        print(f"abi_ctypes: FAIL {setter} accepted a {span - 1} byte struct")
        return 1, 0
    refusal = last_error(lib)
    if refusal != GROUP_REFUSAL.format(entry=setter):
        print(f"abi_ctypes: FAIL {setter} refusal text changed: {refusal}")
        return 1, 0

    for field, value in changes.items():
        setattr(before, field, value)
    if getattr(lib, setter)(handle, ctypes.byref(before)) != MR_OK:
        print(f"abi_ctypes: FAIL {setter}: {last_error(lib)}")
        return 1, 1
    for index in range(TIER_FRAMES):
        if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
            print(f"abi_ctypes: FAIL mr_begin_frame at frame {index} after {setter}: "
                  f"{last_error(lib)}")
            return 1, 1

    after = read_group(lib, handle, struct, getter)
    if after is None:
        return 1, 1
    failures = 0
    read_back = []
    for field, value in changes.items():
        got = getattr(after, field)
        read_back.append(f"{field} {got:g}")
        if abs(float(got) - float(value)) > 1e-5 and (not required or field in required):
            print(f"abi_ctypes: FAIL {name}.{field}: asked for {value:g}, read back {got:g}")
            failures += 1
    print(f"abi_ctypes: {name}: {baseline} -> {', '.join(read_back)}")
    return failures, 1


def run_material_override_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The runtime material reference override (M7-04), one renderer lifetime.

    The fixture carries nine materials; primitive 0 is retargeted to the first
    material whose base color differs from its load-time one, then restored.
    The arm checks the effective index and the new flags bit at each step, then
    five refusals with the frozen sentences, and finally that a refused write
    left the primitive where it was.
    """
    failures = 0

    def expect(condition, text: str) -> None:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL material-override: {text}")
            failures += 1

    for label, got, want in (
        ("MrPrimitiveInfo sizeof", ctypes.sizeof(MrPrimitiveInfo), 64),
        ("MrPrimitiveInfo.flags offset", MrPrimitiveInfo.flags.offset, 4),
        ("MrPrimitiveInfo.material offset", MrPrimitiveInfo.material.offset, 20),
        ("MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE", MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE, 4),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    model = asset_root + b"/assets/models/material_layers_showcase.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1

    def read_primitive(entry: str):
        info = MrPrimitiveInfo()
        info.size = ctypes.sizeof(info)
        if lib.mr_scene_primitive_info(handle, 0, ctypes.byref(info)) != MR_OK:
            print(f"abi_ctypes: FAIL {entry}: {last_error(lib)}")
            return None
        return info

    def read_material(index: int):
        info = MrMaterialInfo()
        info.size = ctypes.sizeof(info)
        if lib.mr_material_info(handle, index, ctypes.byref(info)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_material_info({index}): {last_error(lib)}")
            return None
        return info

    try:
        ok, waited = wait_for_scene(lib, handle, "material-override")
        if not ok:
            return 1
        print(f"abi_ctypes: material-override: scene ready after {waited} frame(s)")

        primitives = ctypes.c_uint32(0)
        materials = ctypes.c_uint32(0)
        if lib.mr_scene_primitive_count(handle, ctypes.byref(primitives)) != MR_OK or \
                lib.mr_material_count(handle, ctypes.byref(materials)) != MR_OK:
            print(f"abi_ctypes: FAIL the two counts: {last_error(lib)}")
            return 1
        expect(primitives.value >= 1 and materials.value >= 2,
               "the fixture needs one primitive and two materials")
        if primitives.value < 1 or materials.value < 2:
            return 1

        before = read_primitive("the baseline primitive read")
        if before is None:
            return 1
        baseline = before.material
        expect((before.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0,
               "the baseline primitive already reports an override")
        base_info = read_material(baseline)
        if base_info is None:
            return 1

        target = None
        for index in range(materials.value):
            if index == baseline:
                continue
            info = read_material(index)
            if info is None:
                continue
            if any(abs(info.base_color_factor[channel] -
                       base_info.base_color_factor[channel]) > 1e-6
                   for channel in range(4)):
                target = index
                break
        expect(target is not None, "no material with a visibly different base color")
        if target is None:
            return 1
        print(f"abi_ctypes: material-override: primitive 0 material {baseline} -> {target}")

        if lib.mr_scene_primitive_set_material(handle, 0, target) != MR_OK:
            print(f"abi_ctypes: FAIL the override write: {last_error(lib)}")
            return 1
        overridden = read_primitive("the overridden primitive read")
        if overridden is None:
            return 1
        expect(overridden.material == target, "the effective material is not the target")
        expect((overridden.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) != 0,
               "the override bit is not set")

        if lib.mr_scene_primitive_reset_material(handle, 0) != MR_OK:
            print(f"abi_ctypes: FAIL the reset write: {last_error(lib)}")
            return 1
        restored = read_primitive("the restored primitive read")
        if restored is None:
            return 1
        expect(restored.material == baseline,
               "the restored primitive is not on the load-time material")
        expect((restored.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0,
               "the restored primitive still reports the override bit")

        if lib.mr_scene_primitive_set_material(handle, 0, baseline) != MR_OK:
            print(f"abi_ctypes: FAIL setting the load-time index: {last_error(lib)}")
            return 1
        same = read_primitive("the load-time index read")
        if same is None:
            return 1
        expect(same.material == baseline and
               (same.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0,
               "setting the load-time index is not reset")

        def refuse(entry: str, code: int, text_want: str) -> int:
            message = last_error(lib)
            if code != MR_INVALID_ARGUMENT or message != text_want:
                print(f"abi_ctypes: FAIL {entry} answered {code} {message!r}, "
                      f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
                return 1
            print(f"abi_ctypes: {entry} refused with the frozen text")
            return 0

        failures += refuse(
            "mr_scene_primitive_set_material null renderer",
            lib.mr_scene_primitive_set_material(None, 0, target),
            "mr_scene_primitive_set_material: renderer is null.")
        failures += refuse(
            "mr_scene_primitive_reset_material null renderer",
            lib.mr_scene_primitive_reset_material(None, 0),
            "mr_scene_primitive_reset_material: renderer is null.")
        failures += refuse(
            "mr_scene_primitive_set_material primitive past the table",
            lib.mr_scene_primitive_set_material(handle, primitives.value, target),
            "mr_scene_primitive_set_material: primitive is at or past the primitive table size.")
        failures += refuse(
            "mr_scene_primitive_reset_material primitive past the table",
            lib.mr_scene_primitive_reset_material(handle, primitives.value),
            "mr_scene_primitive_reset_material: primitive is at or past the primitive table size.")
        failures += refuse(
            "mr_scene_primitive_set_material material past the table",
            lib.mr_scene_primitive_set_material(handle, 0, materials.value),
            "mr_scene_primitive_set_material: material is at or past the material table size.")

        after = read_primitive("the post-refusal primitive read")
        if after is None:
            return 1
        expect(after.material == baseline and
               (after.flags & MR_PRIMITIVE_INFO_MATERIAL_OVERRIDE) == 0,
               "a refused write moved the effective material or the override bit")

        if failures:
            print(f"abi_ctypes: FAIL material-override ({failures} problem(s))")
            return failures
        print("abi_ctypes: material-override: PASS")
        return 0
    finally:
        lib.mr_destroy(handle)


def run_pick_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The geometry queries of M11-04 batch E4, over three renderer lifetimes.

    minimal_cube.glb is one node, one primitive and twelve triangles spanning
    +/- 0.75, which is what makes the numbers below analytic: a ray from
    (0, 0, -3) along +z crosses the -Z face at t = 2.25 with the normal (0, 0, -1),
    whatever the face's triangle order is. The three lifetimes are the whole
    contract of the tail field: retain 0 answers UNAVAILABLE, retain 1 answers
    geometry, and a host that declared the E6 span gets the E6 answer even though
    the four padding bytes behind its struct say otherwise. That last one is the
    poisoned tail again, one generation later, and here the poison is observable
    rather than merely survivable -- 0xDDDDDDDD is non-zero, so a library that
    read past the span would answer the ray instead of refusing it.
    """
    failures = 0

    def expect(condition, text: str) -> bool:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL pick: {text}")
            failures += 1
        return condition

    for label, got, want in (
        ("MrDesc v0 sizeof", ctypes.sizeof(MrDescV0), MR_DESC_V0_SIZEOF),
        ("MrDesc S4 sizeof", ctypes.sizeof(MrDescFull), MR_DESC_SHADER_DIR_SIZE),
        ("MrDesc E6 sizeof", ctypes.sizeof(MrDescInterop), MR_DESC_INTEROP_SIZE),
        ("MrDesc E4 span",
         MrDescRetain.retain_geometry.offset + ctypes.sizeof(ctypes.c_uint32),
         MR_DESC_LATEST_SIZE),
        # The first generation whose published span is not its own sizeof: the
        # uint32 tail leaves the four alignment bytes the two pointers needed.
        ("MrDesc E4 sizeof", ctypes.sizeof(MrDescRetain), MR_DESC_LATEST_SIZEOF),
        ("retain_geometry offset", MrDescRetain.retain_geometry.offset, RETAIN_GEOMETRY_OFFSET),
        ("MrRay sizeof", ctypes.sizeof(MrRay), MR_RAY_V0_SIZE),
        ("MrRay.origin offset", MrRay.origin.offset, 4),
        ("MrRay.direction offset", MrRay.direction.offset, 16),
        ("MrRayHit sizeof", ctypes.sizeof(MrRayHit), MR_RAY_HIT_V0_SIZE),
        ("MrRayHit.hit offset", MrRayHit.hit.offset, 4),
        ("MrRayHit.entity_id offset", MrRayHit.entity_id.offset, 8),
        ("MrRayHit.entity_index offset", MrRayHit.entity_index.offset, 16),
        ("MrRayHit.primitive offset", MrRayHit.primitive.offset, 20),
        ("MrRayHit.triangle offset", MrRayHit.triangle.offset, 24),
        ("MrRayHit.t offset", MrRayHit.t.offset, 28),
        ("MrRayHit.barycentric offset", MrRayHit.barycentric.offset, 32),
        ("MrRayHit.position offset", MrRayHit.position.offset, 40),
        ("MrRayHit.normal offset", MrRayHit.normal.offset, 52),
        ("MrRayHit.uv offset", MrRayHit.uv.offset, 64),
        ("MrBox sizeof", ctypes.sizeof(MrBox), MR_BOX_V0_SIZE),
        ("MrBox.center offset", MrBox.center.offset, 4),
        ("MrBox.half_extent offset", MrBox.half_extent.offset, 16),
        ("MrEntityList sizeof", ctypes.sizeof(MrEntityList), MR_ENTITY_LIST_V0_SIZE),
        ("MrEntityList.capacity offset", MrEntityList.capacity.offset, 4),
        ("MrEntityList.count offset", MrEntityList.count.offset, 8),
        ("MrEntityList.entities offset", MrEntityList.entities.offset, 16),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    model = asset_root + b"/assets/models/minimal_cube.glb"

    def ray(origin, direction):
        record = MrRay()
        record.size = ctypes.sizeof(record)
        record.origin = origin
        record.direction = direction
        return record

    def box(center, half_extent):
        record = MrBox()
        record.size = ctypes.sizeof(record)
        record.center = center
        record.half_extent = half_extent
        return record

    def hit_record():
        record = MrRayHit()
        record.size = ctypes.sizeof(record)
        return record

    def list_record(capacity, ids):
        record = MrEntityList()
        record.size = ctypes.sizeof(record)
        record.capacity = capacity
        record.entities = ctypes.cast(ids, ctypes.POINTER(ctypes.c_uint64)) if ids else None
        return record

    def refuse(entry, call, code, text_want):
        got = call()
        message = last_error(lib)
        if got != code or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {code} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    def create(desc):
        handle = lib.mr_create(ctypes.byref(desc))
        if not handle:
            print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return handle

    def retained(desc):
        """The tail field, read only because this host declared its span."""
        desc.size = ctypes.sizeof(desc)
        desc.asset_root = asset_root
        desc.driver = args.driver.encode("utf-8")
        desc.width = args.width
        desc.height = args.height
        desc.msaa = args.msaa
        desc.scene_index = -1
        desc.shader_dir = shader_dir
        desc.model_path = model
        return desc

    # A: the default. retain_geometry stays zero, so the ray path does not exist
    # in the session -- and the box path does, because node boxes come from the
    # scene the renderer already holds rather than from the copy the load gives
    # back. One answer of each kind, on the same lifetime, is what splits the two
    # entries' availability.
    handle = create(retained(MrDescRetain()))
    if not handle:
        return failures + 1
    ok, _ = wait_for_scene(lib, handle, "pick default")
    if not expect(ok, "the non-retaining scene never finished loading"):
        lib.mr_destroy(handle)
        return failures
    answer = refuse("mr_query_ray",
        lambda: lib.mr_query_ray(handle, ctypes.byref(ray((0.0, 0.0, -3.0), (0.0, 0.0, 1.0))),
                                 ctypes.byref(hit_record())),
        MR_UNAVAILABLE,
        "mr_query_ray: MrDesc.retain_geometry was zero, so no geometry is retained.")
    if not expect(answer == 0, "the default arm did not answer UNAVAILABLE"):
        lib.mr_destroy(handle)
        return failures
    ids = (ctypes.c_uint64 * 4)()
    listed = list_record(4, ids)
    box_answer = lib.mr_query_box(handle,
                                  ctypes.byref(box((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))),
                                  ctypes.byref(listed))
    if not expect(box_answer == MR_OK and listed.count == 1 and ids[0] == 0,
        f"the box query without retained geometry answered {box_answer} "
        f"count {listed.count} id {ids[0]}"):
        lib.mr_destroy(handle)
        return failures
    print("abi_ctypes: pick: retain 0 -> ray UNAVAILABLE, box still answers "
          f"{listed.count} node(s)")
    lib.mr_destroy(handle)

    # B: the E6 host, one generation behind. It declares 72 and the four bytes
    # behind that are 0xDD, which is non-zero in retain_geometry's slot -- so the
    # only way the ray stays refused is that the field was never read.
    desc = retained(MrDescInterop())
    block = ctypes.create_string_buffer(b"\xDD" * MR_DESC_LATEST_SIZEOF)
    ctypes.memmove(block, ctypes.byref(desc), MR_DESC_INTEROP_SIZE)
    tail = ctypes.cast(ctypes.addressof(block) + RETAIN_GEOMETRY_OFFSET,
                       ctypes.POINTER(ctypes.c_uint32))
    if not expect(tail.contents.value == 0xDDDDDDDD,
        "the poisoned retain_geometry slot did not read back as the pattern"):
        return failures
    handle = lib.mr_create(ctypes.cast(block, ctypes.c_void_p))
    if not expect(handle is not None, f"the E6 span was refused: {last_error(lib)}"):
        return failures
    ok, _ = wait_for_scene(lib, handle, "pick E6 span")
    if not expect(ok, "the E6-span scene never finished loading"):
        lib.mr_destroy(handle)
        return failures
    answer = lib.mr_query_ray(handle, ctypes.byref(ray((0.0, 0.0, -3.0), (0.0, 0.0, 1.0))),
                              ctypes.byref(hit_record()))
    message = last_error(lib)
    if not expect(answer == MR_UNAVAILABLE and "retain_geometry was zero" in message,
        f"an E6 host declaring 72 of 80 bytes was answered by the E4 tail: "
        f"{answer} {message!r}"):
        lib.mr_destroy(handle)
        return failures
    print("abi_ctypes: pick: E6 span passed, the 0xDD bytes behind it never read")
    lib.mr_destroy(handle)

    # C: the retaining host. Everything below is the geometry contract, on a
    # lifetime the default arm could not reach.
    desc = retained(MrDescRetain())
    desc.retain_geometry = 1
    handle = create(desc)
    if not handle:
        return failures
    ok, waited = wait_for_scene(lib, handle, "pick retained")
    if not expect(ok, "the retaining scene never finished loading"):
        lib.mr_destroy(handle)
        return failures

    hit = hit_record()
    answer = lib.mr_query_ray(handle,
                              ctypes.byref(ray((0.0, 0.0, -3.0), (0.0, 0.0, 2.0))),
                              ctypes.byref(hit))
    if expect(answer == MR_OK and hit.hit == 1,
        f"the centre ray answered {answer} hit {hit.hit}: {last_error(lib)}"):
        # Five fields, each with its own reason to be the value it is. The
        # direction above is not normalized -- (0, 0, 2) -- so t also proves the
        # library normalizes it and publishes a distance in world units.
        expect(hit.entity_index == 0 and hit.entity_id == 0,
            f"the hit names node {hit.entity_index} id {hit.entity_id}, minimal_cube "
            "has one node and the v1 id is its index")
        expect(hit.primitive == 0, f"the hit reports primitive {hit.primitive}, "
            "the fixture has one")
        expect(hit.triangle < 12, f"the hit reports triangle {hit.triangle}, outside "
            "the fixture's 36 indices")
        expect(abs(hit.t - 2.25) < 1e-4, f"t is {hit.t}, the -Z face sits at -0.75")
        total = hit.barycentric[0] + hit.barycentric[1]
        expect(-1e-5 <= hit.barycentric[0] and -1e-5 <= hit.barycentric[1]
               and total <= 1.0 + 1e-5,
            f"the two stored weights are {hit.barycentric[0]} and "
            f"{hit.barycentric[1]}, which do not leave a third inside the face")
        expect(abs(hit.position[0]) < 1e-5 and abs(hit.position[1]) < 1e-5
               and abs(hit.position[2] + 0.75) < 1e-4,
            f"the hit point is {tuple(hit.position)}")
        expect(abs(hit.normal[2] + 1.0) < 1e-4 and abs(hit.normal[0]) < 1e-4
               and abs(hit.normal[1]) < 1e-4, f"the face normal is {tuple(hit.normal)}")
        expect(0.0 <= hit.uv[0] <= 1.0 and 0.0 <= hit.uv[1] <= 1.0,
            f"the interpolated uv is {tuple(hit.uv)}")
        print(f"abi_ctypes: pick: centre ray after {waited} frame(s) -> node "
              f"{hit.entity_index} primitive {hit.primitive} triangle {hit.triangle}, "
              f"t {hit.t:.6g}, barycentric {hit.barycentric[0]:.6g} + "
              f"{hit.barycentric[1]:.6g} + {1.0 - total:.6g}, "
              f"normal {tuple(round(value, 6) for value in hit.normal)}, "
              f"uv {tuple(round(value, 6) for value in hit.uv)}")

    # A miss zeroes every field rather than leaving the previous answer in place,
    # so the record above is deliberately still full when the ray goes wide.
    answer = lib.mr_query_ray(handle,
                              ctypes.byref(ray((3.0, 3.0, -3.0), (0.0, 0.0, 1.0))),
                              ctypes.byref(hit))
    if expect(answer == MR_OK and hit.hit == 0,
        f"the ray that goes wide answered {answer} hit {hit.hit}"):
        # The two identity fields go to the sentinels that name no entity --
        # zero would read back as node 0 -- and everything the answer carries
        # goes to zero.
        kept = [hit.primitive, hit.triangle, hit.t,
                *hit.barycentric, *hit.position, *hit.normal, *hit.uv]
        expect(hit.entity_id == MR_ENTITY_ID_NONE
               and hit.entity_index == MR_ENTITY_INDEX_NONE,
            f"the miss left entity {hit.entity_id}/{hit.entity_index} behind")
        expect(all(value == 0 for value in kept),
            f"the miss left {kept} behind instead of clearing the record")
        print("abi_ctypes: pick: miss cleared every field after the hit")

    # The box arithmetic, on the fixture's one node.
    ids = (ctypes.c_uint64 * 4)()
    listed = list_record(4, ids)
    answer = lib.mr_query_box(handle,
                              ctypes.byref(box((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))),
                              ctypes.byref(listed))
    if expect(answer == MR_OK and listed.count == 1 and ids[0] == 0,
        f"the covering box answered {answer} count {listed.count} id {ids[0]}"):
        print("abi_ctypes: pick: box over the origin matches node 0")
    listed = list_record(4, (ctypes.c_uint64 * 4)())
    answer = lib.mr_query_box(handle,
                              ctypes.byref(box((5.0, 5.0, 5.0), (0.5, 0.5, 0.5))),
                              ctypes.byref(listed))
    expect(answer == MR_OK and listed.count == 0,
        f"the box far from the cube answered {answer} count {listed.count}")

    # One node, so the short-array report has to come from a capacity below 1:
    # zero asks only for the count, and the ids it would have written are the
    # ones the next call can make room for.
    counted = list_record(0, None)
    answer = lib.mr_query_box(handle,
                              ctypes.byref(box((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))),
                              ctypes.byref(counted))
    if not expect(answer == MR_OUT_OF_MEMORY and counted.count == 1,
        f"the count-only call answered {answer} count {counted.count}, wanted "
        f"{MR_OUT_OF_MEMORY} and 1"):
        lib.mr_destroy(handle)
        return failures
    one = (ctypes.c_uint64 * 1)()
    listed = list_record(1, one)
    answer = lib.mr_query_box(handle,
                              ctypes.byref(box((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))),
                              ctypes.byref(listed))
    expect(answer == MR_OK and listed.count == 1 and one[0] == 0,
        f"a capacity of exactly 1 answered {answer} count {listed.count} id {one[0]}")
    print("abi_ctypes: pick: capacity 0 asks only for the count and answers "
          "OUT_OF_MEMORY, capacity 1 gets the id")

    # The refusals, all on the lifetime that can reach them: availability is
    # judged first, so a non-retaining session answers UNAVAILABLE and never
    # gets as far as saying the arguments were wrong.
    text_ray_args = ("mr_query_ray: the ray needs finite components and "
                     "a non-zero direction.")
    text_box_args = "mr_query_box: the box needs finite components."
    text_span = ": struct size is below the v0 layout size."
    failures += refuse("mr_query_ray",
        lambda: lib.mr_query_ray(None, ctypes.byref(ray((0.0, 0.0, 0.0), (0.0, 0.0, 1.0))),
                                 ctypes.byref(hit_record())),
        MR_INVALID_ARGUMENT, "mr_query_ray: renderer is null.")
    failures += refuse("mr_query_ray",
        lambda: lib.mr_query_ray(handle, None, ctypes.byref(hit_record())),
        MR_INVALID_ARGUMENT, "mr_query_ray: params is null.")
    failures += refuse("mr_query_ray",
        lambda: lib.mr_query_ray(handle, ctypes.byref(ray((0.0, 0.0, 0.0), (0.0, 0.0, 1.0))),
                                 None),
        MR_INVALID_ARGUMENT, "mr_query_ray: params is null.")
    failures += refuse("mr_query_box", lambda: lib.mr_query_box(None, None, None),
        MR_INVALID_ARGUMENT, "mr_query_box: renderer is null.")

    short = ray((0.0, 0.0, -3.0), (0.0, 0.0, 1.0))
    short.size = MR_RAY_V0_SIZE - 1
    failures += refuse("mr_query_ray",
        lambda: lib.mr_query_ray(handle, ctypes.byref(short), ctypes.byref(hit_record())),
        MR_INVALID_ARGUMENT, f"mr_query_ray{text_span}")
    short_hit = hit_record()
    short_hit.size = MR_RAY_HIT_V0_SIZE - 1
    failures += refuse("mr_query_ray",
        lambda: lib.mr_query_ray(handle, ctypes.byref(ray((0.0, 0.0, -3.0), (0.0, 0.0, 1.0))),
                                 ctypes.byref(short_hit)),
        MR_INVALID_ARGUMENT, f"mr_query_ray{text_span}")
    failures += refuse("mr_query_ray",
        lambda: lib.mr_query_ray(handle, ctypes.byref(ray((0.0, 0.0, -3.0), (0.0, 0.0, 0.0))),
                                 ctypes.byref(hit_record())),
        MR_INVALID_ARGUMENT, text_ray_args)
    failures += refuse("mr_query_ray",
        lambda: lib.mr_query_ray(handle, ctypes.byref(ray((float("nan"), 0.0, -3.0),
                                                          (0.0, 0.0, 1.0))),
                                 ctypes.byref(hit_record())),
        MR_INVALID_ARGUMENT, text_ray_args)
    failures += refuse("mr_query_box",
        lambda: lib.mr_query_box(handle,
                                 ctypes.byref(box((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))), None),
        MR_INVALID_ARGUMENT, "mr_query_box: io_entities is null.")
    short_list = list_record(4, ids)
    short_list.size = MR_ENTITY_LIST_V0_SIZE - 1
    failures += refuse("mr_query_box",
        lambda: lib.mr_query_box(handle,
                                 ctypes.byref(box((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))),
                                 ctypes.byref(short_list)),
        MR_INVALID_ARGUMENT, f"mr_query_box{text_span}")
    empty = MrEntityList()
    empty.size = MR_ENTITY_LIST_V0_SIZE
    empty.capacity = 1
    failures += refuse("mr_query_box",
        lambda: lib.mr_query_box(handle,
                                 ctypes.byref(box((0.0, 0.0, 0.0), (1.0, 1.0, 1.0))),
                                 ctypes.byref(empty)),
        MR_INVALID_ARGUMENT, "mr_query_box: capacity is non-zero but entities is null.")
    failures += refuse("mr_query_box",
        lambda: lib.mr_query_box(handle,
                                 ctypes.byref(box((0.0, float("inf"), 0.0), (1.0, 1.0, 1.0))),
                                 ctypes.byref(list_record(4, ids))),
        MR_INVALID_ARGUMENT, text_box_args)

    # The last proof is the one the tail field is for: the query reads the copy
    # the load would otherwise have released, so the byte cost is the host's.
    stats = MrSceneStats()
    stats.size = ctypes.sizeof(stats)
    if lib.mr_scene_stats(handle, ctypes.byref(stats)) == MR_OK:
        print(f"abi_ctypes: pick: retaining session draws {stats.visible_primitives} "
              f"primitive(s), same as the non-retaining arm")
    lib.mr_destroy(handle)
    return failures


def run_lines_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The host line list of M11-05 batch E5, over one renderer lifetime.

    The half an FFI host can prove and a C host cannot: the array handed in is
    Python-owned memory whose lifetime this function controls, so rewriting every
    byte of it after the call is the copy test rather than a reading of the
    comment. The two captures around that rewrite go to the gate, which owns byte
    comparisons. What is checked here is the 32-byte layout, the ceiling, the
    order the two refusals answer in, and that every accepted call returns.
    """
    failures = 0

    for label, got, want in (
        ("MrLineVertex sizeof", ctypes.sizeof(MrLineVertex), MR_LINE_VERTEX_SIZE),
        ("MrLineVertex.position offset", MrLineVertex.position.offset, 0),
        ("MrLineVertex.color offset", MrLineVertex.color.offset, 16),
        ("MR_OVERLAY_MAX_VERTICES", MR_OVERLAY_MAX_VERTICES, 1 << 20),
        ("the ceiling in bytes", MR_OVERLAY_MAX_VERTICES * MR_LINE_VERTEX_SIZE, 32 << 20),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    # Two refusals need no renderer, and the ceiling one is asked with a null
    # array on purpose: it is the order proof, not a second way to say null.
    failures += refuse("mr_overlay_set_lines",
        lambda: lib.mr_overlay_set_lines(None, None, 2),
        "mr_overlay_set_lines: renderer is null.")
    failures += refuse("mr_overlay_clear",
        lambda: lib.mr_overlay_clear(None),
        "mr_overlay_clear: renderer is null.")

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescRetain()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return failures + 1

    def shoot(suffix: str) -> Path | None:
        """One capture, or None when the arm runs without --capture."""
        if not args.capture:
            return None
        base = Path(args.capture)
        target = base.with_name(f"{base.stem}-{suffix}{base.suffix}")
        target.parent.mkdir(parents=True, exist_ok=True)
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL mr_capture -> {target}: {last_error(lib)}")
            return None
        print(f"abi_ctypes: lines: captured {target} ({target.stat().st_size} bytes)")
        return target

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    try:
        ok, waited = wait_for_scene(lib, handle, "lines")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: lines: the scene arrived after {waited} frame(s)")

        failures += refuse("mr_overlay_set_lines",
            lambda: lib.mr_overlay_set_lines(handle, None, MR_OVERLAY_MAX_VERTICES + 1),
            "mr_overlay_set_lines: count exceeds MR_OVERLAY_MAX_VERTICES.")
        failures += refuse("mr_overlay_set_lines",
            lambda: lib.mr_overlay_set_lines(handle, None, 1),
            "mr_overlay_set_lines: vertices is null but count is non-zero.")

        # The two spellings of empty both answer OK: a count of zero names no
        # vertex to read, so the null array the header allows with it is a clear
        # rather than the refusal above.
        if lib.mr_overlay_set_lines(handle, None, 0) != MR_OK:
            print(f"abi_ctypes: FAIL a null array with count zero refused: "
                  f"{last_error(lib)}")
            failures += 1
        if lib.mr_overlay_clear(handle) != MR_OK:
            print(f"abi_ctypes: FAIL mr_overlay_clear on an empty list: {last_error(lib)}")
            failures += 1

        # Four edges of a square around the fixture plus one line through it, the
        # same ten vertices the C arms draw: +/- 1.2 is the largest square the
        # framing of this model keeps whole, and the colours pass 1.0 because the
        # overlay lands before tone mapping.
        vertices = (MrLineVertex * 10)()
        square = ((-1.2, -1.2), (1.2, -1.2), (1.2, 1.2), (-1.2, 1.2))
        for index in range(4):
            ax, ay = square[index]
            bx, by = square[(index + 1) % 4]
            vertices[2 * index].position = (ax, ay, 0.0, 1.0)
            vertices[2 * index + 1].position = (bx, by, 0.0, 1.0)
            vertices[2 * index].color = (2.0, 0.0, 0.0, 1.0)
            vertices[2 * index + 1].color = (2.0, 0.0, 0.0, 1.0)
        vertices[8].position = (-1.9, 0.0, 0.0, 1.0)
        vertices[9].position = (1.9, 0.0, 0.0, 1.0)
        vertices[8].color = (1.0, 1.0, 1.0, 1.0)
        vertices[9].color = (1.0, 1.0, 1.0, 1.0)

        if lib.mr_overlay_set_lines(handle, vertices, 10) != MR_OK:
            print(f"abi_ctypes: FAIL mr_overlay_set_lines: {last_error(lib)}")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        kept = shoot("lines-kept")

        # The host reuses its own array, which is what the lifecycle rule promises
        # it may do. Nothing is re-submitted here, so the only way the picture can
        # stay put is that the library copied the ten records above.
        for index in range(10):
            vertices[index].position = (0.0, 0.0, 0.0, 0.0)
            vertices[index].color = (0.0, 0.0, 0.0, 0.0)
        if not frames(TIER_FRAMES):
            failures += 1
        reused = shoot("lines-reused")
        if kept and reused:
            print("abi_ctypes: lines: the gate compares the kept capture with the one "
                  "taken after the host overwrote its array")

        if lib.mr_overlay_clear(handle) != MR_OK:
            print(f"abi_ctypes: FAIL mr_overlay_clear: {last_error(lib)}")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        shoot("lines-cleared")
    finally:
        # Destroy on every path: the ledger line the gate greps comes out of here.
        lib.mr_destroy(handle)
    if not failures:
        print("abi_ctypes: lines: 10 vertices set, refused 4 call(s), cleared twice")
    return failures


def run_sprites_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The sprite batch of M13-01 batch E1.

    A mirror host is the only caller that re-derives the 56-byte record, so the
    layout checks come first: no size preamble, five field groups, stride 56 and
    the 65,536 ceiling. The renderer half then writes the same three tinted quads
    the C host's `tint` leg writes, against the same cube and camera, which is
    what lets the gate compare the two pictures byte for byte.
    """
    failures = 0

    for label, got, want in (
        ("MrSpriteInstance sizeof", ctypes.sizeof(MrSpriteInstance), 56),
        ("MrSpriteInstance.position offset", MrSpriteInstance.position.offset, 0),
        ("MrSpriteInstance.size offset", MrSpriteInstance.size.offset, 12),
        ("MrSpriteInstance.rotation offset", MrSpriteInstance.rotation.offset, 20),
        ("MrSpriteInstance.color offset", MrSpriteInstance.color.offset, 24),
        ("MrSpriteInstance.uv_rect offset", MrSpriteInstance.uv_rect.offset, 40),
        ("MR_SPRITE_INSTANCE_STRIDE", MR_SPRITE_INSTANCE_STRIDE, 56),
        ("MR_SPRITE_MAX_INSTANCES", MR_SPRITE_MAX_INSTANCES, 65536),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    failures += refuse("mr_sprite_set_texture",
        lambda: lib.mr_sprite_set_texture(None, b"x"),
        "mr_sprite_set_texture: renderer is null.")
    failures += refuse("mr_sprite_set_instances",
        lambda: lib.mr_sprite_set_instances(None, None, 1),
        "mr_sprite_set_instances: renderer is null.")
    failures += refuse("mr_sprite_clear",
        lambda: lib.mr_sprite_clear(None),
        "mr_sprite_clear: renderer is null.")

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescRetain()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return failures + 1

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    def shoot(suffix: str) -> Path | None:
        if not args.capture:
            return None
        base = Path(args.capture)
        target = base.with_name(f"{base.stem}-{suffix}{base.suffix}")
        target.parent.mkdir(parents=True, exist_ok=True)
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL mr_capture -> {target}: {last_error(lib)}")
            return None
        print(f"abi_ctypes: sprites: captured {target} ({target.stat().st_size} bytes)")
        return target

    try:
        ok, waited = wait_for_scene(lib, handle, "sprites")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: sprites: the scene arrived after {waited} frame(s)")
        if not frames(TIER_FRAMES):
            failures += 1

        view = MrCameraView()
        view.size = MR_CAMERA_VIEW_V0_SIZE
        view.position = (3.0, 2.0, 3.0)
        view.target = (0.0, 0.0, 0.0)
        view.up = (0.0, 1.0, 0.0)
        if lib.mr_set_camera_view(handle, ctypes.byref(view)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_set_camera_view: {last_error(lib)}")
            return failures + 1
        if not frames(TIER_FRAMES):
            failures += 1

        forward = [view.target[i] - view.position[i] for i in range(3)]
        length = math.sqrt(sum(value * value for value in forward))
        forward = [value / length for value in forward]
        right = [
            forward[1] * view.up[2] - forward[2] * view.up[1],
            forward[2] * view.up[0] - forward[0] * view.up[2],
            forward[0] * view.up[1] - forward[1] * view.up[0],
        ]
        length = math.sqrt(sum(value * value for value in right))
        right = [value / length for value in right]
        up = [
            right[1] * forward[2] - right[2] * forward[1],
            right[2] * forward[0] - right[0] * forward[2],
            right[0] * forward[1] - right[1] * forward[0],
        ]
        front = [view.target[i] - forward[i] * 2.0 for i in range(3)]

        failures += refuse("mr_sprite_set_texture",
            lambda: lib.mr_sprite_set_texture(handle, b""),
            "mr_sprite_set_texture: path is null or empty.")
        failures += refuse("mr_sprite_set_instances",
            lambda: lib.mr_sprite_set_instances(handle, None, 1),
            "mr_sprite_set_instances: instances is null but count is non-zero.")
        failures += refuse("mr_sprite_set_instances",
            lambda: lib.mr_sprite_set_instances(handle, None,
                                                MR_SPRITE_MAX_INSTANCES + 1),
            "mr_sprite_set_instances: count exceeds MR_SPRITE_MAX_INSTANCES.")

        batch = (MrSpriteInstance * 3)()
        for index in range(3):
            offset_x = (index - 1) * 0.5
            sprite = batch[index]
            sprite.position = tuple(front[i] + right[i] * offset_x + up[i] * 0.25
                                    for i in range(3))
            sprite.size = (0.4, 0.4)
            sprite.rotation = 0.0
            sprite.color = (1.0, 0.2, 0.2, 1.0)
            sprite.uv_rect = (0.0, 0.0, 1.0, 1.0)

        bad = MrSpriteInstance()
        bad.position = (float("nan"), 0.0, 0.0)
        bad.size = (1.0, 1.0)
        bad.color = (1.0, 1.0, 1.0, 1.0)
        bad.uv_rect = (0.0, 0.0, 1.0, 1.0)
        failures += refuse("mr_sprite_set_instances position",
            lambda: lib.mr_sprite_set_instances(handle, ctypes.byref(bad), 1),
            "mr_sprite_set_instances: instance 0 position is not finite.")

        if lib.mr_sprite_set_instances(handle, batch, 3) != MR_OK:
            print(f"abi_ctypes: FAIL mr_sprite_set_instances: {last_error(lib)}")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        shoot("sprites")

        if lib.mr_sprite_clear(handle) != MR_OK:
            print(f"abi_ctypes: FAIL mr_sprite_clear: {last_error(lib)}")
            failures += 1
        if lib.mr_sprite_set_instances(handle, None, 0) != MR_OK:
            print(f"abi_ctypes: FAIL a null array with count zero refused: "
                  f"{last_error(lib)}")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        shoot("sprites-cleared")
    finally:
        lib.mr_destroy(handle)
    if not failures:
        print("abi_ctypes: sprites: 56-byte record, 3 tinted quads, refused 7 call(s), "
              "cleared twice")
    return failures


def run_camera_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The main-camera pose override of M12-01 batch E1.

    An FFI host is the only caller that re-derives the 40-byte record instead of
    including the header, so the layout checks come first. The python arm also
    owns the one observation a C host cannot make cheaply: the getter's answer
    before any override is the convenience camera's eye / eye + forward /
    world-up, and after mr_reset_camera_view the same numbers are back to the
    bit.
    """
    failures = 0

    for label, got, want in (
        ("MrCameraView sizeof", ctypes.sizeof(MrCameraView), MR_CAMERA_VIEW_V0_SIZE),
        ("MrCameraView.size offset", MrCameraView.size.offset, 0),
        ("MrCameraView.position offset", MrCameraView.position.offset, 4),
        ("MrCameraView.target offset", MrCameraView.target.offset, 16),
        ("MrCameraView.up offset", MrCameraView.up.offset, 28),
        ("MR_CAMERA_VIEW_V0_SIZE", MR_CAMERA_VIEW_V0_SIZE, 40),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    def pose(position, target, up):
        view = MrCameraView()
        view.size = MR_CAMERA_VIEW_V0_SIZE
        view.position = position
        view.target = target
        view.up = up
        return view

    def vec(values) -> tuple:
        """A ctypes float array as a comparable tuple."""
        return (values[0], values[1], values[2])

    def same_pose(view: MrCameraView, position, target, up) -> bool:
        return (vec(view.position) == position and vec(view.target) == target
                and vec(view.up) == up)

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        print(f"abi_ctypes: {entry} refused with the frozen text")
        return 0

    failures += refuse("mr_set_camera_view",
        lambda: lib.mr_set_camera_view(None, ctypes.byref(pose((0.0, 0.0, 1.0),
                                                              (0.0, 0.0, 0.0),
                                                              (0.0, 1.0, 0.0)))),
        "mr_set_camera_view: renderer is null.")
    failures += refuse("mr_get_camera_view",
        lambda: lib.mr_get_camera_view(None, ctypes.byref(MrCameraView())),
        "mr_get_camera_view: renderer is null.")
    failures += refuse("mr_reset_camera_view",
        lambda: lib.mr_reset_camera_view(None),
        "mr_reset_camera_view: renderer is null.")

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return failures + 1

    def shoot(suffix: str) -> Path | None:
        if not args.capture:
            return None
        base = Path(args.capture)
        target = base.with_name(f"{base.stem}-{suffix}{base.suffix}")
        target.parent.mkdir(parents=True, exist_ok=True)
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL mr_capture -> {target}: {last_error(lib)}")
            return None
        print(f"abi_ctypes: camera: captured {target} ({target.stat().st_size} bytes)")
        return target

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    try:
        ok, waited = wait_for_scene(lib, handle, "camera")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: camera: the scene arrived after {waited} frame(s)")

        baseline = MrCameraView()
        baseline.size = MR_CAMERA_VIEW_V0_SIZE
        if lib.mr_get_camera_view(handle, ctypes.byref(baseline)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_get_camera_view: {last_error(lib)}")
            return failures + 1
        # The convenience camera is framed on the cube, so its eye is off the
        # origin and its up is world-up: a getter that reported a zero pose
        # would pass every round trip below and still be wrong here.
        if vec(baseline.up) != (0.0, 1.0, 0.0):
            print(f"abi_ctypes: FAIL the baseline up is {vec(baseline.up)}, "
                  f"wanted world-up")
            failures += 1
        eye = vec(baseline.position)
        if eye == (0.0, 0.0, 0.0):
            print("abi_ctypes: FAIL the baseline eye is the origin, so no framing happened")
            failures += 1
        shoot("camera-baseline")

        written = pose((3.0, 2.0, 3.0), (0.0, 0.0, 0.0), (0.0, 1.0, 0.0))
        if lib.mr_set_camera_view(handle, ctypes.byref(written)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_set_camera_view: {last_error(lib)}")
            return failures + 1
        back = MrCameraView()
        back.size = MR_CAMERA_VIEW_V0_SIZE
        if lib.mr_get_camera_view(handle, ctypes.byref(back)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_get_camera_view after the write: "
                  f"{last_error(lib)}")
            return failures + 1
        if not same_pose(back, (3.0, 2.0, 3.0), (0.0, 0.0, 0.0), (0.0, 1.0, 0.0)):
            print(f"abi_ctypes: FAIL the round trip came back as "
                  f"{vec(back.position)} {vec(back.target)} {vec(back.up)}")
            failures += 1
        if vec(back.position) == eye:
            print("abi_ctypes: FAIL the override did not move the eye")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        shoot("camera-moved")

        # A scaled up is normalized before it is stored: the pose is the same, so
        # the getter must report the unit vector rather than what was written.
        scaled = pose((3.0, 2.0, 3.0), (0.0, 0.0, 0.0), (0.0, 7.0, 0.0))
        if lib.mr_set_camera_view(handle, ctypes.byref(scaled)) != MR_OK:
            print(f"abi_ctypes: FAIL the scaled-up write: {last_error(lib)}")
            failures += 1
        else:
            unit = MrCameraView()
            unit.size = MR_CAMERA_VIEW_V0_SIZE
            if lib.mr_get_camera_view(handle, ctypes.byref(unit)) == MR_OK \
                    and vec(unit.up) != (0.0, 1.0, 0.0):
                print(f"abi_ctypes: FAIL the stored up is {vec(unit.up)}, "
                      f"not normalized")
                failures += 1

        failures += refuse("mr_set_camera_view",
            lambda: lib.mr_set_camera_view(handle,
                                           ctypes.byref(pose((0.0, 0.0, 1.0),
                                                             (0.0, 0.0, 1.0),
                                                             (0.0, 1.0, 0.0)))),
            "mr_set_camera_view: target coincides with position.")
        failures += refuse("mr_set_camera_view",
            lambda: lib.mr_set_camera_view(handle,
                                           ctypes.byref(pose((0.0, 0.0, 1.0),
                                                             (0.0, 0.0, 0.0),
                                                             (0.0, 0.0, 0.0)))),
            "mr_set_camera_view: up has zero length.")
        failures += refuse("mr_set_camera_view",
            lambda: lib.mr_set_camera_view(handle,
                                           ctypes.byref(pose((0.0, 0.0, 1.0),
                                                             (0.0, 0.0, 0.0),
                                                             (0.0, 0.0, 1.0)))),
            "mr_set_camera_view: up is parallel to the view direction.")
        failures += refuse("mr_set_camera_view",
            lambda: lib.mr_set_camera_view(handle,
                                           ctypes.byref(pose((float("nan"), 0.0, 1.0),
                                                             (0.0, 0.0, 0.0),
                                                             (0.0, 1.0, 0.0)))),
            "mr_set_camera_view: position has a non-finite component.")

        # A refused write stores nothing: the pose read here is the scaled-up
        # one written above, not any of the four the refusals tried.
        still = MrCameraView()
        still.size = MR_CAMERA_VIEW_V0_SIZE
        if lib.mr_get_camera_view(handle, ctypes.byref(still)) == MR_OK \
                and vec(still.position) != (3.0, 2.0, 3.0):
            print(f"abi_ctypes: FAIL a refused write moved the eye to "
                  f"{vec(still.position)}")
            failures += 1

        if lib.mr_reset_camera_view(handle) != MR_OK:
            print(f"abi_ctypes: FAIL mr_reset_camera_view: {last_error(lib)}")
            failures += 1
        after = MrCameraView()
        after.size = MR_CAMERA_VIEW_V0_SIZE
        if lib.mr_get_camera_view(handle, ctypes.byref(after)) != MR_OK:
            print(f"abi_ctypes: FAIL the read after the reset: {last_error(lib)}")
            failures += 1
        elif vec(after.position) != eye:
            print(f"abi_ctypes: FAIL the reset left the eye at {vec(after.position)}, "
                  f"the baseline was {eye}")
            failures += 1
        else:
            print("abi_ctypes: camera: the reset returns the convenience eye")
        if not frames(TIER_FRAMES):
            failures += 1
        shoot("camera-reset")
        # The reset is idempotent: a second call on a cleared override is not a
        # refusal and changes nothing.
        if lib.mr_reset_camera_view(handle) != MR_OK:
            print(f"abi_ctypes: FAIL the second reset: {last_error(lib)}")
            failures += 1
    finally:
        lib.mr_destroy(handle)
    if not failures:
        print("abi_ctypes: camera: layout pinned, round trip and reset held, "
              "7 call(s) refused")
    return failures


def run_visibility_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """Per-node visibility of M12-02 batch E2.

    The fixture is pbr_showcase.glb, whose node 4 ("Textured parent") owns no
    mesh and whose child carries one: hiding the parent must therefore move the
    child's effective answer without writing to the child. The arm also checks
    the one sentence the header states about counting -- a hidden primitive is
    neither visible nor culled -- against the stats record the library reports.
    """
    failures = 0
    refusals = 0

    def refuse(entry: str, call, text_want: str) -> int:
        nonlocal refusals
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        refusals += 1
        return 0

    failures += refuse("mr_entity_set_visible",
        lambda: lib.mr_entity_set_visible(None, 0, 1),
        "mr_entity_set_visible: renderer is null.")
    failures += refuse("mr_entity_get_visible",
        lambda: lib.mr_entity_get_visible(None, 0, ctypes.byref(ctypes.c_uint32(0))),
        "mr_entity_get_visible: renderer is null.")

    model = asset_root + b"/assets/models/pbr_showcase.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return failures + 1

    def visible_of(entity: int) -> int | None:
        value = ctypes.c_uint32(7)
        if lib.mr_entity_get_visible(handle, entity, ctypes.byref(value)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_entity_get_visible({entity}): "
                  f"{last_error(lib)}")
            return None
        return int(value.value)

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    def shoot(suffix: str) -> Path | None:
        if not args.capture:
            return None
        base = Path(args.capture)
        target = base.with_name(f"{base.stem}-{suffix}{base.suffix}")
        target.parent.mkdir(parents=True, exist_ok=True)
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL mr_capture -> {target}: {last_error(lib)}")
            return None
        print(f"abi_ctypes: visibility: captured {target} "
              f"({target.stat().st_size} bytes)")
        return target

    try:
        ok, waited = wait_for_scene(lib, handle, "visibility")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: visibility: the scene arrived after {waited} frame(s)")

        node_count = ctypes.c_uint32(0)
        if lib.mr_scene_node_count(handle, ctypes.byref(node_count)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_scene_node_count: {last_error(lib)}")
            return failures + 1

        # The fixture's inheritance pair, found by name rather than by index: the
        # arm then still means the same thing if the importer reorders the table.
        def name_of(entity: int) -> str:
            buffer = ctypes.create_string_buffer(128)
            if lib.mr_scene_node_name(handle, entity, buffer, 128) != MR_OK:
                return ""
            return buffer.value.decode("utf-8", "replace")

        parent = None
        child = None
        for entity in range(int(node_count.value)):
            name = name_of(entity)
            if name == "Textured parent":
                parent = entity
            elif name == "Textured child":
                child = entity
        if parent is None or child is None:
            print("abi_ctypes: FAIL the fixture lost its Textured parent / child pair")
            return failures + 1
        print(f"abi_ctypes: visibility: parent {parent}, child {child}")

        if visible_of(parent) != 1 or visible_of(child) != 1:
            print("abi_ctypes: FAIL the baseline is not all-visible")
            failures += 1
        shoot("visibility-base")
        stats = MrSceneStats()
        stats.size = ctypes.sizeof(stats)
        lib.mr_scene_stats(handle, ctypes.byref(stats))
        baseline_visible = int(stats.visible_primitives)
        count_record = ctypes.c_uint32(0)
        primitive_count = 0
        if lib.mr_scene_primitive_count(handle, ctypes.byref(count_record)) == MR_OK:
            primitive_count = int(count_record.value)

        failures += refuse("mr_entity_set_visible",
            lambda: lib.mr_entity_set_visible(handle, node_count.value, 0),
            "mr_entity_set_visible: entity is at or past the node table size.")
        failures += refuse("mr_entity_get_visible",
            lambda: lib.mr_entity_get_visible(handle, node_count.value,
                                              ctypes.byref(ctypes.c_uint32(0))),
            "mr_entity_get_visible: entity is at or past the node table size.")
        failures += refuse("mr_entity_get_visible",
            lambda: lib.mr_entity_get_visible(handle, 0, None),
            "mr_entity_get_visible: out is null.")

        if lib.mr_entity_set_visible(handle, parent, 0) != MR_OK:
            print(f"abi_ctypes: FAIL hiding the parent: {last_error(lib)}")
            failures += 1
        if visible_of(parent) != 0:
            print("abi_ctypes: FAIL the parent still reads visible")
            failures += 1
        if visible_of(child) != 0:
            print("abi_ctypes: FAIL the child did not inherit the hidden parent")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        hidden = shoot("visibility-hidden")
        lib.mr_scene_stats(handle, ctypes.byref(stats))
        hidden_visible = int(stats.visible_primitives)
        hidden_culled = int(stats.culled_primitives)
        if hidden_visible >= baseline_visible:
            print(f"abi_ctypes: FAIL hiding moved no primitive "
                  f"({baseline_visible} -> {hidden_visible})")
            failures += 1
        if primitive_count and hidden_visible + hidden_culled >= primitive_count:
            print(f"abi_ctypes: FAIL a hidden primitive was counted as culled "
                  f"({hidden_visible} + {hidden_culled} >= {primitive_count})")
            failures += 1
        print(f"abi_ctypes: visibility: visible {baseline_visible} -> "
              f"{hidden_visible}, culled {hidden_culled} of {primitive_count}")

        # The child's own switch survives the parent being shown again: showing
        # the parent is not a write to the child.
        if lib.mr_entity_set_visible(handle, child, 0) != MR_OK:
            print(f"abi_ctypes: FAIL hiding the child: {last_error(lib)}")
            failures += 1
        if lib.mr_entity_set_visible(handle, parent, 1) != MR_OK:
            print(f"abi_ctypes: FAIL showing the parent: {last_error(lib)}")
            failures += 1
        if visible_of(child) != 0:
            print("abi_ctypes: FAIL showing the parent overrode the child's own flag")
            failures += 1
        if lib.mr_entity_set_visible(handle, child, 1) != MR_OK:
            print(f"abi_ctypes: FAIL showing the child: {last_error(lib)}")
            failures += 1
        if visible_of(child) != 1:
            print("abi_ctypes: FAIL the child stayed hidden after both flags were 1")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        shoot("visibility-restored")

        # A non-zero flag of any value is a show, and a repeated write is a no-op.
        if lib.mr_entity_set_visible(handle, parent, 9) != MR_OK \
                or visible_of(parent) != 1:
            print("abi_ctypes: FAIL a non-zero flag did not read back as visible")
            failures += 1
        if lib.mr_entity_set_visible(handle, parent, 1) != MR_OK \
                or visible_of(parent) != 1:
            print("abi_ctypes: FAIL the repeated write was not idempotent")
            failures += 1
    finally:
        lib.mr_destroy(handle)
    if not failures:
        print(f"abi_ctypes: visibility: inheritance and counting held, "
              f"{refusals} call(s) refused")
    return failures


def run_lights_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """Imported light parameters of M12-03 batch E3.

    lights_showcase.glb carries four lights in import order: a directional key on
    node 10, two points on nodes 11 / 12 and a spot on node 13. The arm reads the
    table through the mirror, refuses the boundaries the header names, and moves
    one point light's intensity to prove the write lands in the picture and the
    restore is the baseline again.
    """
    failures = 0
    refusals = 0

    def refuse(entry: str, call, text_want: str) -> int:
        nonlocal refusals
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        refusals += 1
        return 0

    failures += refuse("mr_light_count",
        lambda: lib.mr_light_count(None, ctypes.byref(ctypes.c_uint32(0))),
        "mr_light_count: renderer is null.")
    failures += refuse("mr_light_get_params",
        lambda: lib.mr_light_get_params(None, 0, ctypes.byref(MrLightParams())),
        "mr_light_get_params: renderer is null.")
    failures += refuse("mr_light_set_params",
        lambda: lib.mr_light_set_params(None, 0, ctypes.byref(MrLightParams())),
        "mr_light_set_params: renderer is null.")

    model = asset_root + b"/assets/models/lights_showcase.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return failures + 1

    def read(index: int):
        record = blank()
        if lib.mr_light_get_params(handle, index, ctypes.byref(record)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_light_get_params({index}): {last_error(lib)}")
            return None
        return record

    def blank():
        record = MrLightParams()
        record.size = ctypes.sizeof(MrLightParams)
        return record

    def clone(record):
        copy = MrLightParams()
        ctypes.memmove(ctypes.byref(copy), ctypes.byref(record),
                       ctypes.sizeof(record))
        return copy

    def frames(count: int) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    def shoot(suffix: str):
        if not args.capture:
            return None
        base = Path(args.capture)
        target = base.with_name(f"{base.stem}-{suffix}{base.suffix}")
        target.parent.mkdir(parents=True, exist_ok=True)
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL mr_capture -> {target}: {last_error(lib)}")
            return None
        print(f"abi_ctypes: lights: captured {target} "
              f"({target.stat().st_size} bytes)")
        return target

    def near(first: float, second: float) -> bool:
        return abs(float(first) - float(second)) < 1.0e-5

    try:
        ok, waited = wait_for_scene(lib, handle, "lights")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: lights: the scene arrived after {waited} frame(s)")

        count = ctypes.c_uint32(0)
        if lib.mr_light_count(handle, ctypes.byref(count)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_light_count: {last_error(lib)}")
            return failures + 1
        if count.value != 4:
            print(f"abi_ctypes: FAIL the fixture has {count.value} light(s), wanted 4")
            return failures + 1
        records = []
        for index in range(4):
            record = read(index)
            if record is None:
                return failures + 1
            records.append(record)
        if [record.type for record in records] != [0, 1, 1, 2]:
            print(f"abi_ctypes: FAIL the light types are "
                  f"{[record.type for record in records]}")
            failures += 1
        if [record.node_index for record in records] != [10, 11, 12, 13]:
            print(f"abi_ctypes: FAIL the light nodes are "
                  f"{[record.node_index for record in records]}")
            failures += 1
        if not (near(records[0].intensity, 1.4) and
                near(records[1].intensity, 26.0) and
                near(records[2].intensity, 26.0) and
                near(records[3].intensity, 80.0)):
            print("abi_ctypes: FAIL the fixture intensities moved")
            failures += 1
        if not (near(records[1].range, 8.0) and near(records[2].range, 8.0) and
                near(records[3].range, 12.0)):
            print("abi_ctypes: FAIL the fixture ranges moved")
            failures += 1
        if not (near(records[3].inner_cone_cos, math.cos(0.28)) and
                near(records[3].outer_cone_cos, math.cos(0.46))):
            print("abi_ctypes: FAIL the fixture spot cone moved")
            failures += 1
        print(f"abi_ctypes: lights: {count.value} lights, key node "
              f"{records[0].node_index}")

        shoot("lights-base")

        failures += refuse("mr_light_get_params past the table",
            lambda: lib.mr_light_get_params(handle, count.value,
                                            ctypes.byref(blank())),
            "mr_light_get_params: light is at or past the light table size.")
        failures += refuse("mr_light_set_params past the table",
            lambda: lib.mr_light_set_params(handle, count.value,
                                            ctypes.byref(records[1])),
            "mr_light_set_params: light is at or past the light table size.")

        written = clone(records[0])
        written.type = 1
        failures += refuse("mr_light_set_params type",
            lambda: lib.mr_light_set_params(handle, 0, ctypes.byref(written)),
            "mr_light_set_params: type does not match the imported light.")
        written = clone(records[0])
        written.node_index += 1
        failures += refuse("mr_light_set_params node",
            lambda: lib.mr_light_set_params(handle, 0, ctypes.byref(written)),
            "mr_light_set_params: node_index does not match the imported light.")
        written = clone(records[1])
        written.intensity = -1.0
        failures += refuse("mr_light_set_params intensity",
            lambda: lib.mr_light_set_params(handle, 1, ctypes.byref(written)),
            "mr_light_set_params: intensity is negative.")
        written = clone(records[3])
        written.outer_cone_cos = 1.5
        failures += refuse("mr_light_set_params outer cone",
            lambda: lib.mr_light_set_params(handle, 3, ctypes.byref(written)),
            "mr_light_set_params: outer_cone_cos is outside [0, 1].")

        if not same_light(read(1), records[1]):
            print("abi_ctypes: FAIL a refused write moved the stored light")
            failures += 1

        written = clone(records[1])
        written.intensity = 0.0
        if lib.mr_light_set_params(handle, 1, ctypes.byref(written)) != MR_OK:
            print(f"abi_ctypes: FAIL zeroing a point intensity: {last_error(lib)}")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        zero = read(1)
        if zero is None or not near(zero.intensity, 0.0):
            print("abi_ctypes: FAIL the zero intensity did not read back")
            failures += 1
        shoot("lights-zero")
        written.intensity = 26.0
        if lib.mr_light_set_params(handle, 1, ctypes.byref(written)) != MR_OK:
            print(f"abi_ctypes: FAIL restoring a point intensity: {last_error(lib)}")
            failures += 1
        if not frames(TIER_FRAMES):
            failures += 1
        shoot("lights-restored")

        # M7-05: the runtime pair, mirrored. The imported prefix never moves, the
        # table tail grows by one and shrinks back.
        before_add = count.value
        runtime = clone(records[1])
        runtime.node_index = 11
        runtime.intensity = 0.0
        runtime.range = 8.0
        added = ctypes.c_uint32(0xFFFFFFFF)
        if lib.mr_light_add(handle, ctypes.byref(runtime),
                            ctypes.byref(added)) != MR_OK:
            print(f"abi_ctypes: FAIL runtime add: {last_error(lib)}")
            failures += 1
        else:
            after_add = ctypes.c_uint32(0)
            lib.mr_light_count(handle, ctypes.byref(after_add))
            if after_add.value != before_add + 1 or added.value != before_add:
                print("abi_ctypes: FAIL the runtime add did not extend the tail")
                failures += 1
            read_back = read(added.value)
            if read_back is None or not same_light(read_back, runtime):
                print("abi_ctypes: FAIL the runtime light did not round-trip")
                failures += 1
            failures += refuse("mr_light_remove imported",
                lambda: lib.mr_light_remove(handle, 0),
                "mr_light_remove: light was imported by the load and cannot be "
                "removed.")
            if lib.mr_light_remove(handle, added.value) != MR_OK:
                print(f"abi_ctypes: FAIL runtime remove: {last_error(lib)}")
                failures += 1
            else:
                after_remove = ctypes.c_uint32(0)
                lib.mr_light_count(handle, ctypes.byref(after_remove))
                if after_remove.value != before_add:
                    print("abi_ctypes: FAIL the runtime remove did not restore "
                          "the count")
                    failures += 1
        bad = clone(runtime)
        bad.node_index = -1
        failures += refuse("mr_light_add node",
            lambda: lib.mr_light_add(handle, ctypes.byref(bad),
                                     ctypes.byref(added)),
            "mr_light_add: node_index is at or past the node table size.")
        bad = clone(runtime)
        bad.type = 3
        failures += refuse("mr_light_add type",
            lambda: lib.mr_light_add(handle, ctypes.byref(bad),
                                     ctypes.byref(added)),
            "mr_light_add: type is not a light type.")
    finally:
        lib.mr_destroy(handle)
    if not failures:
        print(f"abi_ctypes: lights: the table, the write and the restores held, "
              f"{refusals} call(s) refused")
    return failures


def same_light(first, second) -> bool:
    if first is None or second is None:
        return False
    return (first.type == second.type and
            first.node_index == second.node_index and
            all(abs(first.color[index] - second.color[index]) < 1.0e-6
                for index in range(3)) and
            abs(first.intensity - second.intensity) < 1.0e-6 and
            abs(first.range - second.range) < 1.0e-6 and
            abs(first.inner_cone_cos - second.inner_cone_cos) < 1.0e-6 and
            abs(first.outer_cone_cos - second.outer_cone_cos) < 1.0e-6)


def run_tier_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The nine tier A groups (M8-01 E1) through mirrors, not headers.

    Two frames per group is the contract, not padding: a write that lands on the
    next begin_frame needs one frame to land in and a second to show the value did
    not drift back out of it.
    """
    failures = 0

    # Every mirror is the size the header gates on, checked before a renderer
    # exists. The fields are all four bytes, so sizeof and span are the same
    # number; a tail append or a reorder breaks one and this is where an FFI host
    # learns about it without compiling anything.
    for name, span, struct, _changes, _setter, _getter, _required in _GROUP_TYPES_TIER_A:
        if ctypes.sizeof(struct) < span:
            # Appended fields may push the mirror past the V0 span (the header
            # keeps the anchor at the original last field so old hosts keep
            # working); a mirror SMALLER than the span is the real hazard.
            print(f"abi_ctypes: FAIL {name} mirrors to {ctypes.sizeof(struct)} byte(s), "
                  f"smaller than the header span {span}")
            failures += 1
    if failures:
        return failures

    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1
    refused = 0
    try:
        for name, span, struct, changes, setter, getter, required in _GROUP_TYPES_TIER_A:
            problems, count = round_trip(
                lib, handle, name, span, struct, changes, setter, getter, required)
            failures += problems
            refused += count
        # The two entries with no struct. The null calls are the same guard the C
        # host pins; they need no renderer, so they cost nothing here.
        for name in ("mr_reset_animation", "mr_mark_camera_user_adjusted"):
            if getattr(lib, name)(handle) != MR_OK:
                print(f"abi_ctypes: FAIL {name}: {last_error(lib)}")
                failures += 1
            elif getattr(lib, name)(None) != MR_INVALID_ARGUMENT:
                print(f"abi_ctypes: FAIL {name} accepted a null renderer")
                failures += 1
            else:
                refused += 1
        print(f"abi_ctypes: tier-a size-first and null guards refused {refused} call(s)")
    finally:
        lib.mr_destroy(handle)
    if not failures:
        print(f"abi_ctypes: tier-a {len(_GROUP_TYPES_TIER_A)} group(s) round-tripped, "
              f"{TIER_FRAMES} frame(s) between write and read-back")
    return failures


def query_one(lib, entry: str, handle):
    """One of the three boolean queries, into the integer the header asks for.

    The ABI publishes 0 or 1 in a uint32_t rather than a C bool, so a mirror of
    c_bool here would read a byte the library never writes.
    """
    out = ctypes.c_uint32(0)
    if getattr(lib, entry)(handle, ctypes.byref(out)) != MR_OK:
        print(f"abi_ctypes: FAIL {entry}: {last_error(lib)}")
        return None
    return out.value


def stats_snapshot(lib, handle):
    """mr_scene_stats into a mirror whose size the host owns, or None."""
    value = MrSceneStats()
    value.size = ctypes.sizeof(value)
    if lib.mr_scene_stats(handle, ctypes.byref(value)) != MR_OK:
        print(f"abi_ctypes: FAIL mr_scene_stats: {last_error(lib)}")
        return None
    return value


def counters_of(value) -> bytes:
    """The mirror's own bytes, which is what a host can compare without a header."""
    return ctypes.string_at(ctypes.byref(value), ctypes.sizeof(value))


def wait_for_scene(lib, handle, label: str):
    """Frames until the scene is adopted and nothing is in flight, or the budget
    runs out. Answers the two queries the library publishes rather than counting
    frames: an FFI host has no other way to know. Returns (ok, frames used), and
    the count is evidence rather than a constant.
    """
    waited = 0
    while True:
        ready = query_one(lib, "mr_is_scene_ready", handle)
        pending = query_one(lib, "mr_is_pending_load", handle)
        if ready is None or pending is None:
            return False, waited
        if ready == 1 and pending == 0:
            return True, waited
        if waited >= WAIT_FRAMES:
            print(f"abi_ctypes: FAIL {label}: still loading after {WAIT_FRAMES} frame(s)")
            return False, waited
        if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
            print(f"abi_ctypes: FAIL {label} at frame {waited}: {last_error(lib)}")
            return False, waited
        waited += 1


def count_refusals(guards):
    """One call per guard: refused with the argument error, or a problem.

    The list is built by the caller, so every call has already happened by the time
    the tally runs -- which is what lets the read-back after it ask whether a refused
    call moved a counter.
    """
    failures = refused = 0
    for entry, result in guards:
        if result == MR_INVALID_ARGUMENT:
            refused += 1
        else:
            print(f"abi_ctypes: FAIL {entry} returned {result}, the guard says "
                  f"{MR_INVALID_ARGUMENT}")
            failures += 1
    return failures, refused


def read_only_face(lib, handle, model: bytes):
    """The four queries and the ten counters, then the guards around them.

    Two reads of the counters are compared as bytes rather than field by field:
    every one of them is a snapshot the renderer keeps for the frame that just
    drew, so a query that consumed or recomputed instead of reported would differ
    here and nowhere else. No value assertion sees that class of bug, because one
    plausible number looks as right as the next.
    """
    failures = 0
    refused = 0

    ok, waited = wait_for_scene(lib, handle, "read-only")
    if not ok:
        return failures + 1, refused
    ready = query_one(lib, "mr_is_scene_ready", handle)
    pending = query_one(lib, "mr_is_pending_load", handle)
    failed = query_one(lib, "mr_load_failed", handle)
    if (ready, pending, failed) != (1, 0, 0):
        print(f"abi_ctypes: FAIL the wait ended with ready {ready}, pending {pending}, "
              f"failed {failed}")
        failures += 1

    stats = stats_snapshot(lib, handle)
    again = stats_snapshot(lib, handle)
    if stats is None or again is None:
        return failures + 1, refused
    before = counters_of(stats)
    if stats.size != ctypes.sizeof(stats):
        print(f"abi_ctypes: FAIL mr_scene_stats wrote the host's size field: {stats.size}")
        failures += 1
    if stats.frame_skipped != 0:
        print("abi_ctypes: FAIL the last frame drew nothing, so the counters are stale")
        failures += 1
    for field in ("draw_calls", "shadow_draw_calls", "batches", "visible_primitives"):
        if getattr(stats, field) == 0:
            print(f"abi_ctypes: FAIL a scene that adopted reported {field} 0")
            failures += 1
    if counters_of(again) != before:
        print("abi_ctypes: FAIL two reads of the counters disagreed: a query is consuming them")
        failures += 1
    summary = ", ".join(f"{field} {getattr(stats, field):g}" for field in STATS_COUNTERS)
    print(f"abi_ctypes: read-only: ready {ready}, pending {pending}, failed {failed} "
          f"in {waited} frame(s) | {summary}")

    # The guards, which need no scene: five null handles, four null outputs, two
    # unusable paths and one struct that declares less than the published span.
    tiny = MrSceneStats()
    tiny.size = MR_SCENE_STATS_SIZE - 1
    guards = (
        ("mr_load_model", lib.mr_load_model(None, model, -1)),
        ("mr_is_scene_ready", lib.mr_is_scene_ready(None, None)),
        ("mr_is_pending_load", lib.mr_is_pending_load(None, None)),
        ("mr_load_failed", lib.mr_load_failed(None, None)),
        ("mr_scene_stats", lib.mr_scene_stats(None, None)),
        ("mr_is_scene_ready", lib.mr_is_scene_ready(handle, None)),
        ("mr_is_pending_load", lib.mr_is_pending_load(handle, None)),
        ("mr_load_failed", lib.mr_load_failed(handle, None)),
        ("mr_scene_stats", lib.mr_scene_stats(handle, None)),
        ("mr_load_model", lib.mr_load_model(handle, None, -1)),
        ("mr_load_model", lib.mr_load_model(handle, b"", -1)),
        ("mr_scene_stats", lib.mr_scene_stats(handle, ctypes.byref(tiny))),
    )
    problems, count = count_refusals(guards)
    failures += problems
    refused += count
    refusal = last_error(lib)
    if refusal != GROUP_REFUSAL.format(entry="mr_scene_stats"):
        print(f"abi_ctypes: FAIL the stats span refusal text changed: {refusal}")
        failures += 1
    else:
        print(f"abi_ctypes: read-only span refusal: {refusal}")

    # And the read-back: a refused call is only a guard if the counters it was
    # aimed at are still the ones the accepted read reported.
    after = stats_snapshot(lib, handle)
    if after is None:
        return failures + 1, refused
    if counters_of(after) != before:
        print("abi_ctypes: FAIL a refused call moved the counters")
        failures += 1
    return failures, refused


def reload_face(lib, handle, model: bytes):
    """Ask for the path the descriptor already handed over, twice refused first.

    The registry keys a scene by the path text, so the identical string takes the
    resident-hit path: the swap is adopted on the next frame rather than whenever a
    decoder finishes, which is what makes the wait below evidence instead of a race
    against a machine that happens to be busy.
    """
    failures = 0
    refused = 0

    problems, count = count_refusals(
        (("mr_load_model", lib.mr_load_model(None, model, -1)),
         ("mr_load_model", lib.mr_load_model(handle, None, -1))))
    failures += problems
    refused += count

    if lib.mr_load_model(handle, model, -1) != MR_OK:
        print(f"abi_ctypes: FAIL mr_load_model: {last_error(lib)}")
        return failures + 1, refused
    print(f"abi_ctypes: reload: queued {model.decode('utf-8', errors='replace')}")

    # Already resident, so the request queues a hit and the very next query has to
    # say a swap is on its way. A zero here means the key's identity moved, which
    # is a different story than a slow machine.
    pending = query_one(lib, "mr_is_pending_load", handle)
    if pending != 1:
        print("abi_ctypes: FAIL the swap was not pending when it was queued")
        failures += 1

    ok, waited = wait_for_scene(lib, handle, "reload")
    if not ok:
        return failures + 1, refused
    for index in range(TIER_FRAMES):
        if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
            print(f"abi_ctypes: FAIL mr_begin_frame at frame {index} after the swap: "
                  f"{last_error(lib)}")
            return failures + 1, refused
    ready = query_one(lib, "mr_is_scene_ready", handle)
    failed = query_one(lib, "mr_load_failed", handle)
    stats = stats_snapshot(lib, handle)
    if stats is None:
        return failures + 1, refused
    if (ready, failed) != (1, 0):
        print(f"abi_ctypes: FAIL the swap left ready {ready}, failed {failed}")
        failures += 1
    if stats.draw_calls == 0 or stats.visible_primitives == 0:
        print("abi_ctypes: FAIL the swapped scene drew nothing")
        failures += 1
    print(f"abi_ctypes: reload: adopted in {waited} frame(s), draws {stats.draw_calls}, "
          f"visible {stats.visible_primitives}, batches {stats.batches}")
    return failures, refused


def run_read_only_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The read-only face and the swap (M8-01 batch E2), one renderer lifetime.

    One session rather than two because the gate counts the drained ledger line
    that comes out of mr_destroy, and a second renderer would make "exactly one"
    say nothing. The layout pin runs before the renderer exists, the way the tier
    arm pins the nine group spans: a foreign host learns the shape changed without
    compiling anything.
    """
    if ctypes.sizeof(MrSceneStats) != MR_SCENE_STATS_SIZE:
        print(f"abi_ctypes: FAIL MrSceneStats mirrors to {ctypes.sizeof(MrSceneStats)} "
              f"byte(s), not the header span {MR_SCENE_STATS_SIZE}")
        return 1
    # The same string for the descriptor and the swap: the registry key is built
    # from the path text, so the two have to be the same bytes.
    model = asset_root + b"/assets/models/pbr_showcase.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1
    failures = 0
    refused = 0
    try:
        for face in (read_only_face, reload_face):
            problems, count = face(lib, handle, model)
            failures += problems
            refused += count
        print(f"abi_ctypes: read-only and reload guards refused {refused} call(s)")
    finally:
        # Destroy on every path: the ledger line the gate greps comes out of here.
        lib.mr_destroy(handle)
    if not failures:
        print(f"abi_ctypes: read-only 11 counters stable, swap adopted, "
              f"{refused} guard(s) refused")
    return failures


# The string half of group 12 (M8-01 batch E3). A name the scene cannot resolve is
# only a request as long as no load tail consumes it, which is why the arm clears it
# before the swap and the swap runs on the fixture that has no clips at all.
CLIP_PROBE_REQUEST = b"gate-probe-clip"
SELECTION_CAPACITY = 64
TRUNCATED_CAPACITY = 8
VIEW_REFUSAL = "mr_set_overlay_params: debug_view is not one of the six published views."


def view_guard(lib, handle, entry):
    """One refusal the span gate cannot make: a debug view past the six names.

    It is a second gate inside an accepted struct, so an FFI host learns of it only
    from the reason text -- the enum lives inside the library and there is no number
    here to compare against. The read-back after it asks whether the refused call
    left the three fields the earlier write landed, which is the same proof the span
    refusal gets from round_trip.
    """
    failures = 0
    _name, _span, struct, changes, setter, getter, _required = entry

    value = read_group(lib, handle, struct, getter)
    if value is None:
        return 1, 0
    value.debug_view = 6
    if getattr(lib, setter)(handle, ctypes.byref(value)) != MR_INVALID_ARGUMENT:
        print(f"abi_ctypes: FAIL {setter} accepted debug_view 6")
        return 1, 0
    refusal = last_error(lib)
    if refusal != VIEW_REFUSAL:
        print(f"abi_ctypes: FAIL the view refusal text changed: {refusal}")
        return 1, 1
    after = read_group(lib, handle, struct, getter)
    if after is None:
        return 1, 1
    for field, want in changes.items():
        got = getattr(after, field)
        if abs(float(got) - float(want)) > 1e-5:
            print(f"abi_ctypes: FAIL the refused view call moved {field}: asked {want:g}, "
                  f"read back {got:g}")
            failures += 1
    print(f"abi_ctypes: tier-b view refusal: {refusal}")
    return failures, 1


def selection_face(lib, handle):
    """The two string entries, on a request the scene has never been asked to resolve.

    mr_get_animation_selection reports what the host wrote rather than the clip a load
    picked, so this half of the group needs no clip-bearing fixture to prove the copy
    convention: the five guards run first, and the read that follows them is what shows
    a refused call wrote nothing -- including the truncated one, which lands seven of
    the fifteen bytes and answers with the out-of-memory code.
    """
    failures = 0

    if lib.mr_select_animation(handle, CLIP_PROBE_REQUEST) != MR_OK:
        print(f"abi_ctypes: FAIL mr_select_animation: {last_error(lib)}")
        return 1, 0

    probe = ctypes.create_string_buffer(SELECTION_CAPACITY)
    problems, refused = count_refusals(
        (("mr_select_animation", lib.mr_select_animation(None, b"0")),
         ("mr_select_animation", lib.mr_select_animation(handle, None)),
         ("mr_get_animation_selection",
          lib.mr_get_animation_selection(handle, None, SELECTION_CAPACITY)),
         ("mr_get_animation_selection",
          lib.mr_get_animation_selection(None, probe, SELECTION_CAPACITY)),
         ("mr_get_animation_selection", lib.mr_get_animation_selection(handle, probe, 0))))
    failures += problems

    full = ctypes.create_string_buffer(SELECTION_CAPACITY)
    if lib.mr_get_animation_selection(handle, full, SELECTION_CAPACITY) != MR_OK:
        print(f"abi_ctypes: FAIL mr_get_animation_selection: {last_error(lib)}")
        return failures + 1, refused
    short = ctypes.create_string_buffer(TRUNCATED_CAPACITY)
    result = lib.mr_get_animation_selection(handle, short, TRUNCATED_CAPACITY)
    if result != MR_OUT_OF_MEMORY:
        print(f"abi_ctypes: FAIL a {TRUNCATED_CAPACITY} byte buffer returned {result}, "
              f"the convention says {MR_OUT_OF_MEMORY}")
        failures += 1
    elif short.value != CLIP_PROBE_REQUEST[:TRUNCATED_CAPACITY - 1]:
        print(f"abi_ctypes: FAIL the short buffer was not truncated as given: {short.value!r}")
        failures += 1
    if full.value != CLIP_PROBE_REQUEST:
        print(f"abi_ctypes: FAIL a refused call moved the clip request: {full.value!r}")
        failures += 1
    asked = full.value.decode("utf-8", errors="replace")
    cut = short.value.decode("utf-8", errors="replace")
    print(f"abi_ctypes: tier-b: clip request round-tripped '{asked}' and truncated to '{cut}'")

    if lib.mr_select_animation(handle, b"") != MR_OK:
        print(f"abi_ctypes: FAIL clearing the clip request: {last_error(lib)}")
        return failures + 1, refused
    if lib.mr_get_animation_selection(handle, full, SELECTION_CAPACITY) != MR_OK:
        print(f"abi_ctypes: FAIL mr_get_animation_selection after the clear: {last_error(lib)}")
        return failures + 1, refused
    if full.value:
        print(f"abi_ctypes: FAIL an empty selection did not clear the request: {full.value!r}")
        failures += 1
    return failures, refused


def tier_b_swap(lib, handle, model: bytes):
    """The load tail that consumes the requests, on the resident-hit path.

    The same path text the descriptor handed over keys the same asset-registry entry,
    so the swap is adopted on the next frame rather than whenever a decoder finishes --
    which is what makes the wait below evidence rather than a race. Then every request
    the arm wrote has to be what the getters still report: the tail consumed them, and
    consuming a request does not clear it.
    """
    failures = 0

    if lib.mr_load_model(handle, model, -1) != MR_OK:
        print(f"abi_ctypes: FAIL mr_load_model: {last_error(lib)}")
        return 1
    if query_one(lib, "mr_is_pending_load", handle) != 1:
        print("abi_ctypes: FAIL the swap was not pending when it was queued")
        return 1
    ok, waited = wait_for_scene(lib, handle, "tier-b swap")
    if not ok:
        return 1
    for index in range(TIER_FRAMES):
        if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
            print(f"abi_ctypes: FAIL mr_begin_frame at frame {index} after the swap: "
                  f"{last_error(lib)}")
            return 1
    ready = query_one(lib, "mr_is_scene_ready", handle)
    failed = query_one(lib, "mr_load_failed", handle)
    stats = stats_snapshot(lib, handle)
    if stats is None:
        return 1
    if (ready, failed) != (1, 0):
        print(f"abi_ctypes: FAIL the swap left ready {ready}, failed {failed}")
        failures += 1
    if stats.draw_calls == 0 or stats.visible_primitives == 0:
        print("abi_ctypes: FAIL the swapped scene drew nothing")
        failures += 1
    print(f"abi_ctypes: tier-b: swap adopted in {waited} frame(s), draws "
          f"{stats.draw_calls}, visible {stats.visible_primitives}, batches {stats.batches}")
    return failures


def run_tier_b_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The five tier B groups, the string pair and the load tail (M8-01 batch E3).

    A tier B write is a request until a channel lands it. Two of those channels are per
    frame -- the pass gate that sizes the post targets and the debug view that replaces
    the lighting -- and the rest only run at the load tail, so this arm cannot stop at
    the round trip the tier A nine get away with. It writes, swaps, and reads the groups
    back: a tail that re-derived the members from the config the descriptor carried,
    instead of from what the host asked for afterwards, would show up in that read-back
    and nowhere else. No value here is asserted about pixels; the log lines the same
    tail prints are out/m8-03-verify.sh's, and they need a C host to name them.
    """
    failures = 0

    for name, span, struct, _changes, _setter, _getter, _required in _GROUP_TYPES_TIER_B:
        if ctypes.sizeof(struct) < span:
            # Appended fields may push the mirror past the V0 span (the header
            # keeps the anchor at the original last field so old hosts keep
            # working); a mirror SMALLER than the span is the real hazard.
            print(f"abi_ctypes: FAIL {name} mirrors to {ctypes.sizeof(struct)} byte(s), "
                  f"smaller than the header span {span}")
            failures += 1
    if failures:
        return failures

    # The clip-less showcase, the same string in the descriptor and the swap, and no
    # selection carried into the tail: this arm measures the request half of the ABI.
    model = asset_root + b"/assets/models/pbr_showcase.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1
    refused = 0
    by_name = {entry[0]: entry for entry in _GROUP_TYPES_TIER_B}
    try:
        ok, _waited = wait_for_scene(lib, handle, "tier-b")
        if not ok:
            return failures + 1
        for entry in _GROUP_TYPES_TIER_B:
            name, span, struct, changes, setter, getter, required = entry
            problems, count = round_trip(lib, handle, name, span, struct, changes,
                                         setter, getter, required)
            failures += problems
            refused += count
        problems, count = view_guard(lib, handle, by_name["MrOverlayParams"])
        failures += problems
        refused += count
        problems, count = selection_face(lib, handle)
        failures += problems
        refused += count
        failures += tier_b_swap(lib, handle, model)

        # The read-back, and only after it the tally: every field here is a request the
        # getters publish as written, so the create default reappearing would be the
        # tail forgetting that the host asked, not a value the renderer chose to ignore.
        if not failures:
            held = 0
            for entry in _GROUP_TYPES_TIER_B:
                _name, _span, struct, changes, _setter, getter, _required = entry
                value = read_group(lib, handle, struct, getter)
                if value is None:
                    failures += 1
                    break
                for field, want in changes.items():
                    got = getattr(value, field)
                    if abs(float(got) - float(want)) > 1e-5:
                        print(f"abi_ctypes: FAIL the swap moved {getter}.{field}: "
                              f"asked {want:g}, read back {got:g}")
                        failures += 1
                    held += 1
            selection = ctypes.create_string_buffer(SELECTION_CAPACITY)
            code = lib.mr_get_animation_selection(handle, selection, SELECTION_CAPACITY)
            if code != MR_OK:
                print(f"abi_ctypes: FAIL the post-swap selection read returned {code}")
                failures += 1
            elif selection.value:
                print("abi_ctypes: FAIL the swap moved the cleared clip request: "
                      f"{selection.value!r}")
                failures += 1
            if not failures:
                print(f"abi_ctypes: tier-b: after the swap {held} request field(s) across "
                      f"{len(_GROUP_TYPES_TIER_B)} group(s) held, the clip request stayed "
                      "cleared")
        print(f"abi_ctypes: tier-b size-first, value and null guards refused "
              f"{refused} call(s)")
    finally:
        # Destroy on every path: the ledger line the gate greps comes out of here.
        lib.mr_destroy(handle)
    if not failures:
        print(f"abi_ctypes: tier-b {len(_GROUP_TYPES_TIER_B)} group(s) round-tripped, "
              f"{TIER_FRAMES} frame(s) between write and read-back, tail consumed them")
    return failures


# The tier C group (M8-01 batch E4). The three sentences are the whole reason a host
# outside C can tell the gates of mr_set_pipeline_params apart: the entry answers with
# one status code for all of them, and the mirror of the enum is what makes the fourth
# name a refusal rather than a clamp.
FORWARD_PLUS_AUTO = 0
FORWARD_PLUS_ON = 1
FORWARD_PLUS_OFF = 2
WINDOW_REFUSAL = "mr_set_pipeline_params: no load window is open."
MODE_REFUSAL = ("mr_set_pipeline_params: forward_plus is not one of the three "
                "published modes.")
MSAA_REFUSAL = ("mr_set_pipeline_params: msaa is baked into the pipelines built at "
                "create.")

# The four fields that are requests. msaa is not one of them, and size is the host's
# own, so every comparison this arm makes is over these names.
PIPELINE_REQUESTS = ("screen_ao", "material_tier", "forward_plus", "gltf_lights")


def pipeline_write(lib, handle, entry, values):
    """One write of the group, from a struct the arm fills whole.

    Unlike round_trip, which changes the struct the getter returned, this builds the
    struct from the values it was handed: the tier C arm has to be able to offer a
    sample count of its own, including the zero the _INIT macro carries.
    """
    _name, span, struct, _changes, setter, _getter, _required = entry
    value = struct()
    value.size = span
    for field, asked in values.items():
        setattr(value, field, asked)
    return getattr(lib, setter)(handle, ctypes.byref(value))


def pipeline_state(lib, handle, entry):
    """The four requests as the library reports them, or None with the reason printed."""
    _name, _span, struct, _changes, _setter, getter, _required = entry
    value = read_group(lib, handle, struct, getter)
    if value is None:
        return None
    state = {field: getattr(value, field) for field in PIPELINE_REQUESTS}
    state["msaa"] = value.msaa
    return state


def held_states(state, want, where: str):
    """Did every request still say what the last accepted write asked for?"""
    failures = 0
    for field, asked in want.items():
        if state.get(field) != asked:
            print(f"abi_ctypes: FAIL {where} moved {field}: asked {asked}, read back "
                  f"{state.get(field)}")
            failures += 1
    return failures


def named_refusal(lib, handle, entry, values, want, where: str):
    """A refusal, and the sentence that names which gate answered it.

    mr_set_pipeline_params answers the same code for three gates, so the text is the
    evidence; the read-back after it is what separates a refusal that stored nothing
    from one that applied part of the struct on the way out.
    """
    failures = 0
    result = pipeline_write(lib, handle, entry, values)
    if result != MR_INVALID_ARGUMENT:
        print(f"abi_ctypes: FAIL {where}: mr_set_pipeline_params returned {result}, the "
              f"gate says {MR_INVALID_ARGUMENT}")
        return 1, 0
    refusal = last_error(lib)
    if refusal != want:
        print(f"abi_ctypes: FAIL the {where} refusal text changed: {refusal}")
        return 1, 1
    print(f"abi_ctypes: tier-c {where} refusal: {refusal}")
    return failures, 1


def tier_c_window(lib, handle, entry, model: bytes, want, where: str) -> int:
    """Queue the load that opens the window, prove it is open, and write inside it.

    The library publishes the queue as mr_is_pending_load, and a write the window does
    not accept is the bug this arm is here to find: a request stored between two draws
    would be read by a frame whose stages the last tail never built.
    """
    if lib.mr_load_model(handle, model, -1) != MR_OK:
        print(f"abi_ctypes: FAIL mr_load_model: {last_error(lib)}")
        return 1
    if query_one(lib, "mr_is_pending_load", handle) != 1:
        print(f"abi_ctypes: FAIL {where}: the queued load did not open a window")
        return 1
    result = pipeline_write(lib, handle, entry, want)
    if result != MR_OK:
        print(f"abi_ctypes: FAIL {where}: the open window returned {result}: "
              f"{last_error(lib)}")
        return 1
    return 0


def run_tier_c_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The one tier C group, its window and its two value gates (M8-01 batch E4).

    The window is a property of the library's load tail, not of the language the host is
    written in, so this arm walks the same states the C arm does: the shut window a scene
    on screen presents, the open one a queued load presents, and the two values the gates
    refuse inside either. The four requests flip from what the create path asked, because
    that answer is the only baseline a mirror can compare against without a header, and
    the second window restores them: out/m8-04-verify.sh captures the picture after this
    returns and requires the bytes of a run that never touched the group.
    """
    failures = 0

    for name, span, struct, _changes, _setter, _getter, _required in _GROUP_TYPES_TIER_C:
        if ctypes.sizeof(struct) < span:
            # Appended fields may push the mirror past the V0 span (the header
            # keeps the anchor at the original last field so old hosts keep
            # working); a mirror SMALLER than the span is the real hazard.
            print(f"abi_ctypes: FAIL {name} mirrors to {ctypes.sizeof(struct)} byte(s), "
                  f"smaller than the header span {span}")
            failures += 1
    if failures:
        return failures

    entry = _GROUP_TYPES_TIER_C[0]
    name, span, struct, _changes, setter, getter, _required = entry
    model = asset_root + b"/assets/models/pbr_showcase.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1
    refused = 0
    try:
        before = pipeline_state(lib, handle, entry)
        if before is None:
            return 1
        live = before["msaa"]
        # The flip of every request, and AUTO is the name the create path uses, so the
        # forced mode is the change this arm carries into the tail.
        want = {
            "screen_ao": 0 if before["screen_ao"] else 1,
            "material_tier": 0 if before["material_tier"] else 1,
            "forward_plus": FORWARD_PLUS_ON if before["forward_plus"] == FORWARD_PLUS_AUTO
            else FORWARD_PLUS_AUTO,
            "gltf_lights": 0 if before["gltf_lights"] else 1,
        }
        want["msaa"] = live
        shown = ", ".join(f"{field} {before[field]}" for field in ("msaa",) + PIPELINE_REQUESTS)
        print(f"abi_ctypes: {name}: {shown}")

        ok, _waited = wait_for_scene(lib, handle, "tier-c")
        if not ok:
            return 1
        # The scene is on screen with nothing in flight, which is the state the frozen
        # text calls "inside a frame": the write has to be refused, whole.
        problems, count = named_refusal(lib, handle, entry, want, WINDOW_REFUSAL, "window")
        failures += problems
        refused += count
        state = pipeline_state(lib, handle, entry)
        if state is None:
            failures += 1
        else:
            failures += held_states(state, before, "the refused window call")

        failures += tier_c_window(lib, handle, entry, model, want, "first")
        if failures:
            return failures
        state = pipeline_state(lib, handle, entry)
        if state is None:
            return 1
        failures += held_states(state, want, "the write the open window took")

        # Two refusals inside the same open window, so neither can be the window's. Each
        # offers a request the accepted write did not ask for, and the read-back after it
        # has to answer with what was accepted, not with what was refused.
        mixed = dict(want)
        mixed["screen_ao"] = before["screen_ao"]
        mixed["forward_plus"] = 3
        problems, count = named_refusal(lib, handle, entry, mixed, MODE_REFUSAL, "mode")
        failures += problems
        refused += count
        state = pipeline_state(lib, handle, entry)
        if state is None:
            failures += 1
        else:
            failures += held_states(state, want, "the refused fourth mode")

        # The struct a host that reached only for the _INIT macro hands over: msaa 0
        # matches no count the support probe can choose, and its four zeros ask for the
        # off side of three of the four requests.
        initial = {"msaa": 0, "screen_ao": 0, "material_tier": 0, "forward_plus": 0,
                   "gltf_lights": 0}
        problems, count = named_refusal(lib, handle, entry, initial, MSAA_REFUSAL, "msaa")
        failures += problems
        refused += count
        state = pipeline_state(lib, handle, entry)
        if state is None:
            failures += 1
        else:
            failures += held_states(state, want, "the refused sample count")

        # The tail builds with what the window stored, and the frame after it draws with
        # what the tail built.
        ok, waited = wait_for_scene(lib, handle, "tier-c swap")
        if not ok:
            return 1
        for index in range(TIER_FRAMES):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index} after the tier-c "
                      f"swap: {last_error(lib)}")
                return 1
        ready = query_one(lib, "mr_is_scene_ready", handle)
        failed = query_one(lib, "mr_load_failed", handle)
        stats = stats_snapshot(lib, handle)
        if stats is None:
            return 1
        if (ready, failed) != (1, 0):
            print(f"abi_ctypes: FAIL the tier-c swap left ready {ready}, failed {failed}")
            failures += 1
        if stats.draw_calls == 0 or stats.visible_primitives == 0:
            print("abi_ctypes: FAIL the tail built stages for a scene that draws nothing")
            failures += 1
        state = pipeline_state(lib, handle, entry)
        if state is None:
            failures += 1
        else:
            failures += held_states(state, want, "the tail that consumed the requests")
        print(f"abi_ctypes: tier-c: swap adopted in {waited} frame(s), draws "
              f"{stats.draw_calls}, visible {stats.visible_primitives}, batches "
              f"{stats.batches}")

        # The window is shut again, so the restore needs its own load -- and the run ends
        # where the create path left it, which is what lets the gate's pixels match.
        restore = dict(before)
        problems, count = named_refusal(lib, handle, entry, restore, WINDOW_REFUSAL,
                                        "restore window")
        failures += problems
        refused += count
        failures += tier_c_window(lib, handle, entry, model, restore, "second")
        if failures:
            return failures
        ok, waited = wait_for_scene(lib, handle, "tier-c restore")
        if not ok:
            return 1
        for index in range(TIER_FRAMES):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index} after the tier-c "
                      f"restore: {last_error(lib)}")
                return 1
        state = pipeline_state(lib, handle, entry)
        if state is None:
            failures += 1
        else:
            failures += held_states(state, before, "the second tail")
        print(f"abi_ctypes: tier-c: the second window restored {len(PIPELINE_REQUESTS)} "
              f"request field(s) at msaa {live}, {waited} frame(s)")

        # The guards, none of which needs a window: a struct one short of the span, a
        # null struct on both directions and a null handle on both.
        tiny = struct()
        tiny.size = span - 1
        problems, count = count_refusals((
            (setter, getattr(lib, setter)(handle, ctypes.byref(tiny))),
            (setter, getattr(lib, setter)(handle, None)),
            (setter, getattr(lib, setter)(None, ctypes.byref(struct()))),
            (getter, getattr(lib, getter)(None, ctypes.byref(struct()))),
            (getter, getattr(lib, getter)(handle, None)),
        ))
        failures += problems
        refused += count
        print(f"abi_ctypes: tier-c window, value and size-first guards refused {refused} "
              "call(s)")

        # The picture the gate compares is taken here, after the second tail restored
        # every request: a byte that moved would mean a stage the create path never
        # asked for was still being drawn.
        if args.capture:
            target = Path(args.capture)
            target.parent.mkdir(parents=True, exist_ok=True)
            result = lib.mr_capture(handle, str(target).encode("utf-8"))
            if result != MR_OK:
                print(f"abi_ctypes: FAIL mr_capture -> {result}: {last_error(lib)}")
                failures += 1
            elif not target.is_file() or target.stat().st_size == 0:
                print(f"abi_ctypes: FAIL {target} was not written")
                failures += 1
            else:
                print(f"abi_ctypes: captured {target} ({target.stat().st_size} bytes)")
    finally:
        # Destroy on every path: the ledger line the gate greps comes out of here.
        lib.mr_destroy(handle)
    if not failures:
        print(f"abi_ctypes: tier-c {name} window-gated write round-tripped through "
              f"{len(PIPELINE_REQUESTS)} request field(s), two tails built and rebuilt "
              "them")
    return failures



def run_full_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    failures = 0
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir)
    if desc.size != 64 or MrDescFull.shader_dir.offset != 56:
        print(f"abi_ctypes: FAIL the full mirror is {desc.size} bytes with shader_dir at "
              f"{MrDescFull.shader_dir.offset}")
        return 1
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return 1
    try:
        for index in range(args.frames):
            result = lib.mr_begin_frame(handle, 1.0 / 60.0)
            if result != 0:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index} -> {result}: "
                      f"{last_error(lib)}")
                failures += 1
                break
        if args.capture:
            target = Path(args.capture)
            target.parent.mkdir(parents=True, exist_ok=True)
            result = lib.mr_capture(handle, str(target).encode("utf-8"))
            if result != 0:
                print(f"abi_ctypes: FAIL mr_capture -> {result}: {last_error(lib)}")
                failures += 1
            elif not target.is_file() or target.stat().st_size == 0:
                print(f"abi_ctypes: FAIL {target} was not written")
                failures += 1
            else:
                print(f"abi_ctypes: captured {target} ({target.stat().st_size} bytes)")
    finally:
        # Destroy on every path: the ledger line the gate greps comes out of here.
        lib.mr_destroy(handle)
    if not failures:
        print(f"abi_ctypes: full layout ran {args.frames} frame(s), shader_dir honoured")
    return failures


def run_world_sources_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """Runtime world sources of M7-06.

    minimal_cube.glb is the single-source baseline; lights_showcase.glb is added
    as the second source. The arm checks the stable ids, the node ranges, the
    generation bump, the refusals, and -- when a capture path is given -- that
    the add moves the picture and the remove restores it byte for byte.
    """
    failures = 0
    refusals = 0

    def refuse(entry: str, call, want: int, text_want: str) -> int:
        nonlocal refusals
        got = call()
        message = last_error(lib)
        if got != want or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {want} {text_want!r}")
            return 1
        refusals += 1
        return 0

    failures += refuse(
        "mr_world_load_add",
        lambda: lib.mr_world_load_add(None, b"x", ctypes.byref(ctypes.c_uint32(0))),
        MR_INVALID_ARGUMENT, "mr_world_load_add: renderer is null.")
    failures += refuse(
        "mr_world_load_remove",
        lambda: lib.mr_world_load_remove(None, 0),
        MR_INVALID_ARGUMENT, "mr_world_load_remove: renderer is null.")
    failures += refuse(
        "mr_world_source_count",
        lambda: lib.mr_world_source_count(None, ctypes.byref(ctypes.c_uint32(0))),
        MR_INVALID_ARGUMENT, "mr_world_source_count: renderer is null.")
    failures += refuse(
        "mr_world_source_info",
        lambda: lib.mr_world_source_info(None, 0, ctypes.byref(MrWorldSourceInfo())),
        MR_INVALID_ARGUMENT, "mr_world_source_info: renderer is null.")

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return failures + 1

    def generation():
        value = ctypes.c_uint64(0)
        if lib.mr_world_generation(handle, ctypes.byref(value)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_world_generation: {last_error(lib)}")
            return None
        return value.value

    def source_count():
        value = ctypes.c_uint32(0)
        if lib.mr_world_source_count(handle, ctypes.byref(value)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_world_source_count: {last_error(lib)}")
            return None
        return value.value

    def source_info(source_id: int):
        record = MrWorldSourceInfo()
        record.size = ctypes.sizeof(MrWorldSourceInfo)
        if lib.mr_world_source_info(handle, source_id, ctypes.byref(record)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_world_source_info({source_id}): "
                  f"{last_error(lib)}")
            return None
        return record

    def blank_info():
        record = MrWorldSourceInfo()
        record.size = ctypes.sizeof(MrWorldSourceInfo)
        return record

    def wait_generation(before: int):
        for index in range(WAIT_FRAMES):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return None
            ready = query_one(lib, "mr_is_scene_ready", handle)
            pending = query_one(lib, "mr_is_pending_load", handle)
            if ready == 1 and pending == 0:
                current = generation()
                if current is not None and current != before:
                    return current
        print(f"abi_ctypes: FAIL the world edit did not adopt within "
              f"{WAIT_FRAMES} frame(s)")
        return None

    def shoot(suffix: str):
        if not args.capture:
            return None
        base = Path(args.capture)
        target = base.with_name(f"{base.stem}-{suffix}{base.suffix}")
        target.parent.mkdir(parents=True, exist_ok=True)
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL mr_capture -> {target}: {last_error(lib)}")
            return None
        print(f"abi_ctypes: world-sources: captured {target} "
              f"({target.stat().st_size} bytes)")
        return target

    try:
        # Before the first adopt the two reads refuse with the window text.
        failures += refuse(
            "mr_world_source_count",
            lambda: lib.mr_world_source_count(
                handle, ctypes.byref(ctypes.c_uint32(0))),
            MR_UNAVAILABLE, "mr_world_source_count: the scene is not ready.")
        failures += refuse(
            "mr_world_source_info",
            lambda: lib.mr_world_source_info(
                handle, 0, ctypes.byref(blank_info())),
            MR_UNAVAILABLE, "mr_world_source_info: the scene is not ready.")

        ok, waited = wait_for_scene(lib, handle, "world-sources")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: world-sources: the scene arrived after {waited} frame(s)")

        first_generation = generation()
        if first_generation is None:
            return failures + 1
        if source_count() != 1:
            print(f"abi_ctypes: FAIL the single-source world reports "
                  f"{source_count()} source(s)")
            failures += 1
        first = source_info(0)
        if first is None or first.id != 0 or first.first_node != 0 or first.node_count == 0:
            print(f"abi_ctypes: FAIL the first source record is wrong")
            failures += 1
        elif first.node_count != 1:
            print(f"abi_ctypes: FAIL minimal_cube reports {first.node_count} node(s)")
            failures += 1
        baseline = shoot("base")

        failures += refuse(
            "mr_world_load_add?out",
            lambda: lib.mr_world_load_add(handle, model, None),
            MR_INVALID_ARGUMENT, "mr_world_load_add: out_source_id is null.")
        failures += refuse(
            "mr_world_load_add?null",
            lambda: lib.mr_world_load_add(handle, None, ctypes.byref(ctypes.c_uint32(0))),
            MR_INVALID_ARGUMENT, "mr_world_load_add: path is null or empty.")
        failures += refuse(
            "mr_world_load_add?empty",
            lambda: lib.mr_world_load_add(handle, b"", ctypes.byref(ctypes.c_uint32(0))),
            MR_INVALID_ARGUMENT, "mr_world_load_add: path is null or empty.")
        failures += refuse(
            "mr_world_source_info?null",
            lambda: lib.mr_world_source_info(handle, 0, None),
            MR_INVALID_ARGUMENT, "mr_world_source_info: params is null.")
        short = MrWorldSourceInfo()
        short.size = 4
        failures += refuse(
            "mr_world_source_info?size",
            lambda: lib.mr_world_source_info(handle, 0, ctypes.byref(short)),
            MR_INVALID_ARGUMENT,
            "mr_world_source_info: struct size is below the v0 layout size.")
        failures += refuse(
            "mr_world_source_count?out",
            lambda: lib.mr_world_source_count(handle, None),
            MR_INVALID_ARGUMENT, "mr_world_source_count: out is null.")

        second = ctypes.c_uint32(0)
        addedPath = asset_root + b"/assets/models/lights_showcase.glb"
        if lib.mr_world_load_add(handle, addedPath, ctypes.byref(second)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_world_load_add: {last_error(lib)}")
            return failures + 1
        if second.value != 1:
            print(f"abi_ctypes: FAIL the second source id is {second.value}, wanted 1")
            failures += 1
        failures += refuse(
            "mr_world_load_add?pending",
            lambda: lib.mr_world_load_add(
                handle, addedPath, ctypes.byref(ctypes.c_uint32(0))),
            MR_UNAVAILABLE,
            "mr_world_load_add: the scene is not ready or a load is pending.")

        second_generation = wait_generation(first_generation)
        if second_generation is None:
            return failures + 1
        if source_count() != 2:
            print(f"abi_ctypes: FAIL the two-source world reports "
                  f"{source_count()} source(s)")
            failures += 1
        second_info = source_info(1)
        if (second_info is None or second_info.id != 1 or
                second_info.first_node != first.node_count or
                second_info.node_count == 0):
            print("abi_ctypes: FAIL the second source record is wrong")
            failures += 1
        grown = shoot("added")

        failures += refuse(
            "mr_world_source_info?unknown",
            lambda: lib.mr_world_source_info(
                handle, 99, ctypes.byref(blank_info())),
            MR_INVALID_ARGUMENT,
            "mr_world_source_info: source is not in the world.")
        failures += refuse(
            "mr_world_load_remove?unknown",
            lambda: lib.mr_world_load_remove(handle, 99),
            MR_INVALID_ARGUMENT,
            "mr_world_load_remove: source is not in the world.")

        if lib.mr_world_load_remove(handle, 1) != MR_OK:
            print(f"abi_ctypes: FAIL mr_world_load_remove(1): {last_error(lib)}")
            return failures + 1
        failures += refuse(
            "mr_world_load_remove?pending",
            lambda: lib.mr_world_load_remove(handle, 0),
            MR_UNAVAILABLE,
            "mr_world_load_remove: the scene is not ready or a load is pending.")
        third_generation = wait_generation(second_generation)
        if third_generation is None:
            return failures + 1
        if source_count() != 1:
            print(f"abi_ctypes: FAIL the restored world reports "
                  f"{source_count()} source(s)")
            failures += 1
        restored = shoot("restored")

        failures += refuse(
            "mr_world_load_remove?last",
            lambda: lib.mr_world_load_remove(handle, 0),
            MR_INVALID_ARGUMENT,
            "mr_world_load_remove: the last source cannot be removed.")

        if baseline is not None and grown is not None and restored is not None:
            if baseline.read_bytes() == grown.read_bytes():
                print("abi_ctypes: FAIL adding a source did not move the picture")
                failures += 1
            if baseline.read_bytes() != restored.read_bytes():
                print("abi_ctypes: FAIL removing it did not restore the baseline")
                failures += 1
    finally:
        lib.mr_destroy(handle)

    print(f"abi_ctypes: world-sources: the ids, ranges and generation held, "
          f"{refusals} call(s) refused")
    return failures


MR_TICK_STEP = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.POINTER(MrTickContext))


def _tick_params(step: float, cap: int) -> MrTickParams:
    params = MrTickParams()
    params.size = MR_TICK_PARAMS_V0_SIZE
    params.fixed_dt_seconds = step
    params.max_ticks_per_frame = cap
    return params


def run_ticks_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The fixed-step face of M9-01.

    The layout checks come first, because a mirror that disagrees with the header
    reads the wrong bytes before anything else can be blamed. The renderer half
    then proves the three answers the freeze names: the default per-frame path
    does not move the counter, a 10 ms step divides a 50 ms delta into five
    ticks, and a register or unregister requested from inside a step lands only
    at the end of the frame. The cap, the range refusals and the frozen refusal
    texts close the arm.
    """
    failures = 0

    for label, got, want in (
        ("MrTickParams sizeof", ctypes.sizeof(MrTickParams), 24),
        ("MrTickParams.fixed_dt_seconds offset", MrTickParams.fixed_dt_seconds.offset, 4),
        ("MrTickParams.max_ticks_per_frame offset", MrTickParams.max_ticks_per_frame.offset, 8),
        ("MrTickParams.reserved offset", MrTickParams.reserved.offset, 12),
        ("MrTickParams.seed offset", MrTickParams.seed.offset, 16),
        ("MR_TICK_PARAMS_V0_SIZE", MR_TICK_PARAMS_V0_SIZE, 24),
        ("MrTickContext sizeof", ctypes.sizeof(MrTickContext), 32),
        ("MrTickContext.world_generation offset", MrTickContext.world_generation.offset, 4),
        ("MrTickContext.tick_index offset", MrTickContext.tick_index.offset, 8),
        ("MrTickContext.seed offset", MrTickContext.seed.offset, 16),
        ("MrTickContext.fixed_dt_seconds offset", MrTickContext.fixed_dt_seconds.offset, 24),
        ("MR_TICK_CONTEXT_V0_SIZE", MR_TICK_CONTEXT_V0_SIZE, 28),
        ("MrSystemDesc sizeof", ctypes.sizeof(MrSystemDesc), 24),
        ("MrSystemDesc.step offset", MrSystemDesc.step.offset, 8),
        ("MrSystemDesc.user offset", MrSystemDesc.user.offset, 16),
        ("MR_SYSTEM_DESC_V0_SIZE", MR_SYSTEM_DESC_V0_SIZE, 24),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    refusals = 0

    def refuse(entry: str, call, text_want: str) -> int:
        nonlocal refusals
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        refusals += 1
        return 0

    def expect(condition: bool, text: str) -> None:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL ticks: {text}")
            failures += 1

    failures += refuse("mr_set_tick_params?null",
        lambda: lib.mr_set_tick_params(None, None),
        "mr_set_tick_params: renderer is null.")
    failures += refuse("mr_get_tick_params?null",
        lambda: lib.mr_get_tick_params(None, None),
        "mr_get_tick_params: renderer is null.")
    failures += refuse("mr_system_register?null",
        lambda: lib.mr_system_register(None, None, None),
        "mr_system_register: renderer is null.")
    failures += refuse("mr_system_unregister?null",
        lambda: lib.mr_system_unregister(None, 1),
        "mr_system_unregister: renderer is null.")
    failures += refuse("mr_tick_count?null",
        lambda: lib.mr_tick_count(None, None),
        "mr_tick_count: renderer is null.")

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescRetain()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL mr_create: {last_error(lib)}")
        return failures + 1

    def frames(count: int, dt: float = 1.0 / 60.0) -> bool:
        for index in range(count):
            if lib.mr_begin_frame(handle, dt) != MR_OK:
                print(f"abi_ctypes: FAIL mr_begin_frame at frame {index}: "
                      f"{last_error(lib)}")
                return False
        return True

    def tick_count() -> int | None:
        value = ctypes.c_uint64(0xFFFFFFFFFFFFFFFF)
        if lib.mr_tick_count(handle, ctypes.byref(value)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_tick_count: {last_error(lib)}")
            return None
        return value.value

    def write_tick_params(step: float, cap: int, seed: int = 0) -> bool:
        params = MrTickParams()
        params.size = MR_TICK_PARAMS_V0_SIZE
        params.fixed_dt_seconds = step
        params.max_ticks_per_frame = cap
        params.seed = seed
        if lib.mr_set_tick_params(handle, ctypes.byref(params)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_set_tick_params: {last_error(lib)}")
            return False
        return True

    def read_tick_params():
        params = MrTickParams()
        params.size = MR_TICK_PARAMS_V0_SIZE
        if lib.mr_get_tick_params(handle, ctypes.byref(params)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_get_tick_params: {last_error(lib)}")
            return None
        return params

    try:
        ok, waited = wait_for_scene(lib, handle, "ticks")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: ticks: the scene arrived after {waited} frame(s)")

        stored = read_tick_params()
        if stored is None:
            return failures + 1
        expect(
            stored.fixed_dt_seconds == 0.0
            and stored.max_ticks_per_frame == 8
            and stored.seed == 0,
            "the stored defaults are not fixed_dt 0 / cap 8 / seed 0")
        expect(tick_count() == 0, "a fresh session did not report zero ticks")
        if not frames(3):
            return failures + 1
        expect(tick_count() == 0, "the per-frame path moved the tick count")

        short = MrTickParams()
        short.size = MR_TICK_PARAMS_V0_SIZE - 1
        short.fixed_dt_seconds = 0.01
        short.max_ticks_per_frame = 8
        failures += refuse("mr_set_tick_params?short",
            lambda: lib.mr_set_tick_params(handle, ctypes.byref(short)),
            "mr_set_tick_params: struct size is below the v0 layout size.")
        failures += refuse("mr_get_tick_params?short",
            lambda: lib.mr_get_tick_params(handle, ctypes.byref(short)),
            "mr_get_tick_params: struct size is below the v0 layout size.")
        failures += refuse("mr_set_tick_params?step-small",
            lambda: lib.mr_set_tick_params(handle, ctypes.byref(_tick_params(0.0005, 8))),
            "mr_set_tick_params: fixed_dt_seconds must be 0 or within [0.001, 0.1] "
            "and max_ticks_per_frame within 1..64.")
        failures += refuse("mr_set_tick_params?step-large",
            lambda: lib.mr_set_tick_params(handle, ctypes.byref(_tick_params(0.11, 8))),
            "mr_set_tick_params: fixed_dt_seconds must be 0 or within [0.001, 0.1] "
            "and max_ticks_per_frame within 1..64.")
        failures += refuse("mr_set_tick_params?cap-zero",
            lambda: lib.mr_set_tick_params(handle, ctypes.byref(_tick_params(0.01, 0))),
            "mr_set_tick_params: fixed_dt_seconds must be 0 or within [0.001, 0.1] "
            "and max_ticks_per_frame within 1..64.")
        failures += refuse("mr_set_tick_params?cap-high",
            lambda: lib.mr_set_tick_params(handle, ctypes.byref(_tick_params(0.01, 65))),
            "mr_set_tick_params: fixed_dt_seconds must be 0 or within [0.001, 0.1] "
            "and max_ticks_per_frame within 1..64.")

        bad_desc = MrSystemDesc()
        bad_desc.size = MR_SYSTEM_DESC_V0_SIZE - 1
        failures += refuse("mr_system_register?short",
            lambda: lib.mr_system_register(
                handle, ctypes.byref(bad_desc), ctypes.byref(ctypes.c_uint32())),
            "mr_system_register: struct size is below the v0 layout size.")
        no_step = MrSystemDesc()
        no_step.size = MR_SYSTEM_DESC_V0_SIZE
        failures += refuse("mr_system_register?step",
            lambda: lib.mr_system_register(
                handle, ctypes.byref(no_step), ctypes.byref(ctypes.c_uint32())),
            "mr_system_register: step is null.")
        no_step_cb = MR_TICK_STEP(lambda user, context: None)
        no_step.step = ctypes.cast(no_step_cb, ctypes.c_void_p)
        failures += refuse("mr_system_register?out",
            lambda: lib.mr_system_register(handle, ctypes.byref(no_step), None),
            "mr_system_register: out is null.")
        failures += refuse("mr_system_unregister?unknown",
            lambda: lib.mr_system_unregister(handle, 999),
            "mr_system_unregister: system is not registered.")
        failures += refuse("mr_tick_count?out",
            lambda: lib.mr_tick_count(handle, None),
            "mr_tick_count: out is null.")

        if not write_tick_params(0.01, 8, 0x0123456789ABCDEF):
            return failures + 1
        stored = read_tick_params()
        if stored is None:
            return failures + 1
        expect(
            abs(stored.fixed_dt_seconds - 0.01) < 1e-6
            and stored.max_ticks_per_frame == 8
            and stored.seed == 0x0123456789ABCDEF,
            "the tick parameters did not round-trip")
        expect(tick_count() == 0, "writing the parameters ticked by itself")
        if not frames(1, 0.05):
            return failures + 1
        expect(tick_count() == 5, f"50 ms at 10 ms did not make 5 ticks ({tick_count()})")

        generation = ctypes.c_uint64(0)
        if lib.mr_world_generation(handle, ctypes.byref(generation)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_world_generation: {last_error(lib)}")
            return failures + 1

        order = []
        contexts = []
        a_calls = 0
        b_calls = 0
        c_calls = 0
        id_a = ctypes.c_uint32(0)
        id_b = ctypes.c_uint32(0)
        id_c = ctypes.c_uint32(0)

        def step_c(user, context):
            nonlocal c_calls
            c_calls += 1
            order.append("c")

        cb_c = MR_TICK_STEP(step_c)
        desc_c = MrSystemDesc()
        desc_c.size = MR_SYSTEM_DESC_V0_SIZE
        desc_c.step = ctypes.cast(cb_c, ctypes.c_void_p)

        def step_b(user, context):
            nonlocal b_calls
            b_calls += 1
            order.append("b")

        cb_b = MR_TICK_STEP(step_b)
        desc_b = MrSystemDesc()
        desc_b.size = MR_SYSTEM_DESC_V0_SIZE
        desc_b.step = ctypes.cast(cb_b, ctypes.c_void_p)

        def step_a(user, context):
            nonlocal a_calls
            a_calls += 1
            order.append("a")
            entry = context.contents
            contexts.append(
                (entry.size, entry.tick_index, entry.seed, entry.fixed_dt_seconds,
                 entry.world_generation))
            if a_calls == 1:
                if lib.mr_system_register(
                        handle, ctypes.byref(desc_c), ctypes.byref(id_c)) != MR_OK:
                    order.append("register-failed")
            if a_calls == 2:
                if lib.mr_system_unregister(handle, id_b.value) != MR_OK:
                    order.append("unregister-failed")

        cb_a = MR_TICK_STEP(step_a)
        desc_a = MrSystemDesc()
        desc_a.size = MR_SYSTEM_DESC_V0_SIZE
        desc_a.step = ctypes.cast(cb_a, ctypes.c_void_p)
        if lib.mr_system_register(handle, ctypes.byref(desc_a), ctypes.byref(id_a)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_system_register(a): {last_error(lib)}")
            return failures + 1
        if lib.mr_system_register(handle, ctypes.byref(desc_b), ctypes.byref(id_b)) != MR_OK:
            print(f"abi_ctypes: FAIL mr_system_register(b): {last_error(lib)}")
            return failures + 1
        expect(id_a.value != 0 and id_b.value == id_a.value + 1,
            f"the ids are not monotonic from 1 ({id_a.value}, {id_b.value})")

        base = tick_count()
        if base is None:
            return failures + 1
        if not frames(1, 0.02):
            return failures + 1
        expect(a_calls == 2 and b_calls == 2 and c_calls == 0,
            f"the first frame called a={a_calls} b={b_calls} c={c_calls}, "
            "wanted 2/2/0 (registration deferred)")
        expect(order == ["a", "b", "a", "b"],
            f"the in-tick order was {order}, wanted a/b twice")
        if not frames(1, 0.02):
            return failures + 1
        expect(a_calls == 4 and b_calls == 2 and c_calls == 2,
            f"the second frame called a={a_calls} b={b_calls} c={c_calls}, "
            "wanted 4/2/2 (removal deferred)")
        expect(order == ["a", "b", "a", "b", "a", "c", "a", "c"],
            f"the deferral order was {order}")
        expect(all(context[0] == 32 for context in contexts),
            "a tick context did not carry its 32-byte size")
        expect(all(context[1] == base + index for index, context in enumerate(contexts)),
            "the tick indices are not 0-based and monotonic")
        expect(all(context[2] == 0x0123456789ABCDEF for context in contexts),
            "the seed was not passed through unchanged")
        expect(all(abs(context[3] - 0.01) < 1e-6 for context in contexts),
            "the step length was not passed through unchanged")
        expect(all(context[4] == (generation.value & 0xFFFFFFFF) for context in contexts),
            "the world generation in the context does not match mr_world_generation")

        if lib.mr_system_unregister(handle, id_a.value) != MR_OK:
            print(f"abi_ctypes: FAIL mr_system_unregister(a): {last_error(lib)}")
            failures += 1
        if lib.mr_system_unregister(handle, id_c.value) != MR_OK:
            print(f"abi_ctypes: FAIL mr_system_unregister(c): {last_error(lib)}")
            failures += 1

        def step_noop(user, context):
            pass

        cb_noop = MR_TICK_STEP(step_noop)
        noop = MrSystemDesc()
        noop.size = MR_SYSTEM_DESC_V0_SIZE
        noop.step = ctypes.cast(cb_noop, ctypes.c_void_p)
        ids = []
        for _index in range(64):
            out = ctypes.c_uint32(0)
            if lib.mr_system_register(handle, ctypes.byref(noop), ctypes.byref(out)) != MR_OK:
                print(f"abi_ctypes: FAIL the table stopped at {len(ids)}: {last_error(lib)}")
                break
            ids.append(out.value)
        expect(len(ids) == 64, f"the table holds {len(ids)} systems, wanted 64")
        expect(all(ids[index] == ids[0] + index for index in range(len(ids))),
            "the ids are not monotonic across the cap")
        failures += refuse("mr_system_register?cap",
            lambda: lib.mr_system_register(
                handle, ctypes.byref(noop), ctypes.byref(ctypes.c_uint32())),
            "mr_system_register: the system table already holds the maximum of 64 systems.")
        for system in ids:
            if lib.mr_system_unregister(handle, system) != MR_OK:
                print(f"abi_ctypes: FAIL mr_system_unregister({system}): {last_error(lib)}")
                failures += 1

        if not write_tick_params(0.0, 8):
            return failures + 1
        stopped = tick_count()
        if not frames(1):
            return failures + 1
        expect(tick_count() == stopped, "fixed_dt 0 did not restore the per-frame path")

        print(f"abi_ctypes: ticks: per-frame default held, 5 steps per 50 ms, "
              f"deferral and cap held, {refusals} call(s) refused")
    finally:
        lib.mr_destroy(handle)

    return failures


def run_structure_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The four runtime structural edits through the C face (M17-01).

    One renderer lifetime on the static cube: add an empty grouping node,
    duplicate the cube beside it, move the duplicate under the grouping node,
    translate the group (the duplicate follows because reparent kept its local
    TRS), then remove the duplicate and the group and prove the picture is back
    to the baseline. A second lifetime on the morph showcase proves the
    static-only refusal. Captures are compared as bytes; the world generation
    must not move across any edit.
    """
    failures = 0

    def frame(handle, count=1):
        for _ in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                raise SystemExit(f"structure: mr_begin_frame failed: {last_error(lib)}")

    def node_info(handle, index):
        info = MrNodeInfo()
        info.size = ctypes.sizeof(info)
        if lib.mr_scene_node_info(handle, index, ctypes.byref(info)) != MR_OK:
            raise SystemExit(f"structure: node_info({index}): {last_error(lib)}")
        return info

    def stats(handle):
        value = MrSceneStats()
        value.size = ctypes.sizeof(value)
        if lib.mr_scene_stats(handle, ctypes.byref(value)) != MR_OK:
            raise SystemExit(f"structure: scene_stats: {last_error(lib)}")
        return value

    def capture(handle, name):
        path = ROOT / "out" / name
        if lib.mr_capture(handle, str(path).encode("utf-8")) != MR_OK:
            raise SystemExit(f"structure: capture {name}: {last_error(lib)}")
        return path.read_bytes()

    def generation(handle):
        out = ctypes.c_uint64(0)
        if lib.mr_world_generation(handle, ctypes.byref(out)) != MR_OK:
            raise SystemExit(f"structure: world generation: {last_error(lib)}")
        return out.value

    model = asset_root + b"/assets/models/minimal_cube.glb"
    desc = MrDescRetain()
    fill(desc, args, asset_root, shader_dir, model)
    desc.retain_geometry = 1
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL structure mr_create: {last_error(lib)}")
        return 1
    try:
        ok, _waited = wait_for_scene(lib, handle, "structure")
        if not ok:
            return 1
        frame(handle, 3)
        count0 = query_one(lib, "mr_entity_count", handle)
        visible0 = stats(handle).visible_primitives
        generation0 = generation(handle)
        baseline = capture(handle, "m17-01-abi-base.bmp")

        group = ctypes.c_uint32(0xFFFFFFFF)
        code = lib.mr_entity_add(handle, MR_ENTITY_INDEX_NONE, ctypes.byref(group))
        if code != MR_OK:
            print(f"abi_ctypes: FAIL structure add: {last_error(lib)}")
            return 1
        frame(handle, 2)
        if query_one(lib, "mr_entity_count", handle) != count0 + 1:
            print("abi_ctypes: FAIL structure add did not grow the node table")
            failures += 1
        if node_info(handle, group.value).flags & 1 == 0:
            print("abi_ctypes: FAIL structure add produced a node not in the scene")
            failures += 1

        duplicate = ctypes.c_uint32(0xFFFFFFFF)
        code = lib.mr_entity_duplicate(handle, 0, ctypes.byref(duplicate))
        if code != MR_OK:
            print(f"abi_ctypes: FAIL structure duplicate: {last_error(lib)}")
            return 1
        frame(handle, 2)
        if query_one(lib, "mr_entity_count", handle) != count0 + 2:
            print("abi_ctypes: FAIL structure duplicate did not grow the node table")
            failures += 1
        if stats(handle).visible_primitives <= visible0:
            print("abi_ctypes: FAIL structure duplicate did not add a visible primitive")
            failures += 1
        # The copy lands exactly on the source; move it before comparing pixels.
        offset = MrEntityTransform()
        offset.size = ctypes.sizeof(offset)
        offset.translation[0] = 2.0
        offset.rotation[3] = 1.0
        offset.scale[0] = 1.0
        offset.scale[1] = 1.0
        offset.scale[2] = 1.0
        if lib.mr_entity_set_transform(handle, duplicate.value, ctypes.byref(offset)) != MR_OK:
            print(f"abi_ctypes: FAIL structure duplicate transform: {last_error(lib)}")
            return 1
        frame(handle, 2)
        duplicated = capture(handle, "m17-01-abi-duplicate.bmp")
        if duplicated == baseline:
            print("abi_ctypes: FAIL structure duplicate produced the baseline picture")
            failures += 1

        code = lib.mr_entity_reparent(handle, duplicate.value, group.value)
        if code != MR_OK:
            print(f"abi_ctypes: FAIL structure reparent: {last_error(lib)}")
            return 1
        frame(handle, 2)
        if node_info(handle, duplicate.value).parent != group.value:
            print("abi_ctypes: FAIL structure reparent did not move the parent")
            failures += 1

        moved = MrEntityTransform()
        moved.size = ctypes.sizeof(moved)
        moved.translation[0] = 1.5
        moved.rotation[3] = 1.0
        moved.scale[0] = 1.0
        moved.scale[1] = 1.0
        moved.scale[2] = 1.0
        if lib.mr_entity_set_transform(handle, group.value, ctypes.byref(moved)) != MR_OK:
            print(f"abi_ctypes: FAIL structure group transform: {last_error(lib)}")
            return 1
        frame(handle, 2)
        shifted = capture(handle, "m17-01-abi-shifted.bmp")
        if shifted == duplicated:
            print("abi_ctypes: FAIL structure reparent did not follow the new parent")
            failures += 1

        if lib.mr_entity_remove(handle, duplicate.value) != MR_OK:
            print(f"abi_ctypes: FAIL structure remove: {last_error(lib)}")
            return 1
        frame(handle, 2)
        if node_info(handle, duplicate.value).flags & 1 != 0:
            print("abi_ctypes: FAIL structure remove left the node in the scene")
            failures += 1
        if query_one(lib, "mr_entity_count", handle) != count0 + 2:
            print("abi_ctypes: FAIL structure remove compacted the node table")
            failures += 1
        removed = capture(handle, "m17-01-abi-removed.bmp")
        if removed != baseline:
            print("abi_ctypes: FAIL structure remove did not restore the picture")
            failures += 1

        if lib.mr_entity_remove(handle, group.value) != MR_OK:
            print(f"abi_ctypes: FAIL structure remove group: {last_error(lib)}")
            return 1
        frame(handle, 2)
        if generation(handle) != generation0:
            print("abi_ctypes: FAIL structure edit moved the world generation")
            failures += 1
        if not failures:
            print(f"abi_ctypes: structure: add / duplicate / reparent / remove held, "
                  f"nodes {count0} -> {count0 + 2}, visible primitives "
                  f"{visible0} -> {stats(handle).visible_primitives}, generation stable")
    finally:
        lib.mr_destroy(handle)

    # The static-only refusal: morph_showcase carries a morphed primitive, and
    # duplicating its owner must leave the table untouched.
    morph_model = asset_root + b"/assets/models/morph_showcase.glb"
    desc = MrDescRetain()
    fill(desc, args, asset_root, shader_dir, morph_model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL structure morph create: {last_error(lib)}")
        return failures + 1
    try:
        ok, _waited = wait_for_scene(lib, handle, "structure morph")
        if not ok:
            return failures + 1
        morph_node = None
        primitive_count = query_one(lib, "mr_scene_primitive_count", handle)
        for index in range(primitive_count or 0):
            info = MrPrimitiveInfo()
            info.size = ctypes.sizeof(info)
            if lib.mr_scene_primitive_info(handle, index, ctypes.byref(info)) != MR_OK:
                continue
            if info.flags & 2:
                morph_node = info.node_index
                break
        if morph_node is None or morph_node == 0xFFFFFFFF:
            print("abi_ctypes: FAIL structure: the morph fixture has no morphed primitive")
            failures += 1
        else:
            before = query_one(lib, "mr_entity_count", handle)
            out = ctypes.c_uint32(0xFFFFFFFF)
            code = lib.mr_entity_duplicate(handle, morph_node, ctypes.byref(out))
            message = last_error(lib)
            if code != MR_UNAVAILABLE or "morphed primitive" not in message:
                print(f"abi_ctypes: FAIL structure static-only refusal: code {code}, "
                      f"message {message!r}")
                failures += 1
            if query_one(lib, "mr_entity_count", handle) != before:
                print("abi_ctypes: FAIL structure refusal changed the node table")
                failures += 1
            if not failures:
                print("abi_ctypes: structure: morphed duplicate refused, table unchanged")
    finally:
        lib.mr_destroy(handle)

    return failures


def run_csm_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The M21-03 cascade face: appended tails, clamps, the reload request and
    the four-cascade draw leg.

    The mirror is the only thing an FFI host can check before it calls, so the
    40-byte MrShadowParams and 24-byte MrSceneResourceParams layouts come
    first, then the two spans beyond the V0 sizes. The API half covers the
    grouped cascade write, the three clamps, V0 writes that leave the tails
    alone and the undersized / null refusals. The draw half captures the same
    near and far poses with the single map and with four cascades, a blend-off
    comparison and a 120-frame lateral pan for the gate's pixel statistics.
    """
    failures = 0
    shadow_type = next(entry[2] for entry in _GROUP_TYPES_TIER_A
                       if entry[0] == "MrShadowParams")
    resource_type = next(entry[2] for entry in _GROUP_TYPES_TIER_B
                         if entry[0] == "MrSceneResourceParams")
    for label, got, want in (
        ("MrShadowParams sizeof", ctypes.sizeof(shadow_type),
         MR_SHADOW_PARAMS_CASCADE_SIZE),
        ("MrShadowParams.size offset", shadow_type.size.offset, 0),
        ("MrShadowParams.cascade_lambda offset", shadow_type.cascade_lambda.offset, 28),
        ("MrShadowParams.cascade_max_distance offset",
         shadow_type.cascade_max_distance.offset, 32),
        ("MrShadowParams.cascade_blend offset", shadow_type.cascade_blend.offset, 36),
        ("MrSceneResourceParams sizeof", ctypes.sizeof(resource_type),
         MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE),
        ("MrSceneResourceParams.size offset", resource_type.size.offset, 0),
        ("MrSceneResourceParams.shadow_map_size offset",
         resource_type.shadow_map_size.offset, 16),
        ("MrSceneResourceParams.shadow_cascades offset",
         resource_type.shadow_cascades.offset, 20),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        return 0

    def read_shadow(handle):
        value = shadow_type()
        value.size = ctypes.sizeof(value)
        if lib.mr_get_shadow_params(handle, ctypes.byref(value)) != MR_OK:
            raise SystemExit(f"abi_ctypes: csm: mr_get_shadow_params: {last_error(lib)}")
        return value

    def read_resource(handle):
        value = resource_type()
        value.size = ctypes.sizeof(value)
        if lib.mr_get_scene_resource_params(handle, ctypes.byref(value)) != MR_OK:
            raise SystemExit(f"abi_ctypes: csm: mr_get_scene_resource_params: "
                             f"{last_error(lib)}")
        return value

    def near(got, want) -> bool:
        return abs(float(got) - float(want)) <= 1e-5

    model = asset_root + b"/assets/models/csm_street.glb"
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL csm mr_create: {last_error(lib)}")
        return 1
    refused = 0
    try:
        ok, waited = wait_for_scene(lib, handle, "csm")
        if not ok:
            return failures + 1
        print(f"abi_ctypes: csm: the scene arrived after {waited} frame(s)")

        initial_shadow = read_shadow(handle)
        if not (near(initial_shadow.cascade_lambda, 0.5)
                and near(initial_shadow.cascade_max_distance, 0.0)
                and near(initial_shadow.cascade_blend, 0.0)):
            print("abi_ctypes: FAIL csm: the shadow cascade defaults are not 0.5 / 0 / 0")
            failures += 1

        shadow = read_shadow(handle)
        shadow.cascade_lambda = 0.75
        shadow.cascade_max_distance = 90.0
        shadow.cascade_blend = 0.25
        if lib.mr_set_shadow_params(handle, ctypes.byref(shadow)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: the cascade trio write: {last_error(lib)}")
            failures += 1
        back = read_shadow(handle)
        if not (near(back.cascade_lambda, 0.75) and near(back.cascade_max_distance, 90.0)
                and near(back.cascade_blend, 0.25)):
            print("abi_ctypes: FAIL csm: the cascade trio did not round-trip")
            failures += 1

        shadow = read_shadow(handle)
        shadow.cascade_lambda = -2.0
        shadow.cascade_max_distance = -5.0
        shadow.cascade_blend = 2.0
        if lib.mr_set_shadow_params(handle, ctypes.byref(shadow)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: the out-of-range trio write: {last_error(lib)}")
            failures += 1
        back = read_shadow(handle)
        if not (near(back.cascade_lambda, 0.0) and near(back.cascade_max_distance, 0.0)
                and near(back.cascade_blend, 0.5)):
            print("abi_ctypes: FAIL csm: the cascade trio did not clamp to 0 / 0 / 0.5")
            failures += 1

        shadow = read_shadow(handle)
        shadow.size = MR_SHADOW_PARAMS_V0_SIZE
        shadow.bias = 0.0025
        shadow.cascade_lambda = 0.125
        shadow.cascade_max_distance = 12.0
        shadow.cascade_blend = 0.125
        if lib.mr_set_shadow_params(handle, ctypes.byref(shadow)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: the v0 shadow write: {last_error(lib)}")
            failures += 1
        back = read_shadow(handle)
        if not (near(back.bias, 0.0025) and near(back.cascade_lambda, 0.0)
                and near(back.cascade_max_distance, 0.0) and near(back.cascade_blend, 0.5)):
            print("abi_ctypes: FAIL csm: a v0 shadow write moved the cascade trio")
            failures += 1

        tuned = shadow_type.from_buffer_copy(initial_shadow)
        tuned.cascade_lambda = 0.6
        tuned.cascade_max_distance = 120.0
        tuned.cascade_blend = 0.25
        if lib.mr_set_shadow_params(handle, ctypes.byref(tuned)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: the tuned shadow write: {last_error(lib)}")
            failures += 1
        back = read_shadow(handle)
        if not (near(back.cascade_lambda, 0.6) and near(back.cascade_max_distance, 120.0)
                and near(back.cascade_blend, 0.25)):
            print("abi_ctypes: FAIL csm: the tuned cascade trio did not round-trip")
            failures += 1

        tiny = shadow_type()
        tiny.size = MR_SHADOW_PARAMS_V0_SIZE - 1
        short_get = shadow_type()
        short_get.size = MR_SHADOW_PARAMS_V0_SIZE - 1
        for entry, call, text_want in (
            ("mr_set_shadow_params",
             lambda: lib.mr_set_shadow_params(handle, ctypes.byref(tiny)),
             "mr_set_shadow_params: struct size is below the v0 layout size."),
            ("mr_set_shadow_params",
             lambda: lib.mr_set_shadow_params(None, ctypes.byref(tuned)),
             "mr_set_shadow_params: renderer is null."),
            ("mr_set_shadow_params",
             lambda: lib.mr_set_shadow_params(handle, None),
             "mr_set_shadow_params: params is null."),
            ("mr_get_shadow_params",
             lambda: lib.mr_get_shadow_params(handle, None),
             "mr_get_shadow_params: params is null."),
            ("mr_get_shadow_params",
             lambda: lib.mr_get_shadow_params(handle, ctypes.byref(short_get)),
             "mr_get_shadow_params: struct size is below the v0 layout size."),
        ):
            failures += refuse(entry, call, text_want)
            refused += 1
        back = read_shadow(handle)
        if not (near(back.cascade_lambda, 0.6) and near(back.cascade_max_distance, 120.0)
                and near(back.cascade_blend, 0.25)):
            print("abi_ctypes: FAIL csm: a refused shadow call moved the cascade trio")
            failures += 1

        initial_resource = read_resource(handle)
        if initial_resource.shadow_cascades != 1:
            print("abi_ctypes: FAIL csm: the default shadow_cascades is not 1")
            failures += 1
        resource = read_resource(handle)
        resource.shadow_cascades = 9
        if lib.mr_set_scene_resource_params(handle, ctypes.byref(resource)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: the cascade count write: {last_error(lib)}")
            failures += 1
        if read_resource(handle).shadow_cascades != 9:
            print("abi_ctypes: FAIL csm: shadow_cascades did not read back 9")
            failures += 1
        v0_resource = read_resource(handle)
        v0_resource.size = MR_SCENE_RESOURCE_PARAMS_V0_SIZE
        v0_resource.shadow_cascades = 7
        v0_resource.shadow_map_size = initial_resource.shadow_map_size
        if lib.mr_set_scene_resource_params(handle, ctypes.byref(v0_resource)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: the v0 resource write: {last_error(lib)}")
            failures += 1
        part_resource = read_resource(handle)
        part_resource.size = MR_SCENE_RESOURCE_PARAMS_V0_SIZE + 3
        part_resource.shadow_cascades = 5
        part_resource.shadow_map_size = initial_resource.shadow_map_size
        if lib.mr_set_scene_resource_params(handle, ctypes.byref(part_resource)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: the partial-tail resource write: "
                  f"{last_error(lib)}")
            failures += 1
        if read_resource(handle).shadow_cascades != 9:
            print("abi_ctypes: FAIL csm: a shorter resource write moved shadow_cascades")
            failures += 1
        tiny_resource = resource_type()
        tiny_resource.size = MR_SCENE_RESOURCE_PARAMS_V0_SIZE - 1
        short_resource = resource_type()
        short_resource.size = MR_SCENE_RESOURCE_PARAMS_V0_SIZE - 1
        for entry, call, text_want in (
            ("mr_set_scene_resource_params",
             lambda: lib.mr_set_scene_resource_params(handle, ctypes.byref(tiny_resource)),
             "mr_set_scene_resource_params: struct size is below the v0 layout size."),
            ("mr_set_scene_resource_params",
             lambda: lib.mr_set_scene_resource_params(
                 None, ctypes.byref(initial_resource)),
             "mr_set_scene_resource_params: renderer is null."),
            ("mr_set_scene_resource_params",
             lambda: lib.mr_set_scene_resource_params(handle, None),
             "mr_set_scene_resource_params: params is null."),
            ("mr_get_scene_resource_params",
             lambda: lib.mr_get_scene_resource_params(handle, None),
             "mr_get_scene_resource_params: params is null."),
            ("mr_get_scene_resource_params",
             lambda: lib.mr_get_scene_resource_params(handle, ctypes.byref(short_resource)),
             "mr_get_scene_resource_params: struct size is below the v0 layout size."),
        ):
            failures += refuse(entry, call, text_want)
            refused += 1
        back = read_resource(handle)
        if back.shadow_cascades != 9 or back.size != MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE:
            print("abi_ctypes: FAIL csm: a refused resource call moved shadow_cascades")
            failures += 1
        resource = initial_resource
        resource.size = MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE
        if lib.mr_set_scene_resource_params(handle, ctypes.byref(resource)) != MR_OK:
            print(f"abi_ctypes: FAIL csm: restoring the scene resource request: "
                  f"{last_error(lib)}")
            failures += 1

        print(f"abi_ctypes: csm: API round trips held, clamped 0/0/0.5, "
              f"{refused} refusal(s)")

        def frames(count: int) -> bool:
            for index in range(count):
                if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                    print(f"abi_ctypes: FAIL csm: mr_begin_frame at frame {index}: "
                          f"{last_error(lib)}")
                    return False
            return True

        def set_view(position, target) -> bool:
            view = MrCameraView()
            view.size = MR_CAMERA_VIEW_V0_SIZE
            view.position = position
            view.target = target
            view.up = (0.0, 1.0, 0.0)
            if lib.mr_set_camera_view(handle, ctypes.byref(view)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: mr_set_camera_view: {last_error(lib)}")
                return False
            return True

        def reload_scene(label: str) -> bool:
            if lib.mr_load_model(handle, model, -1) != MR_OK:
                print(f"abi_ctypes: FAIL csm {label}: mr_load_model: {last_error(lib)}")
                return False
            ok, _wait = wait_for_scene(lib, handle, f"csm {label}")
            return ok and frames(2)

        if args.capture:
            base = Path(args.capture)
            base.parent.mkdir(parents=True, exist_ok=True)

            def shoot(suffix: str) -> bool:
                target = base.with_name(f"{base.stem}-csm-{suffix}{base.suffix}")
                if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
                    print(f"abi_ctypes: FAIL csm: mr_capture {target}: {last_error(lib)}")
                    return False
                return True

            near_pose = ((0.0, 1.7, 14.0), (0.0, 2.2, -30.0))
            far_pose = ((24.0, 34.0, 16.0), (0.0, 0.0, -80.0))
            if not (set_view(*near_pose) and frames(2)):
                failures += 1
            elif not shoot("near-single"):
                failures += 1
            if not (set_view(*far_pose) and frames(2)):
                failures += 1
            elif not shoot("far-single"):
                failures += 1

            four = read_resource(handle)
            four.shadow_cascades = 4
            if lib.mr_set_scene_resource_params(handle, ctypes.byref(four)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: the four-cascade request: {last_error(lib)}")
                failures += 1
            elif not reload_scene("four"):
                failures += 1
            elif read_resource(handle).shadow_cascades != 4:
                print("abi_ctypes: FAIL csm: the load tail dropped the four-cascade request")
                failures += 1
            if not (set_view(*near_pose) and frames(2)):
                failures += 1
            elif not shoot("near-four"):
                failures += 1
            if not (set_view(*far_pose) and frames(2)):
                failures += 1
            elif not shoot("far-four"):
                failures += 1

            blend0 = read_shadow(handle)
            blend0.cascade_blend = 0.0
            if lib.mr_set_shadow_params(handle, ctypes.byref(blend0)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: the blend-off write: {last_error(lib)}")
                failures += 1
            elif not frames(2) or not shoot("far-four-blend0"):
                failures += 1
            if lib.mr_set_shadow_params(handle, ctypes.byref(tuned)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: restoring the tuned shadow: {last_error(lib)}")
                failures += 1

            debug_shadow = shadow_type.from_buffer_copy(tuned)
            debug_shadow.shadow_debug = 1
            if lib.mr_set_shadow_params(handle, ctypes.byref(debug_shadow)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: the shadow-debug write: {last_error(lib)}")
                failures += 1
            elif not frames(2):
                failures += 1
            for frame in range(120):
                shift = -1.5 + 3.0 * (frame / 119.0)
                if not set_view((shift, 1.7, 14.0), (shift, 2.2, -30.0)) or not frames(1):
                    failures += 1
                    break
                if not shoot(f"pan-{frame:03d}"):
                    failures += 1
                    break
            if lib.mr_set_shadow_params(handle, ctypes.byref(tuned)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: restoring the tuned shadow after the pan: "
                      f"{last_error(lib)}")
                failures += 1

            if lib.mr_set_shadow_params(handle, ctypes.byref(initial_shadow)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: restoring the initial shadow: {last_error(lib)}")
                failures += 1
            if lib.mr_set_scene_resource_params(
                    handle, ctypes.byref(initial_resource)) != MR_OK:
                print(f"abi_ctypes: FAIL csm: restoring the initial resource: "
                      f"{last_error(lib)}")
                failures += 1
            elif not reload_scene("restored"):
                failures += 1
            if not (set_view(*far_pose) and frames(2)):
                failures += 1
            elif not shoot("restored"):
                failures += 1
            print("abi_ctypes: csm: single / four / blend-off / pan / restored captured")
        else:
            print("abi_ctypes: csm: no --capture, the draw legs were skipped")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"abi_ctypes: csm: FAIL ({failures} problem(s))")
    return failures


def run_terrain_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The M22 terrain face: descriptor/params mirrors, the six entries, the
    layer fallback and the four terrain fixture captures."""
    failures = 0
    refused = 0
    for label, got, want in (
        ("MrTerrainDesc sizeof", ctypes.sizeof(MrTerrainDesc), MR_TERRAIN_DESC_PACK_SIZE),
        ("MR_TERRAIN_DESC_V0_SIZE", MR_TERRAIN_DESC_V0_SIZE, 152),
        ("MR_TERRAIN_DESC_PACK_SIZE", MR_TERRAIN_DESC_PACK_SIZE, 168),
        ("MrTerrainDesc.size offset", MrTerrainDesc.size.offset, 0),
        ("MrTerrainDesc.height_width offset", MrTerrainDesc.height_width.offset, 4),
        ("MrTerrainDesc.height_height offset", MrTerrainDesc.height_height.offset, 8),
        ("MrTerrainDesc.splat_width offset", MrTerrainDesc.splat_width.offset, 12),
        ("MrTerrainDesc.splat_height offset", MrTerrainDesc.splat_height.offset, 16),
        ("MrTerrainDesc.layer_count offset", MrTerrainDesc.layer_count.offset, 20),
        ("MrTerrainDesc.reserved offset", MrTerrainDesc.reserved.offset, 24),
        ("MrTerrainDesc.spacing offset", MrTerrainDesc.spacing.offset, 28),
        ("MrTerrainDesc.origin_x offset", MrTerrainDesc.origin_x.offset, 32),
        ("MrTerrainDesc.origin_z offset", MrTerrainDesc.origin_z.offset, 36),
        ("MrTerrainDesc.heights offset", MrTerrainDesc.heights.offset, 40),
        ("MrTerrainDesc.splat_rgba offset", MrTerrainDesc.splat_rgba.offset, 48),
        ("MrTerrainDesc.layer_albedo offset", MrTerrainDesc.layer_albedo.offset, 56),
        ("MrTerrainDesc.layer_normal offset", MrTerrainDesc.layer_normal.offset, 88),
        ("MrTerrainDesc.layer_tiling offset", MrTerrainDesc.layer_tiling.offset, 120),
        ("MrTerrainDesc.layer_roughness offset",
         MrTerrainDesc.layer_roughness.offset, 136),
        ("MrTerrainDesc.pack_id offset", MrTerrainDesc.pack_id.offset, 152),
        ("MrTerrainDesc.pack_reserved offset", MrTerrainDesc.pack_reserved.offset, 156),
        ("MrTerrainDesc.pack_entry offset", MrTerrainDesc.pack_entry.offset, 160),
        ("MrTerrainParams sizeof", ctypes.sizeof(MrTerrainParams), MR_TERRAIN_PARAMS_V0_SIZE),
        ("MrTerrainParams.size offset", MrTerrainParams.size.offset, 0),
        ("MrTerrainParams.visible offset", MrTerrainParams.visible.offset, 4),
        ("MrTerrainParams.cast_shadows offset", MrTerrainParams.cast_shadows.offset, 8),
        ("MrTerrainParams.lod_bias offset", MrTerrainParams.lod_bias.offset, 12),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL terrain {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    def refuse(entry: str, call, text_want: str) -> int:
        got = call()
        message = last_error(lib)
        if got != MR_INVALID_ARGUMENT or message != text_want:
            print(f"abi_ctypes: FAIL terrain {entry} answered {got} {message!r}, "
                  f"wanted {MR_INVALID_ARGUMENT} {text_want!r}")
            return 1
        return 0

    root = Path(asset_root.decode("utf-8"))
    model = str(root / "assets/models/terrain_village.glb").encode("utf-8")
    desc = MrDescFull()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL terrain mr_create: {last_error(lib)}")
        return 1
    try:
        ok, waited = wait_for_scene(lib, handle, "terrain")
        if not ok:
            return 1
        print(f"abi_ctypes: terrain: the village arrived after {waited} frame(s)")

        # Four cascades so terrain receives and casts the M21 CSM.
        resource_type = next(entry[2] for entry in _GROUP_TYPES_TIER_B
                             if entry[0] == "MrSceneResourceParams")
        resource = resource_type()
        resource.size = ctypes.sizeof(resource)
        if lib.mr_get_scene_resource_params(handle, ctypes.byref(resource)) != MR_OK:
            print(f"abi_ctypes: FAIL terrain scene resource get: {last_error(lib)}")
            return 1
        resource.shadow_cascades = 4
        if lib.mr_set_scene_resource_params(handle, ctypes.byref(resource)) != MR_OK:
            print(f"abi_ctypes: FAIL terrain four-cascade request: {last_error(lib)}")
            return 1
        if lib.mr_load_model(handle, model, -1) != MR_OK:
            print(f"abi_ctypes: FAIL terrain reload: {last_error(lib)}")
            return 1
        ok, waited = wait_for_scene(lib, handle, "terrain reload")
        if not ok:
            return 1

        shadow_type = next(entry[2] for entry in _GROUP_TYPES_TIER_A
                           if entry[0] == "MrShadowParams")
        shadow = shadow_type()
        shadow.size = ctypes.sizeof(shadow)
        if lib.mr_get_shadow_params(handle, ctypes.byref(shadow)) != MR_OK:
            print(f"abi_ctypes: FAIL terrain shadow get: {last_error(lib)}")
            return 1
        shadow.cascade_max_distance = 120.0
        shadow.cascade_blend = 0.25
        if lib.mr_set_shadow_params(handle, ctypes.byref(shadow)) != MR_OK:
            print(f"abi_ctypes: FAIL terrain cascade range: {last_error(lib)}")
            return 1

        def read_fixture(name: str):
            path = root / "assets" / "terrain" / f"terrain_{name}.tbin"
            raw = path.read_bytes()
            magic, hw, hh, sw, sh, layers, reserved, spacing, ox, oz = struct.unpack_from(
                "<4sIIIIIIfff", raw, 0)
            if magic != b"MTR1" or reserved != 0 or layers != 4:
                raise SystemExit(f"abi_ctypes: terrain: bad fixture header {path}")
            tiling = struct.unpack_from("<4f", raw, 40)
            roughness = struct.unpack_from("<4f", raw, 56)
            heights = list(struct.unpack_from(f"<{hw * hh}f", raw, 72))
            splat_start = 72 + hw * hh * 4
            splat = bytearray(raw[splat_start:splat_start + sw * sh * 4])
            return {
                "width": hw,
                "height": hh,
                "splat_width": sw,
                "splat_height": sh,
                "spacing": spacing,
                "origin_x": ox,
                "origin_z": oz,
                "tiling": tiling,
                "roughness": roughness,
                "heights": heights,
                "splat": splat,
            }

        layer_names = ("grass", "rock", "sand", "snow")
        albedo_paths = (ctypes.c_char_p * 4)(
            *[f"assets/textures/terrain_{n}_albedo.png".encode() for n in layer_names])
        normal_paths = (ctypes.c_char_p * 4)(
            *[f"assets/textures/terrain_{n}_normal.png".encode() for n in layer_names])

        def make_desc(fixture: dict, *, albedo_override=None):
            hw = fixture["width"]
            hh = fixture["height"]
            sw = fixture["splat_width"]
            sh = fixture["splat_height"]
            heights = (ctypes.c_float * (hw * hh))(*fixture["heights"])
            splat = (ctypes.c_uint8 * (sw * sh * 4))(*fixture["splat"])
            tile = (ctypes.c_float * 4)(*fixture["tiling"])
            rough = (ctypes.c_float * 4)(*fixture["roughness"])
            albedo = (ctypes.c_char_p * 4)(*albedo_paths)
            normal = (ctypes.c_char_p * 4)(*normal_paths)
            if albedo_override is not None:
                albedo = (ctypes.c_char_p * 4)(*albedo_override)
            value = MrTerrainDesc()
            value.size = ctypes.sizeof(MrTerrainDesc)
            value.height_width = hw
            value.height_height = hh
            value.splat_width = sw
            value.splat_height = sh
            value.layer_count = 4
            value.reserved = 0
            value.spacing = fixture["spacing"]
            value.origin_x = fixture["origin_x"]
            value.origin_z = fixture["origin_z"]
            value.heights = ctypes.cast(heights, ctypes.POINTER(ctypes.c_float))
            value.splat_rgba = ctypes.cast(splat, ctypes.POINTER(ctypes.c_uint8))
            value.layer_albedo = albedo
            value.layer_normal = normal
            value.layer_tiling = tile
            value.layer_roughness = rough
            keep = (heights, splat, tile, rough, albedo, normal)
            return value, keep

        def create_terrain(fixture: dict, **kwargs):
            value, keep = make_desc(fixture, **kwargs)
            out_id = ctypes.c_uint32(0)
            result = lib.mr_terrain_create(handle, ctypes.byref(value), ctypes.byref(out_id))
            if result != MR_OK:
                print(f"abi_ctypes: FAIL terrain mr_terrain_create: {result} {last_error(lib)}")
                return None, value, keep
            return int(out_id.value), value, keep

        def read_params(terrain_id: int):
            params = MrTerrainParams()
            params.size = ctypes.sizeof(MrTerrainParams)
            if lib.mr_terrain_get_params(handle, terrain_id, ctypes.byref(params)) != MR_OK:
                raise SystemExit(f"abi_ctypes: terrain: mr_terrain_get_params: {last_error(lib)}")
            return params

        def frames(count: int) -> bool:
            for index in range(count):
                if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                    print(f"abi_ctypes: FAIL terrain mr_begin_frame at {index}: "
                          f"{last_error(lib)}")
                    return False
            return True

        def set_view(position, target) -> bool:
            view = MrCameraView()
            view.size = MR_CAMERA_VIEW_V0_SIZE
            view.position = position
            view.target = target
            view.up = (0.0, 1.0, 0.0)
            if lib.mr_set_camera_view(handle, ctypes.byref(view)) != MR_OK:
                print(f"abi_ctypes: FAIL terrain camera override: {last_error(lib)}")
                return False
            return True

        def same(got, want, eps=1e-4) -> bool:
            return abs(float(got) - float(want)) <= eps

        blended = read_fixture("blended")

        # Device-free descriptor refusals happen before any terrain exists.
        bad, _keep_bad = make_desc(blended)
        out_id = ctypes.c_uint32(0)
        short_desc, _keep_short = make_desc(blended)
        short_desc.size = MR_TERRAIN_DESC_V0_SIZE - 1
        reserved_desc, _keep_reserved = make_desc(blended)
        reserved_desc.reserved = 1
        dims_desc, _keep_dims = make_desc(blended)
        dims_desc.height_width = 1
        layers_desc, _keep_layers = make_desc(blended)
        layers_desc.layer_count = 5
        spacing_desc, _keep_spacing = make_desc(blended)
        spacing_desc.spacing = 0.0
        null_heights, _keep_null_h = make_desc(blended)
        null_heights.heights = None
        null_splat, _keep_null_s = make_desc(blended)
        null_splat.splat_rgba = None
        empty_layer, _keep_empty = make_desc(blended)
        empty_albedo = (ctypes.c_char_p * 4)(b"assets/textures/terrain_grass_albedo.png", b"",
                                             b"assets/textures/terrain_sand_albedo.png",
                                             b"assets/textures/terrain_snow_albedo.png")
        empty_layer.layer_albedo = empty_albedo
        for entry, call, text_want in (
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(None, ctypes.byref(bad), ctypes.byref(out_id)),
             "mr_terrain_create: renderer is null."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, None, ctypes.byref(out_id)),
             "mr_terrain_create: params is null."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(short_desc), ctypes.byref(out_id)),
             "mr_terrain_create: struct size is below the v0 layout size."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(bad), None),
             "mr_terrain_create: out_terrain is null."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(reserved_desc), ctypes.byref(out_id)),
             "mr_terrain_create: reserved must be zero."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(dims_desc), ctypes.byref(out_id)),
             "mr_terrain_create: height dimensions must be 2..2048 with at most 2048*2048 samples."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(layers_desc), ctypes.byref(out_id)),
             "mr_terrain_create: layer_count must be 1..4."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(spacing_desc), ctypes.byref(out_id)),
             "mr_terrain_create: spacing must be finite and positive."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(null_heights), ctypes.byref(out_id)),
             "mr_terrain_create: heights is null."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(null_splat), ctypes.byref(out_id)),
             "mr_terrain_create: splat_rgba is null."),
            ("mr_terrain_create",
             lambda: lib.mr_terrain_create(handle, ctypes.byref(empty_layer), ctypes.byref(out_id)),
             "mr_terrain_create: layer_albedo entries for active layers must be non-empty."),
        ):
            failures += refuse(entry, call, text_want)
            refused += 1
        if out_id.value != 0:
            print("abi_ctypes: FAIL terrain a refused create wrote out_terrain")
            failures += 1

        terrain_id, desc_blended, keep_blended = create_terrain(blended)
        if terrain_id is None:
            return 1
        params = read_params(terrain_id)
        if not (params.visible == 1 and params.cast_shadows == 1
                and same(params.lod_bias, 0.0)):
            print(f"abi_ctypes: FAIL terrain defaults are {params.visible}/"
                  f"{params.cast_shadows}/{params.lod_bias}, wanted 1/1/0")
            failures += 1
        params.visible = 0
        params.cast_shadows = 0
        params.lod_bias = 99.0
        if lib.mr_terrain_set_params(handle, terrain_id, ctypes.byref(params)) != MR_OK:
            print(f"abi_ctypes: FAIL terrain set params: {last_error(lib)}")
            failures += 1
        params = read_params(terrain_id)
        if not (params.visible == 0 and params.cast_shadows == 0
                and same(params.lod_bias, 4.0)):
            print(f"abi_ctypes: FAIL terrain params did not clamp: {params.visible}/"
                  f"{params.cast_shadows}/{params.lod_bias}")
            failures += 1
        params.lod_bias = -99.0
        if lib.mr_terrain_set_params(handle, terrain_id, ctypes.byref(params)) != MR_OK:
            print(f"abi_ctypes: FAIL terrain set params low: {last_error(lib)}")
            failures += 1
        if not same(read_params(terrain_id).lod_bias, -4.0):
            print("abi_ctypes: FAIL terrain lod_bias did not clamp to -4")
            failures += 1
        nan_params = MrTerrainParams()
        nan_params.size = ctypes.sizeof(MrTerrainParams)
        nan_params.visible = 1
        nan_params.cast_shadows = 1
        nan_params.lod_bias = float("nan")
        failures += refuse("mr_terrain_set_params",
                           lambda: lib.mr_terrain_set_params(handle, terrain_id,
                                                             ctypes.byref(nan_params)),
                           "mr_terrain_set_params: lod_bias must be finite.")
        refused += 1
        if not same(read_params(terrain_id).lod_bias, -4.0):
            print("abi_ctypes: FAIL terrain nan write moved lod_bias")
            failures += 1
        restore = MrTerrainParams()
        restore.size = ctypes.sizeof(MrTerrainParams)
        restore.visible = 1
        restore.cast_shadows = 1
        restore.lod_bias = 0.0
        if lib.mr_terrain_set_params(handle, terrain_id, ctypes.byref(restore)) != MR_OK:
            print(f"abi_ctypes: FAIL terrain restore params: {last_error(lib)}")
            failures += 1

        # Height sampling and the raycast on the copied CPU field.
        sample = ctypes.c_float(-999.0)
        hw, hh = blended["width"], blended["height"]
        expected_origin = blended["heights"][0]
        if lib.mr_terrain_sample_height(handle, terrain_id, blended["origin_x"],
                                        blended["origin_z"],
                                        ctypes.byref(sample)) != MR_OK or not same(
                sample.value, expected_origin, 1e-3):
            print(f"abi_ctypes: FAIL terrain grid sample {sample.value} != {expected_origin}")
            failures += 1
        h00 = blended["heights"][0]
        h10 = blended["heights"][1]
        h01 = blended["heights"][hw]
        h11 = blended["heights"][hw + 1]
        expected_mid = (h00 + h10 + h01 + h11) * 0.25
        sample = ctypes.c_float(-999.0)
        if lib.mr_terrain_sample_height(
                handle, terrain_id, blended["origin_x"] + 0.5 * blended["spacing"],
                blended["origin_z"] + 0.5 * blended["spacing"],
                ctypes.byref(sample)) != MR_OK or not same(sample.value, expected_mid, 1e-3):
            print(f"abi_ctypes: FAIL terrain midpoint sample {sample.value} != {expected_mid}")
            failures += 1
        sample = ctypes.c_float(-777.0)
        failures += refuse("mr_terrain_sample_height",
                           lambda: lib.mr_terrain_sample_height(handle, terrain_id, 150.0, 0.0,
                                                                ctypes.byref(sample)),
                           "mr_terrain_sample_height: unknown terrain id or the sample is "
                           "outside the terrain extent.")
        refused += 1
        if sample.value != -777.0:
            print("abi_ctypes: FAIL terrain out-of-range sample wrote out_height")
            failures += 1
        failures += refuse("mr_terrain_sample_height",
                           lambda: lib.mr_terrain_sample_height(handle, terrain_id, 0.0, 0.0,
                                                                None),
                           "mr_terrain_sample_height: out_height is null.")
        refused += 1

        # sample (0,0) bilinear height for raycast expectations.
        center_h = blended["heights"][100 * hw + 100]
        ray = MrRay()
        ray.size = ctypes.sizeof(MrRay)
        ray.origin = (0.0, center_h + 40.0, 0.0)
        ray.direction = (0.0, -2.0, 0.0)
        hit = MrRayHit()
        hit.size = ctypes.sizeof(MrRayHit)
        result = lib.mr_terrain_raycast(handle, terrain_id, ctypes.byref(ray),
                                        ctypes.byref(hit))
        if result != MR_OK or hit.hit != 1:
            print(f"abi_ctypes: FAIL terrain raycast hit result={result} hit={hit.hit} "
                  f"{last_error(lib)}")
            failures += 1
        else:
            if not same(hit.position[1], center_h, 1e-2) or not same(hit.position[0], 0.0, 2e-2) \
                    or not same(hit.position[2], 0.0, 2e-2):
                print(f"abi_ctypes: FAIL terrain raycast position {list(hit.position)}")
                failures += 1
            if not same(hit.uv[0], 0.5, 2e-2) or not same(hit.uv[1], 0.5, 2e-2):
                print(f"abi_ctypes: FAIL terrain raycast uv {list(hit.uv)}")
                failures += 1
            if not same(hit.t, 40.0, 1e-2):
                print(f"abi_ctypes: FAIL terrain raycast t {hit.t}")
                failures += 1
            if (hit.entity_id != MR_ENTITY_ID_NONE or hit.entity_index != MR_ENTITY_INDEX_NONE
                    or hit.primitive != 0xFFFFFFFF or hit.triangle != 0xFFFFFFFF
                    or hit.barycentric[0] != 0.0 or hit.barycentric[1] != 0.0):
                print("abi_ctypes: FAIL terrain raycast sentinels/barycentric wrong")
                failures += 1
            if hit.normal[1] <= 0.5:
                print(f"abi_ctypes: FAIL terrain raycast normal {list(hit.normal)}")
                failures += 1
        ray.origin = (0.0, center_h + 5.0, 0.0)
        ray.direction = (0.0, 1.0, 0.0)
        miss = MrRayHit()
        miss.size = ctypes.sizeof(MrRayHit)
        miss.hit = 7
        miss.t = 9.0
        if lib.mr_terrain_raycast(handle, terrain_id, ctypes.byref(ray),
                                  ctypes.byref(miss)) != MR_OK:
            print("abi_ctypes: FAIL terrain miss ray cast errored")
            failures += 1
        elif (miss.hit != 0 or miss.t != 0.0 or miss.position[1] != 0.0
              or miss.entity_id != MR_ENTITY_ID_NONE
              or miss.entity_index != MR_ENTITY_INDEX_NONE
              or miss.primitive != 0 or miss.triangle != 0):
            print(f"abi_ctypes: FAIL terrain miss cleared wrong hit={miss.hit}")
            failures += 1
        bad_ray = MrRay()
        bad_ray.size = ctypes.sizeof(MrRay)
        bad_ray.origin = (0.0, 0.0, 0.0)
        bad_ray.direction = (0.0, 0.0, 0.0)
        failures += refuse("mr_terrain_raycast",
                           lambda: lib.mr_terrain_raycast(handle, terrain_id,
                                                          ctypes.byref(bad_ray),
                                                          ctypes.byref(hit)),
                           "mr_terrain_raycast: the ray needs finite components and a "
                           "non-zero direction.")
        refused += 1
        failures += refuse("mr_terrain_raycast",
                           lambda: lib.mr_terrain_raycast(handle, terrain_id, None,
                                                          ctypes.byref(hit)),
                           "mr_terrain_raycast: params is null.")
        refused += 1

        # Copy proof: mutate the host's input buffers after create.
        expected_copy_height = blended["heights"][50 * hw + 50]
        blended["heights"][50 * hw + 50] += 1000.0
        blended["splat"][0:4] = b"\x00\x00\x00\x00"
        sample = ctypes.c_float(-999.0)
        sx = blended["origin_x"] + 50 * blended["spacing"]
        sz = blended["origin_z"] + 50 * blended["spacing"]
        if lib.mr_terrain_sample_height(handle, terrain_id, sx, sz,
                                        ctypes.byref(sample)) != MR_OK \
                or not same(sample.value, expected_copy_height, 1e-3):
            print(f"abi_ctypes: FAIL terrain TOCTOU sample moved to {sample.value}")
            failures += 1
        blended = read_fixture("blended")

        # Unknown id and null guards.
        failures += refuse("mr_terrain_get_params",
                           lambda: lib.mr_terrain_get_params(handle, 9999,
                                                             ctypes.byref(restore)),
                           "mr_terrain_get_params: unknown terrain id.")
        refused += 1
        failures += refuse("mr_terrain_set_params",
                           lambda: lib.mr_terrain_set_params(handle, 9999,
                                                             ctypes.byref(restore)),
                           "mr_terrain_set_params: unknown terrain id")
        refused += 1
        failures += refuse("mr_terrain_destroy",
                           lambda: lib.mr_terrain_destroy(handle, 9999),
                           "mr_terrain_destroy: unknown terrain id.")
        refused += 1
        failures += refuse("mr_terrain_destroy",
                           lambda: lib.mr_terrain_destroy(None, terrain_id),
                           "mr_terrain_destroy: renderer is null.")
        refused += 1
        failures += refuse("mr_terrain_get_params",
                           lambda: lib.mr_terrain_get_params(None, terrain_id,
                                                             ctypes.byref(restore)),
                           "mr_terrain_get_params: renderer is null.")
        refused += 1

        # Second terrain refused while the first exists.
        second_value, _keep_second = make_desc(blended)
        second_id = ctypes.c_uint32(0)
        failures += refuse("mr_terrain_create",
                           lambda: lib.mr_terrain_create(handle, ctypes.byref(second_value),
                                                         ctypes.byref(second_id)),
                           "mr_terrain_create: Only one terrain may exist per renderer "
                           "(MR_TERRAIN_MAX_COUNT).")
        refused += 1

        if lib.mr_terrain_destroy(handle, terrain_id) != MR_OK:
            print(f"abi_ctypes: FAIL terrain destroy: {last_error(lib)}")
            failures += 1
        failures += refuse("mr_terrain_get_params",
                           lambda: lib.mr_terrain_get_params(handle, terrain_id,
                                                             ctypes.byref(restore)),
                           "mr_terrain_get_params: unknown terrain id.")
        refused += 1

        # Ids are not reused, and a successful adopt clears the terrain.
        terrain_again, _desc_again, _keep_again = create_terrain(blended)
        if terrain_again is None:
            return 1
        if terrain_again == terrain_id:
            print("abi_ctypes: FAIL terrain reused a destroyed id")
            failures += 1
        if lib.mr_load_model(handle, model, -1) != MR_OK:
            print(f"abi_ctypes: FAIL terrain adopt reload: {last_error(lib)}")
            failures += 1
        ok, _waited = wait_for_scene(lib, handle, "terrain adopt")
        failures += 0 if ok else 1
        failures += refuse("mr_terrain_get_params",
                           lambda: lib.mr_terrain_get_params(handle, terrain_again,
                                                             ctypes.byref(restore)),
                           "mr_terrain_get_params: unknown terrain id.")
        refused += 1

        print(f"abi_ctypes: terrain: API round trips held, clamped lod [-4, 4], "
              f"{refused} refusal(s)")

        if args.capture:
            base = Path(args.capture)
            base.parent.mkdir(parents=True, exist_ok=True)

            def shoot(suffix: str) -> bool:
                target = base.with_name(f"{base.stem}-terrain-{suffix}{base.suffix}")
                if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
                    print(f"abi_ctypes: FAIL terrain mr_capture {target}: {last_error(lib)}")
                    return False
                return True

            poses = {
                "flat": ((0.0, 8.0, 74.0), (0.0, 0.0, 0.0)),
                "steep": ((-38.0, 52.0, 86.0), (6.0, 24.0, 16.0)),
                "blended": ((38.0, 16.0, 78.0), (0.0, 3.0, -8.0)),
                "mountain": ((-12.0, 48.0, 98.0), (-8.0, 10.0, -5.0)),
            }
            fixtures = {}
            for name in ("flat", "steep", "blended", "mountain"):
                fixture = read_fixture(name)
                fixtures[name] = fixture
                tid, _desc, _keep = create_terrain(fixture)
                if tid is None:
                    failures += 1
                    continue
                live_id = tid
                if not (set_view(*poses[name]) and frames(16)):
                    failures += 1
                elif not shoot(name):
                    failures += 1
                if name in ("blended", "mountain"):
                    shadow = ctypes.c_uint32(0)
                    shadow_type = next(entry[2] for entry in _GROUP_TYPES_TIER_A
                                       if entry[0] == "MrShadowParams")
                    value = shadow_type()
                    value.size = ctypes.sizeof(value)
                    if lib.mr_get_shadow_params(handle, ctypes.byref(value)) != MR_OK:
                        print(f"abi_ctypes: FAIL terrain shadow get: {last_error(lib)}")
                        failures += 1
                    else:
                        value.shadows = 0
                        if lib.mr_set_shadow_params(handle, ctypes.byref(value)) != MR_OK \
                                or not frames(2) or not shoot(f"{name}-noshadow"):
                            failures += 1
                        value.shadows = 1
                        if lib.mr_set_shadow_params(handle, ctypes.byref(value)) != MR_OK:
                            failures += 1
                if lib.mr_terrain_destroy(handle, live_id) != MR_OK:
                    print(f"abi_ctypes: FAIL terrain fixture destroy: {last_error(lib)}")
                    failures += 1

            # All-zero weights fall back to layer 0; explicit layer 0 matches.
            zero_fixture = read_fixture("blended")
            zero_fixture["splat"] = bytearray(len(zero_fixture["splat"]))
            tid, _desc, _keep = create_terrain(zero_fixture)
            if tid is not None:
                if not (set_view(*poses["blended"]) and frames(12) and shoot("zero")):
                    failures += 1
                if lib.mr_terrain_destroy(handle, tid) != MR_OK:
                    failures += 1
            else:
                failures += 1
            layer0_fixture = read_fixture("blended")
            for offset in range(0, len(layer0_fixture["splat"]), 4):
                layer0_fixture["splat"][offset:offset + 4] = bytes((255, 0, 0, 0))
            tid, _desc, _keep = create_terrain(layer0_fixture)
            if tid is not None:
                if not (set_view(*poses["blended"]) and frames(12) and shoot("layer0")):
                    failures += 1
                if lib.mr_terrain_destroy(handle, tid) != MR_OK:
                    failures += 1
            else:
                failures += 1

            # Missing layer texture: create stays MR_OK and the neutral fallback
            # keeps drawing.
            missing = read_fixture("blended")
            tid, _desc, _keep = create_terrain(
                missing,
                albedo_override=(b"assets/textures/terrain_grass_albedo.png",
                                 b"assets/textures/terrain_missing_layer.png",
                                 b"assets/textures/terrain_sand_albedo.png",
                                 b"assets/textures/terrain_snow_albedo.png"))
            if tid is not None:
                if not (set_view(*poses["blended"]) and frames(12) and shoot("fallback")):
                    failures += 1
                if lib.mr_terrain_destroy(handle, tid) != MR_OK:
                    failures += 1
                print("abi_ctypes: terrain: missing layer fell back and create stayed MR_OK")
            else:
                failures += 1

            # 120-frame seam sweep in the material debug view: cracks would show
            # the sky through the terrain sheet at the ring boundaries.
            # Hide the scene nodes for the sweep so the only non-terrain pixels
            # in the ground band are sky showing through a ring gap.
            entity_total = ctypes.c_uint32(0)
            if lib.mr_entity_count(handle, ctypes.byref(entity_total)) != MR_OK \
                    or entity_total.value == 0:
                print("abi_ctypes: FAIL terrain seam entity count")
                failures += 1
            entity_total_value = int(entity_total.value)
            for entity_index in range(entity_total_value):
                if lib.mr_entity_set_visible(handle, entity_index, 0) != MR_OK:
                    print("abi_ctypes: FAIL terrain seam hide")
                    failures += 1
                    break
            overlay = next(entry[2] for entry in _GROUP_TYPES_TIER_B
                           if entry[0] == "MrOverlayParams")
            overlay_value = overlay()
            overlay_value.size = ctypes.sizeof(overlay_value)
            if lib.mr_get_overlay_params(handle, ctypes.byref(overlay_value)) != MR_OK:
                print(f"abi_ctypes: FAIL terrain overlay get: {last_error(lib)}")
                failures += 1
            else:
                overlay_value.debug_view = 4
                if lib.mr_set_overlay_params(handle, ctypes.byref(overlay_value)) != MR_OK:
                    print(f"abi_ctypes: FAIL terrain overlay set: {last_error(lib)}")
                    failures += 1
            seam_fixture = read_fixture("blended")
            tid, _desc, _keep = create_terrain(seam_fixture)
            if tid is not None:
                if not frames(8):
                    failures += 1
                for frame in range(120):
                    t = frame / 119.0
                    x = -24.0 + 48.0 * t
                    z = 78.0 - 56.0 * t
                    sample = ctypes.c_float(0.0)
                    ahead = ctypes.c_float(0.0)
                    if lib.mr_terrain_sample_height(handle, tid, x, z,
                                                    ctypes.byref(sample)) != MR_OK \
                            or lib.mr_terrain_sample_height(handle, tid, x, z - 30.0,
                                                            ctypes.byref(ahead)) != MR_OK:
                        print("abi_ctypes: FAIL terrain seam sample")
                        failures += 1
                        break
                    if not set_view((x, sample.value + 3.2, z),
                                    (x, ahead.value + 0.6, z - 30.0)):
                        failures += 1
                        break
                    if not frames(1):
                        failures += 1
                        break
                    if not shoot(f"seam-{frame:03d}"):
                        failures += 1
                        break
                if lib.mr_terrain_destroy(handle, tid) != MR_OK:
                    failures += 1
                overlay_value.debug_view = 0
                lib.mr_set_overlay_params(handle, ctypes.byref(overlay_value))
                for entity_index in range(entity_total_value):
                    if lib.mr_entity_set_visible(handle, entity_index, 1) != MR_OK:
                        print("abi_ctypes: FAIL terrain seam restore")
                        failures += 1
                        break
                print("abi_ctypes: terrain: seam sweep captured 120 frame(s)")

            print("abi_ctypes: terrain: flat / steep / blended / mountain / "
                  "zero / layer0 / fallback / seam captured")
        else:
            print("abi_ctypes: terrain: no --capture, the draw legs were skipped")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"abi_ctypes: terrain: FAIL ({failures} problem(s))")
    return failures


def run_fog_particles_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The M23 fog / weather / CPU particle face.

    Layout assertions come first because a struct mirror that disagrees with the
    header reads the wrong bytes before any call can be blamed. The renderer half
    checks the two global tier-A knobs, G5/G4 across an adopt, the five named
    fixtures, the descriptor guards, the 16k-vs-0 first-frame accounting, a
    fixed-seed capture pair, and the rain / snow / emitters / off captures.
    """
    failures = 0
    for label, got, want in (
        ("MrFogParams sizeof", ctypes.sizeof(MrFogParams), 44),
        ("MrFogParams.mode offset", MrFogParams.mode.offset, 4),
        ("MrFogParams.density offset", MrFogParams.density.offset, 8),
        ("MrFogParams.color offset", MrFogParams.color.offset, 28),
        ("MrFogParams.sun_scatter offset", MrFogParams.sun_scatter.offset, 40),
        ("MR_FOG_PARAMS_V0_SIZE", MR_FOG_PARAMS_V0_SIZE, 44),
        ("MrWeatherParams sizeof", ctypes.sizeof(MrWeatherParams), 28),
        ("MrWeatherParams.wind_x offset", MrWeatherParams.wind_x.offset, 4),
        ("MrWeatherParams.wetness offset", MrWeatherParams.wetness.offset, 12),
        ("MrWeatherParams.rain offset", MrWeatherParams.rain.offset, 20),
        ("MrWeatherParams.snow offset", MrWeatherParams.snow.offset, 24),
        ("MR_WEATHER_PARAMS_V0_SIZE", MR_WEATHER_PARAMS_V0_SIZE, 28),
        ("MrParticleEmitterDesc sizeof", ctypes.sizeof(MrParticleEmitterDesc), 144),
        ("MrParticleEmitterDesc.max_particles offset", MrParticleEmitterDesc.max_particles.offset, 8),
        ("MrParticleEmitterDesc.direction offset", MrParticleEmitterDesc.direction.offset, 32),
        ("MrParticleEmitterDesc.gravity offset", MrParticleEmitterDesc.gravity.offset, 76),
        ("MrParticleEmitterDesc.color_start offset", MrParticleEmitterDesc.color_start.offset, 100),
        ("MrParticleEmitterDesc.reserved offset", MrParticleEmitterDesc.reserved.offset, 132),
        ("MrParticleEmitterDesc.texture_path offset", MrParticleEmitterDesc.texture_path.offset, 136),
        ("MR_PARTICLE_EMITTER_DESC_V0_SIZE", MR_PARTICLE_EMITTER_DESC_V0_SIZE, 144),
        ("MrParticleStats sizeof", ctypes.sizeof(MrParticleStats), 24),
        ("MrParticleStats.active_particles offset", MrParticleStats.active_particles.offset, 8),
        ("MrParticleStats.max_particles offset", MrParticleStats.max_particles.offset, 12),
        ("MrParticleStats.dropped_spawns offset", MrParticleStats.dropped_spawns.offset, 16),
        ("MR_PARTICLE_STATS_V0_SIZE", MR_PARTICLE_STATS_V0_SIZE, 24),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    refusals = 0

    def refuse(entry: str, call, want: int = MR_INVALID_ARGUMENT) -> None:
        nonlocal refusals
        got = call()
        message = last_error(lib)
        if got != want or not message:
            print(f"abi_ctypes: FAIL fog-particles: {entry} answered {got} {message!r}, "
                  f"wanted {want} with a reason")
            failures += 1
        else:
            refusals += 1

    def expect(condition: bool, text: str) -> None:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL fog-particles: {text}")
            failures += 1

    def f32(value: float) -> float:
        # ctypes returns Python floats widened from float32; compare like C does.
        return ctypes.c_float(value).value

    def make_handle(model: bytes):
        desc = MrDescRetain()
        fill(desc, args, asset_root, shader_dir, model)
        handle = lib.mr_create(ctypes.byref(desc))
        if not handle:
            print(f"abi_ctypes: FAIL fog-particles mr_create: {last_error(lib)}")
        return handle

    def frames(handle, count: int) -> None:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL fog-particles mr_begin_frame {index}: "
                      f"{last_error(lib)}")
                failures += 1
                return

    def wait_ready(handle) -> None:
        for _ in range(40):
            value = ctypes.c_uint32(0)
            pending = ctypes.c_uint32(0)
            if lib.mr_is_scene_ready(handle, ctypes.byref(value)) != MR_OK or \
                    lib.mr_is_pending_load(handle, ctypes.byref(pending)) != MR_OK:
                failures += 1
                return
            if value.value and not pending.value:
                return
            frames(handle, 1)
        print("abi_ctypes: FAIL fog-particles: the scene never arrived")
        failures += 1

    def shoot(handle, base: Path, suffix: str) -> Path | None:
        target = base.with_name(f"{base.stem}-fog-particles-{suffix}{base.suffix}")
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL fog-particles mr_capture {target}: {last_error(lib)}")
            failures += 1
            return None
        return target

    def stats(handle) -> MrParticleStats:
        value = MrParticleStats()
        value.size = MR_PARTICLE_STATS_V0_SIZE
        expect(lib.mr_particle_stats(handle, ctypes.byref(value)) == MR_OK,
               "mr_particle_stats failed")
        return value

    # Device-free guards: every new entry must reject a null handle with a reason.
    refuse("mr_set_fog_params?null", lambda: lib.mr_set_fog_params(None, None))
    refuse("mr_get_fog_params?null", lambda: lib.mr_get_fog_params(None, None))
    refuse("mr_set_weather_params?null", lambda: lib.mr_set_weather_params(None, None))
    refuse("mr_get_weather_params?null", lambda: lib.mr_get_weather_params(None, None))
    refuse("mr_particle_emitter_create?null",
           lambda: lib.mr_particle_emitter_create(None, None, None))
    refuse("mr_particle_emitter_set_params?null",
           lambda: lib.mr_particle_emitter_set_params(None, 1, None))
    refuse("mr_particle_emitter_destroy?null",
           lambda: lib.mr_particle_emitter_destroy(None, 1))
    refuse("mr_particle_emit?null", lambda: lib.mr_particle_emit(None, 1, 1))
    refuse("mr_particle_stats?null", lambda: lib.mr_particle_stats(None, None))

    model = asset_root + b"/assets/models/csm_street.glb"
    handle = make_handle(model)
    if not handle:
        return failures + 1
    try:
        wait_ready(handle)
        noise = asset_root + b"/assets/particles/smoke.png"
        atlas = (asset_root + b"/assets/particles/smoke.png",
                 asset_root + b"/assets/particles/fire.png",
                 asset_root + b"/assets/particles/dust.png",
                 asset_root + b"/assets/particles/rain.png",
                 asset_root + b"/assets/particles/snow.png")
        flags = (0, MR_PARTICLE_FLAG_LIT | MR_PARTICLE_FLAG_STRETCH,
                 MR_PARTICLE_FLAG_SOFT, MR_PARTICLE_FLAG_ADDITIVE,
                 MR_PARTICLE_FLAG_DISABLED)

        fog = m23_fog_params()
        weather = m23_weather_params()
        expect(lib.mr_get_fog_params(handle, ctypes.byref(fog)) == MR_OK and
               fog.mode == MR_FOG_MODE_OFF and fog.density == 0.0 and
               fog.max_opacity == 0.0, "the default fog is not the zero identity")
        expect(lib.mr_get_weather_params(handle, ctypes.byref(weather)) == MR_OK and
               weather.rain == 0.0 and weather.snow == 0.0 and
               weather.wetness == 0.0, "the default weather is not the zero identity")

        bad_fog = m23_fog_params()
        bad_fog.size = 4
        refuse("mr_set_fog_params?short", lambda: lib.mr_set_fog_params(
            handle, ctypes.byref(bad_fog)))
        bad_fog = m23_fog_params()
        bad_fog.mode = 4
        refuse("mr_set_fog_params?mode", lambda: lib.mr_set_fog_params(
            handle, ctypes.byref(bad_fog)))
        bad_fog = m23_fog_params()
        bad_fog.density = float("inf")
        refuse("mr_set_fog_params?nonfinite", lambda: lib.mr_set_fog_params(
            handle, ctypes.byref(bad_fog)))
        bad_weather = m23_weather_params()
        bad_weather.size = 4
        refuse("mr_set_weather_params?short", lambda: lib.mr_set_weather_params(
            handle, ctypes.byref(bad_weather)))
        bad_weather = m23_weather_params()
        bad_weather.wind_x = float("nan")
        refuse("mr_set_weather_params?nonfinite", lambda: lib.mr_set_weather_params(
            handle, ctypes.byref(bad_weather)))

        fog.mode = MR_FOG_MODE_HEIGHT
        fog.density = 0.02
        fog.height_falloff = 0.05
        fog.base_height = -1.5
        fog.start_distance = -5.0
        fog.max_opacity = 1.4
        fog.color[0] = -0.3
        fog.color[1] = 0.6
        fog.color[2] = 0.7
        fog.sun_scatter = 2.0
        expect(lib.mr_set_fog_params(handle, ctypes.byref(fog)) == MR_OK,
               "the fog write failed")
        fog_read = m23_fog_params()
        expect(lib.mr_get_fog_params(handle, ctypes.byref(fog_read)) == MR_OK and
               fog_read.mode == MR_FOG_MODE_HEIGHT and
               fog_read.density == f32(0.02) and
               fog_read.height_falloff == f32(0.05) and
               fog_read.base_height == f32(-1.5) and
               fog_read.start_distance == 0.0 and fog_read.max_opacity == f32(1.0) and
               fog_read.color[0] == 0.0 and fog_read.color[1] == f32(0.6) and
               fog_read.sun_scatter == f32(1.0), "the fog clamps did not read back")

        weather.wind_x = 1.5
        weather.wind_z = -0.7
        weather.wetness = 1.4
        weather.snow_cover = -0.2
        expect(lib.mr_set_weather_params(handle, ctypes.byref(weather)) == MR_OK,
               "the weather write failed")
        weather_read = m23_weather_params()
        expect(lib.mr_get_weather_params(handle, ctypes.byref(weather_read)) == MR_OK and
               weather_read.wind_x == f32(1.5) and weather_read.wind_z == f32(-0.7) and
               weather_read.wetness == f32(1.0) and weather_read.snow_cover == 0.0,
               "the weather clamps did not read back")

        # G5: creation refused while the adopt is pending; G4: both global knobs
        # survive it while the emitter table and dropped counter come back empty.
        expect(lib.mr_load_model(handle, model, -1) == MR_OK, "mr_load_model failed")
        pending = m23_emitter_desc(noise)
        out_id = ctypes.c_uint32(0)
        refuse("mr_particle_emitter_create?pending",
               lambda: lib.mr_particle_emitter_create(
                   handle, ctypes.byref(pending), ctypes.byref(out_id)),
               MR_UNAVAILABLE)
        wait_ready(handle)
        expect(lib.mr_get_fog_params(handle, ctypes.byref(fog_read)) == MR_OK and
               fog_read.mode == MR_FOG_MODE_HEIGHT and fog_read.density == f32(0.02),
               "fog did not survive the adopt")
        expect(lib.mr_get_weather_params(handle, ctypes.byref(weather_read)) == MR_OK and
               weather_read.wind_x == f32(1.5) and weather_read.wetness == f32(1.0),
               "weather did not survive the adopt")
        adopted = stats(handle)
        expect(adopted.emitters == 0 and adopted.active_particles == 0 and
               adopted.max_particles == 0 and adopted.dropped_spawns == 0,
               "the adopt left particle state behind")

        for index in range(5):
            desc = m23_emitter_desc(atlas[index])
            desc.flags = flags[index]
            desc.max_particles = 64
            desc.atlas_columns = 4
            desc.atlas_rows = 4
            desc.position[0] = float(index) * 0.7 - 1.4
            desc.position[1] = 1.0
            desc.lifetime_min = 1.0
            desc.lifetime_max = 2.0
            desc.size_start = 0.6
            desc.size_end = 0.2
            desc.velocity_min = 0.5
            desc.velocity_max = 1.5
            desc.rate = 12.0
            desc.gravity[1] = 0.0 if index == 4 else -0.5
            out_id = ctypes.c_uint32(0)
            expect(lib.mr_particle_emitter_create(
                handle, ctypes.byref(desc), ctypes.byref(out_id)) == MR_OK and
                out_id.value == index + 1, "an emitter could not be created")
        live = stats(handle)
        expect(live.emitters == 5 and live.max_particles == 320,
               "the emitter readout did not match")
        expect(lib.mr_particle_emit(handle, 1, 16) == MR_OK,
               "the immediate burst was refused")

        changed = m23_emitter_desc(noise)
        changed.max_particles = 128
        refuse("mr_particle_emitter_set_params?max_particles",
               lambda: lib.mr_particle_emitter_set_params(handle, 1, ctypes.byref(changed)))
        changed = m23_emitter_desc(noise)
        changed.flags = 1 << 9
        refuse("mr_particle_emitter_set_params?flag",
               lambda: lib.mr_particle_emitter_set_params(handle, 1, ctypes.byref(changed)))
        changed = m23_emitter_desc(noise)
        changed.reserved = 1
        refuse("mr_particle_emitter_set_params?reserved",
               lambda: lib.mr_particle_emitter_set_params(handle, 1, ctypes.byref(changed)))
        changed = m23_emitter_desc(None)
        refuse("mr_particle_emitter_set_params?no-texture",
               lambda: lib.mr_particle_emitter_set_params(handle, 1, ctypes.byref(changed)))
        changed = m23_emitter_desc(noise)
        changed.direction[0] = changed.direction[1] = changed.direction[2] = 0.0
        refuse("mr_particle_emitter_set_params?zero-direction",
               lambda: lib.mr_particle_emitter_set_params(handle, 1, ctypes.byref(changed)))
        changed = m23_emitter_desc(noise)
        changed.lifetime_min = 2.0
        changed.lifetime_max = 1.0
        refuse("mr_particle_emitter_set_params?lifetime-order",
               lambda: lib.mr_particle_emitter_set_params(handle, 1, ctypes.byref(changed)))
        changed = m23_emitter_desc(noise)
        expect(lib.mr_particle_emitter_set_params(
            handle, 1, ctypes.byref(changed)) == MR_OK, "a valid update was refused")
        refuse("mr_particle_emitter_set_params?unknown-id",
               lambda: lib.mr_particle_emitter_set_params(handle, 9999, ctypes.byref(changed)))
        refuse("mr_particle_emitter_destroy?unknown-id",
               lambda: lib.mr_particle_emitter_destroy(handle, 9999))
        refuse("mr_particle_emit?unknown-id", lambda: lib.mr_particle_emit(handle, 9999, 1))
        refuse("mr_particle_emit?zero-count", lambda: lib.mr_particle_emit(handle, 1, 0))
        refuse("mr_particle_emitter_create?null-desc",
               lambda: lib.mr_particle_emitter_create(handle, None, ctypes.byref(out_id)))
        short_stats = MrParticleStats()
        short_stats.size = 4
        refuse("mr_particle_stats?short",
               lambda: lib.mr_particle_stats(handle, ctypes.byref(short_stats)))

        tiny = m23_emitter_desc(noise)
        tiny.max_particles = 4
        tiny.lifetime_min = 5.0
        tiny.lifetime_max = 5.0
        out_id = ctypes.c_uint32(0)
        expect(lib.mr_particle_emitter_create(
            handle, ctypes.byref(tiny), ctypes.byref(out_id)) == MR_OK and
            out_id.value == 6, "the tiny emitter did not get the next id")
        expect(lib.mr_particle_emit(handle, out_id.value, 20) == MR_OK,
               "the tiny burst was refused")
        frames(handle, 4)
        live = stats(handle)
        expect(live.emitters == 6 and live.dropped_spawns == 16,
               "dropped_spawns was not counted")

        base = Path(args.capture) if args.capture else None
        if base is not None:
            # Same emitter advance with precipitation off and on must produce the
            # identical emitter readout: rain / snow are stateless GPU instances.
            frames(handle, 2)
            dry_active = stats(handle).active_particles
            weather.rain = 0.6
            weather.wetness = 0.8
            expect(lib.mr_set_weather_params(handle, ctypes.byref(weather)) == MR_OK,
                   "the rain write failed")
            frames(handle, 2)
            rainy = stats(handle)
            expect(rainy.active_particles == dry_active and rainy.emitters == 6 and
                   rainy.dropped_spawns == 16, "rain changed the emitter readout")
            rain_file = shoot(handle, base, "rain")
            weather.rain = 0.0
            weather.snow = 0.6
            weather.snow_cover = 0.5
            expect(lib.mr_set_weather_params(handle, ctypes.byref(weather)) == MR_OK,
                   "the snow write failed")
            frames(handle, 2)
            snow_file = shoot(handle, base, "snow")
            weather.rain = 0.0
            weather.snow = 0.0
            expect(lib.mr_set_weather_params(handle, ctypes.byref(weather)) == MR_OK,
                   "the weather clear failed")
            frames(handle, 2)
            emitters_file = shoot(handle, base, "emitters")
            fog.mode = MR_FOG_MODE_OFF
            fog.density = 0.0
            fog.max_opacity = 0.0
            weather.wind_x = weather.wind_z = weather.wetness = weather.snow_cover = 0.0
            expect(lib.mr_set_fog_params(handle, ctypes.byref(fog)) == MR_OK and
                   lib.mr_set_weather_params(handle, ctypes.byref(weather)) == MR_OK,
                   "the off write failed")
            frames(handle, 2)
            off_file = shoot(handle, base, "off")
            captures = [rain_file, snow_file, emitters_file, off_file]
            if all(path is not None for path in captures):
                blobs = [path.read_bytes() for path in captures]
                expect(len(set(blobs)) == 4, "the four weather/particle captures are not distinct")
        for emitter_id in range(1, 7):
            expect(lib.mr_particle_emitter_destroy(handle, emitter_id) == MR_OK,
                   "an emitter destroy failed")
        cleared = stats(handle)
        expect(cleared.emitters == 0 and cleared.active_particles == 0 and
               cleared.max_particles == 0, "destroy did not release the emitters")

        # 16k first-frame accounting and same-seed determinism across two runs.
        # The `far` variant adds one more emitter outside the camera frustum:
        # its particles simulate, so it must add no draw call and no pixel.
        def heavy_case(seed: int, tag: str, far: bool = False):
            second = make_handle(model)
            if not second:
                return None, None, None, None
            try:
                params = _tick_params(1.0 / 60.0, 4)
                params.seed = seed
                expect(lib.mr_set_tick_params(
                    second, ctypes.byref(params)) == MR_OK, "mr_set_tick_params failed")
                step_total = 0
                for _ in range(20):
                    value = ctypes.c_uint32(0)
                    if lib.mr_is_scene_ready(second, ctypes.byref(value)) != MR_OK:
                        failures += 1
                        return None, None, None
                    if value.value:
                        break
                    frames(second, 1)
                    step_total += 1
                if step_total < 12:
                    frames(second, 12 - step_total)
                big = m23_emitter_desc(noise)
                big.flags = MR_PARTICLE_FLAG_ADDITIVE
                big.max_particles = MR_PARTICLE_MAX_PER_EMITTER
                big.position[1] = 2.0
                big.lifetime_min = big.lifetime_max = 10.0
                big.size_start = big.size_end = 2.0
                big.color_start[0] = 1.0
                big.color_start[1] = 0.35
                big.color_start[2] = 0.15
                big.color_start[3] = 0.9
                out = ctypes.c_uint32(0)
                expect(lib.mr_particle_emitter_create(
                    second, ctypes.byref(big), ctypes.byref(out)) == MR_OK,
                    f"{tag}: the 16k emitter could not be created")
                expect(lib.mr_particle_emit(
                    second, out.value, MR_PARTICLE_MAX_PER_EMITTER) == MR_OK,
                    f"{tag}: the 16k burst was refused")
                if far:
                    hidden_desc = m23_emitter_desc(noise)
                    hidden_desc.max_particles = 64
                    hidden_desc.position[1] = 4.0
                    hidden_desc.position[2] = 4096.0
                    hidden_desc.lifetime_min = hidden_desc.lifetime_max = 10.0
                    hidden_desc.size_start = hidden_desc.size_end = 2.0
                    hidden_id = ctypes.c_uint32(0)
                    expect(lib.mr_particle_emitter_create(
                        second, ctypes.byref(hidden_desc), ctypes.byref(hidden_id)) == MR_OK and
                        hidden_id.value == 2,
                        f"{tag}: the far emitter could not be created")
                    expect(lib.mr_particle_emit(second, hidden_id.value, 16) == MR_OK,
                           f"{tag}: the far burst was refused")
                frames(second, 1)
                before = stats(second)
                if far:
                    expect(before.emitters == 2 and before.max_particles ==
                           MR_PARTICLE_MAX_PER_EMITTER + 64 and
                           before.active_particles == MR_PARTICLE_MAX_PER_EMITTER + 16 and
                           before.dropped_spawns == 0,
                           f"{tag}: the far emitter first-frame accounting failed")
                else:
                    expect(before.emitters == 1 and before.max_particles ==
                           MR_PARTICLE_MAX_PER_EMITTER and
                           before.active_particles == MR_PARTICLE_MAX_PER_EMITTER and
                           before.dropped_spawns == 0,
                           f"{tag}: the 16k first-frame accounting failed")
                scene = stats_snapshot(lib, second)
                draw_calls = scene.draw_calls if scene is not None else None
                shot = shoot(second, base, tag) if base is not None else None
                return second, before, shot, draw_calls
            except Exception:
                lib.mr_destroy(second)
                raise

        first, first_stats, first_shot, first_draws = heavy_case(0x2A3B4C5D6E7F8091, "seed-a")
        second, second_stats, second_shot, second_draws = heavy_case(0x2A3B4C5D6E7F8091, "seed-b")
        if first and second and first_shot and second_shot:
            expect(first_shot.read_bytes() == second_shot.read_bytes(),
                   "the same seed produced different captured frames")
            expect(lib.mr_particle_emit(second, 1, 16) == MR_OK, "the overflow burst was refused")
            frames(second, 1)
            overflow = stats(second)
            expect(overflow.active_particles == MR_PARTICLE_MAX_PER_EMITTER and
                   overflow.dropped_spawns == 16,
                   "the 16k overflow was not counted in dropped_spawns")
            expect(lib.mr_particle_emitter_destroy(second, 1) == MR_OK,
                   "destroying the 16k emitter failed")
            off_shot = shoot(second, base, "zero")
            expect(off_shot is not None and off_shot.read_bytes() != first_shot.read_bytes(),
                   "the 16k / 0 particle frames did not differ")
            zero = stats(second)
            expect(zero.emitters == 0 and zero.active_particles == 0 and
                   zero.max_particles == 0, "the 0-particle readout was not zero")
        # M23 follow-up: an emitter outside the frustum is culled whole; the
        # far run's particles still simulate (16 more active) but its draw
        # calls and captured pixels must match the visible-only run.
        far_handle, far_stats, far_shot, far_draws = heavy_case(
            0x2A3B4C5D6E7F8091, "far", True)
        if far_handle:
            if far_stats is not None and first_stats is not None:
                expect(far_stats.active_particles ==
                       first_stats.active_particles + 16, "far stats drifted")
            expect(far_draws is not None and first_draws is not None and
                   far_draws == first_draws,
                   "the frustum-culled emitter still added a draw call")
            if far_shot is not None and first_shot is not None:
                expect(far_shot.read_bytes() == first_shot.read_bytes(),
                       "the frustum-culled emitter changed the captured frame")
        if first:
            lib.mr_destroy(first)
        if second:
            lib.mr_destroy(second)
        if far_handle:
            lib.mr_destroy(far_handle)
    finally:
        lib.mr_destroy(handle)

    print(f"abi_ctypes: fog-particles: clamps, G4/G5, 16k/0 accounting, "
          f"{refusals} refusal(s)")
    if base is not None:
        print("abi_ctypes: fog-particles: rain / snow / emitters / off / "
              "seed-a / seed-b / zero captured")
    print("abi_ctypes: fog-particles: far emitter culled, 16 particle(s) skipped, "
          "frame and draw calls unchanged")
    if failures:
        print(f"abi_ctypes: fog-particles: FAIL ({failures} problem(s))")
    return failures


SKY_PRESETS = {
    "noon": (
        (0.35, 0.90, 0.25), (1.0, 0.96, 0.88),
        (0.05, 0.16, 0.42), (0.55, 0.70, 0.88), (0.10, 0.10, 0.09)),
    "dusk": (
        (-0.86, 0.22, 0.46), (1.35, 0.52, 0.18),
        (0.10, 0.08, 0.24), (0.85, 0.34, 0.14), (0.08, 0.06, 0.06)),
    "night": (
        (-0.32, 0.55, -0.77), (0.22, 0.30, 0.52),
        (0.008, 0.012, 0.035), (0.025, 0.035, 0.075), (0.012, 0.014, 0.020)),
}


def sky_params_from_preset(name: str) -> MrSkyParams:
    params = m26_sky_params()
    params.mode = MR_SKY_MODE_RUNTIME
    values = SKY_PRESETS[name]
    for field in ("sun_direction", "sun_color", "zenith_color", "horizon_color", "ground_color"):
        source = values[("sun_direction", "sun_color", "zenith_color",
                         "horizon_color", "ground_color").index(field)]
        target = getattr(params, field)
        for index in range(3):
            target[index] = source[index]
    return params


def run_sky_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The M26 runtime sky and amortised environment rebake face."""
    failures = 0
    for label, got, want in (
        ("MrSkyParams sizeof", ctypes.sizeof(MrSkyParams), 68),
        ("MrSkyParams.mode offset", MrSkyParams.mode.offset, 4),
        ("MrSkyParams.sun_direction offset", MrSkyParams.sun_direction.offset, 8),
        ("MrSkyParams.sun_color offset", MrSkyParams.sun_color.offset, 20),
        ("MrSkyParams.zenith_color offset", MrSkyParams.zenith_color.offset, 32),
        ("MrSkyParams.horizon_color offset", MrSkyParams.horizon_color.offset, 44),
        ("MrSkyParams.ground_color offset", MrSkyParams.ground_color.offset, 56),
        ("MR_SKY_PARAMS_V0_SIZE", MR_SKY_PARAMS_V0_SIZE, 68),
        ("MrSkyStatus sizeof", ctypes.sizeof(MrSkyStatus), 20),
        ("MrSkyStatus.pending offset", MrSkyStatus.pending.offset, 4),
        ("MrSkyStatus.generation offset", MrSkyStatus.generation.offset, 8),
        ("MrSkyStatus.baked_generation offset", MrSkyStatus.baked_generation.offset, 12),
        ("MrSkyStatus.last_bake_ms offset", MrSkyStatus.last_bake_ms.offset, 16),
        ("MR_SKY_STATUS_V0_SIZE", MR_SKY_STATUS_V0_SIZE, 20),
    ):
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    refusals = 0

    def refuse(entry: str, call, want: int = MR_INVALID_ARGUMENT) -> None:
        nonlocal refusals
        got = call()
        message = last_error(lib)
        if got != want or not message:
            print(f"abi_ctypes: FAIL sky: {entry} answered {got} {message!r}, "
                  f"wanted {want} with a reason")
            failures += 1
        else:
            refusals += 1

    def expect(condition: bool, text: str) -> None:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL sky: {text}")
            failures += 1

    def f32(value: float) -> float:
        return ctypes.c_float(value).value

    def status(handle) -> MrSkyStatus:
        value = m26_sky_status()
        expect(lib.mr_sky_status(handle, ctypes.byref(value)) == MR_OK,
               "mr_sky_status failed")
        return value

    def read_params(handle) -> MrSkyParams:
        value = m26_sky_params()
        expect(lib.mr_get_sky_params(handle, ctypes.byref(value)) == MR_OK,
               "mr_get_sky_params failed")
        return value

    def frames(handle, count: int) -> None:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL sky mr_begin_frame {index}: {last_error(lib)}")
                failures += 1
                return

    def wait_baked(handle, limit: int = 30) -> None:
        for _ in range(limit):
            value = status(handle)
            if value.pending == 0 and value.generation == value.baked_generation:
                return
            frames(handle, 1)
        print("abi_ctypes: FAIL sky: the runtime environment never finished baking")
        failures += 1

    def shoot(handle, base: Path, suffix: str) -> Path | None:
        target = base.with_name(f"{base.stem}-sky-{suffix}{base.suffix}")
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL sky mr_capture {target}: {last_error(lib)}")
            failures += 1
            return None
        return target

    refuse("mr_set_sky_params?null", lambda: lib.mr_set_sky_params(None, None))
    refuse("mr_get_sky_params?null", lambda: lib.mr_get_sky_params(None, None))
    refuse("mr_sky_bake?null", lambda: lib.mr_sky_bake(None, MR_SKY_BAKE_FULL))
    refuse("mr_sky_status?null", lambda: lib.mr_sky_status(None, None))

    desc = MrDescRetain()
    create_args = argparse.Namespace(driver=args.driver, width=args.width, height=args.height,
                                     msaa=args.msaa, scene_index=-1)
    fill(desc, create_args, asset_root, shader_dir,
         asset_root + b"/assets/models/csm_street.glb")
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL sky mr_create: {last_error(lib)}")
        return failures + 1
    try:
        for _ in range(40):
            ready = ctypes.c_uint32(0)
            pending = ctypes.c_uint32(0)
            if lib.mr_is_scene_ready(handle, ctypes.byref(ready)) != MR_OK or \
                    lib.mr_is_pending_load(handle, ctypes.byref(pending)) != MR_OK:
                failures += 1
                break
            if ready.value and not pending.value:
                break
            frames(handle, 1)
        frames(handle, 3)

        initial = read_params(handle)
        expect(initial.mode == MR_SKY_MODE_LEGACY and
               initial.sun_direction[1] == f32(1.0) and
               initial.sun_color[0] == f32(1.0),
               "the default sky is not the legacy identity")
        initial_status = status(handle)
        expect(initial_status.pending == 0 and initial_status.generation == 0 and
               initial_status.baked_generation == 0 and initial_status.last_bake_ms == 0.0,
               "the initial sky status is not the zero generation")

        short = m26_sky_params()
        short.size = 4
        refuse("mr_set_sky_params?short", lambda: lib.mr_set_sky_params(
            handle, ctypes.byref(short)))
        refuse("mr_get_sky_params?short", lambda: lib.mr_get_sky_params(
            handle, ctypes.byref(short)))
        short_status = m26_sky_status()
        short_status.size = 4
        refuse("mr_sky_status?short", lambda: lib.mr_sky_status(
            handle, ctypes.byref(short_status)))
        bad = m26_sky_params()
        bad.mode = 2
        refuse("mr_set_sky_params?mode", lambda: lib.mr_set_sky_params(
            handle, ctypes.byref(bad)))
        bad = m26_sky_params()
        bad.sun_direction[0] = float("nan")
        refuse("mr_set_sky_params?nan-direction", lambda: lib.mr_set_sky_params(
            handle, ctypes.byref(bad)))
        bad = m26_sky_params()
        bad.zenith_color[2] = float("inf")
        refuse("mr_set_sky_params?inf-colour", lambda: lib.mr_set_sky_params(
            handle, ctypes.byref(bad)))
        bad = m26_sky_params()
        bad.sun_direction[0] = bad.sun_direction[1] = bad.sun_direction[2] = 0.0
        refuse("mr_set_sky_params?zero-direction", lambda: lib.mr_set_sky_params(
            handle, ctypes.byref(bad)))
        refuse("mr_sky_bake?bad-mode", lambda: lib.mr_sky_bake(handle, 2))
        refuse("mr_sky_bake?legacy", lambda: lib.mr_sky_bake(handle, MR_SKY_BAKE_FULL),
               MR_UNAVAILABLE)

        # Negative colour clamps and a non-unit sun direction normalise atomically.
        clamp = m26_sky_params()
        clamp.mode = MR_SKY_MODE_RUNTIME
        clamp.sun_direction[0], clamp.sun_direction[1], clamp.sun_direction[2] = 0.0, 6.0, 0.0
        clamp.sun_color[0], clamp.sun_color[1], clamp.sun_color[2] = -1.0, 0.5, 2.0
        clamp.horizon_color[0] = -0.25
        expect(lib.mr_set_sky_params(handle, ctypes.byref(clamp)) == MR_OK,
               "the clamp round-trip set failed")
        read = read_params(handle)
        expect(read.mode == MR_SKY_MODE_RUNTIME and
               read.sun_direction[1] == f32(1.0) and
               read.sun_color[0] == 0.0 and read.sun_color[1] == f32(0.5) and
               read.sun_color[2] == f32(2.0) and read.horizon_color[0] == 0.0,
               "the sky clamps did not read back")
        queued = status(handle)
        expect(queued.generation == 1, "the sky generation did not advance")
        wait_baked(handle)
        baked = status(handle)
        expect(baked.baked_generation == 1 and baked.pending == 0 and baked.last_bake_ms > 0.0,
               "the first runtime sky bake did not commit")

        if args.capture:
            base = Path(args.capture)
            expect(lib.mr_set_sky_params(handle, ctypes.byref(m26_sky_params())) == MR_OK,
                   "the legacy restore failed")
            frames(handle, 2)
            legacy = shoot(handle, base, "legacy")
            names = ("noon", "dusk", "night")
            shots = {}
            for name in names:
                preset = sky_params_from_preset(name)
                expect(lib.mr_set_sky_params(handle, ctypes.byref(preset)) == MR_OK,
                       f"the {name} preset failed")
                wait_baked(handle)
                shots[name] = shoot(handle, base, name)
            # Explicit FULL rebake of the dusk environment for a QUICK/FULL pair.
            dusk = sky_params_from_preset("dusk")
            expect(lib.mr_set_sky_params(handle, ctypes.byref(dusk)) == MR_OK and
                   lib.mr_sky_bake(handle, MR_SKY_BAKE_FULL) == MR_OK,
                   "the explicit FULL rebake failed")
            wait_baked(handle)
            full = shoot(handle, base, "dusk-full")
            # Twenty consecutive environment switches: no frame may fail, and
            # each generation must reach a committed environment.
            for index in range(20):
                preset = sky_params_from_preset(names[index % 3])
                expect(lib.mr_set_sky_params(handle, ctypes.byref(preset)) == MR_OK,
                       f"the stress switch {index} failed")
                frames(handle, 1)
            wait_baked(handle, 60)
            stress = status(handle)
            expect(stress.pending == 0 and stress.baked_generation == stress.generation,
                   "the 20-switch stress run left a pending bake")
            expect(lib.mr_set_sky_params(handle, ctypes.byref(m26_sky_params())) == MR_OK,
                   "the final legacy restore failed")
            frames(handle, 2)
            returned = shoot(handle, base, "legacy-return")
            if legacy and returned:
                expect(legacy.read_bytes() == returned.read_bytes(),
                       "the returned legacy pixel baseline drifted")
            values = [shots[name].read_bytes() for name in names if shots[name]]
            expect(len(values) == 3 and len(set(values)) == 3,
                   "noon / dusk / night frames are not distinct")
            if full and shots.get("dusk"):
                print(f"abi_ctypes: sky: FULL rebake captured ({full.stat().st_size} B)")
            print("abi_ctypes: sky: legacy / noon / dusk / night / full / "
                  "20-switch stress captured")

        print(f"abi_ctypes: sky: {refusals} refusal(s) verified")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"abi_ctypes: sky: FAIL ({failures} problem(s))")
    return failures


def run_water_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The M27 water body, tier-A params and synchronous analytic sample face."""
    failures = 0
    layout = (
        ("MrWaterDesc sizeof", ctypes.sizeof(MrWaterDesc), 100),
        ("MrWaterDesc.flags", MrWaterDesc.flags.offset, 4),
        ("MrWaterDesc.min_x", MrWaterDesc.min_x.offset, 8),
        ("MrWaterDesc.min_z", MrWaterDesc.min_z.offset, 12),
        ("MrWaterDesc.max_x", MrWaterDesc.max_x.offset, 16),
        ("MrWaterDesc.max_z", MrWaterDesc.max_z.offset, 20),
        ("MrWaterDesc.level", MrWaterDesc.level.offset, 24),
        ("MrWaterDesc.bed_height", MrWaterDesc.bed_height.offset, 28),
        ("MrWaterDesc.flow_x", MrWaterDesc.flow_x.offset, 32),
        ("MrWaterDesc.flow_z", MrWaterDesc.flow_z.offset, 36),
        ("MrWaterDesc.wave_height", MrWaterDesc.wave_height.offset, 40),
        ("MrWaterDesc.wave_length", MrWaterDesc.wave_length.offset, 44),
        ("MrWaterDesc.wave_speed", MrWaterDesc.wave_speed.offset, 48),
        ("MrWaterDesc.shallow_color", MrWaterDesc.shallow_color.offset, 52),
        ("MrWaterDesc.deep_color", MrWaterDesc.deep_color.offset, 64),
        ("MrWaterDesc.absorption", MrWaterDesc.absorption.offset, 76),
        ("MrWaterDesc.roughness", MrWaterDesc.roughness.offset, 80),
        ("MrWaterDesc.refraction", MrWaterDesc.refraction.offset, 84),
        ("MrWaterDesc.foam_width", MrWaterDesc.foam_width.offset, 88),
        ("MrWaterDesc.foam_intensity", MrWaterDesc.foam_intensity.offset, 92),
        ("MrWaterDesc.reserved", MrWaterDesc.reserved.offset, 96),
        ("MR_WATER_DESC_V0_SIZE", MR_WATER_DESC_V0_SIZE, 100),
        ("MrWaterParams sizeof", ctypes.sizeof(MrWaterParams), 36),
        ("MrWaterParams.visible", MrWaterParams.visible.offset, 4),
        ("MrWaterParams.level", MrWaterParams.level.offset, 8),
        ("MrWaterParams.flow_x", MrWaterParams.flow_x.offset, 12),
        ("MrWaterParams.flow_z", MrWaterParams.flow_z.offset, 16),
        ("MrWaterParams.wave_height", MrWaterParams.wave_height.offset, 20),
        ("MrWaterParams.wave_speed", MrWaterParams.wave_speed.offset, 24),
        ("MrWaterParams.foam_intensity", MrWaterParams.foam_intensity.offset, 28),
        ("MrWaterParams.roughness", MrWaterParams.roughness.offset, 32),
        ("MR_WATER_PARAMS_V0_SIZE", MR_WATER_PARAMS_V0_SIZE, 36),
        ("MrWaterSample sizeof", ctypes.sizeof(MrWaterSample), 28),
        ("MrWaterSample.inside", MrWaterSample.inside.offset, 4),
        ("MrWaterSample.surface_y", MrWaterSample.surface_y.offset, 8),
        ("MrWaterSample.depth", MrWaterSample.depth.offset, 12),
        ("MrWaterSample.normal", MrWaterSample.normal.offset, 16),
        ("MR_WATER_SAMPLE_V0_SIZE", MR_WATER_SAMPLE_V0_SIZE, 28),
        ("MR_WATER_MAX_BODIES", MR_WATER_MAX_BODIES, 8),
        ("MR_WATER_MAX_WAVE_HEIGHT", MR_WATER_MAX_WAVE_HEIGHT, 4.0),
        ("MR_WATER_MAX_FLOW", MR_WATER_MAX_FLOW, 50.0),
        ("MR_WATER_MAX_ABSORPTION", MR_WATER_MAX_ABSORPTION, 20.0),
        ("MR_WATER_FLAG_WAVES", MR_WATER_FLAG_WAVES, 1),
        ("MR_WATER_FLAG_FLOW", MR_WATER_FLAG_FLOW, 2),
        ("MR_WATER_FLAG_FOAM", MR_WATER_FLAG_FOAM, 4),
        ("MR_WATER_FLAG_REFRACTION", MR_WATER_FLAG_REFRACTION, 8),
        ("MR_WATER_FLAG_REFLECTION", MR_WATER_FLAG_REFLECTION, 16),
        ("MR_WATER_FLAG_RECEIVE_SHADOWS", MR_WATER_FLAG_RECEIVE_SHADOWS, 32),
    )
    for label, got, want in layout:
        if got != want:
            print(f"abi_ctypes: FAIL {label} is {got}, the header says {want}")
            failures += 1
    if failures:
        return failures

    refusals = 0

    def refuse(entry: str, call, want: int = MR_INVALID_ARGUMENT) -> None:
        nonlocal refusals, failures
        got = call()
        message = last_error(lib)
        if got != want or not message:
            print(f"abi_ctypes: FAIL water: {entry} answered {got} {message!r}, "
                  f"wanted {want} with a reason")
            failures += 1
        else:
            refusals += 1

    def expect(condition: bool, text: str) -> None:
        nonlocal failures
        if not condition:
            print(f"abi_ctypes: FAIL water: {text}")
            failures += 1

    def f32(value: float) -> float:
        return ctypes.c_float(value).value

    def frames(handle, count: int) -> None:
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL water mr_begin_frame {index}: {last_error(lib)}")
                failures += 1
                return

    def shoot(handle, base: Path, suffix: str) -> Path | None:
        target = base.with_name(f"{base.stem}-water-{suffix}{base.suffix}")
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL water mr_capture {target}: {last_error(lib)}")
            failures += 1
            return None
        return target

    def get_params(handle, wid: int) -> MrWaterParams:
        value = m27_water_params()
        expect(lib.mr_water_get_params(handle, wid, ctypes.byref(value)) == MR_OK,
               f"mr_water_get_params({wid}) failed")
        return value

    def sample(handle, wid: int, x: float, z: float) -> MrWaterSample:
        value = m27_water_sample()
        expect(lib.mr_water_sample(handle, wid, x, z, ctypes.byref(value)) == MR_OK,
               f"mr_water_sample({wid}, {x}, {z}) failed")
        return value

    def create(handle, desc: MrWaterDesc) -> int:
        wid = ctypes.c_uint32(0)
        rc = lib.mr_water_create(handle, ctypes.byref(desc), ctypes.byref(wid))
        if rc != MR_OK:
            print(f"abi_ctypes: FAIL water mr_water_create: {last_error(lib)}")
            failures += 1
            return 0
        return wid.value

    null_desc = m27_water_desc()
    null_params = m27_water_params()
    null_sample = m27_water_sample()
    refuse("mr_water_create?null", lambda: lib.mr_water_create(None, None, None))
    refuse("mr_water_destroy?null", lambda: lib.mr_water_destroy(None, 1))
    refuse("mr_water_set_params?null",
           lambda: lib.mr_water_set_params(None, 1, None))
    refuse("mr_water_get_params?null",
           lambda: lib.mr_water_get_params(None, 1, None))
    refuse("mr_water_sample?null",
           lambda: lib.mr_water_sample(None, 1, 0.0, 0.0, None))

    desc = MrDescRetain()
    create_args = argparse.Namespace(driver=args.driver, width=args.width,
                                     height=args.height, msaa=args.msaa,
                                     scene_index=-1)
    fill(desc, create_args, asset_root, shader_dir,
         asset_root + b"/assets/models/csm_street.glb")
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL water mr_create: {last_error(lib)}")
        return failures + 1
    try:
        for _ in range(40):
            ready = ctypes.c_uint32(0)
            pending = ctypes.c_uint32(0)
            assert lib.mr_is_scene_ready(handle, ctypes.byref(ready)) == MR_OK
            assert lib.mr_is_pending_load(handle, ctypes.byref(pending)) == MR_OK
            if ready.value and not pending.value:
                break
            frames(handle, 1)
        frames(handle, 3)
        # Unknown id is rejected before any body exists.
        refuse("destroy?unknown", lambda: lib.mr_water_destroy(handle, 999))
        refuse("set_params?unknown",
               lambda: lib.mr_water_set_params(handle, 999, ctypes.byref(null_params)))
        refuse("get_params?unknown",
               lambda: lib.mr_water_get_params(handle, 999, ctypes.byref(null_params)))
        refuse("sample?unknown",
               lambda: lib.mr_water_sample(handle, 999, 0.0, 0.0,
                                           ctypes.byref(null_sample)))

        capture_base = Path(args.capture) if args.capture else None
        if capture_base:
            shoot(handle, capture_base, "base")

        # Whole-field desc rejection: size, flags, reserved, bounds, finite and
        # wave_length; a failed create must not consume an id.
        bad = m27_water_desc()
        bad.size = MR_WATER_DESC_V0_SIZE - 4
        refuse("create?size", lambda: lib.mr_water_create(
            handle, ctypes.byref(bad), ctypes.byref(ctypes.c_uint32())))
        bad = m27_water_desc()
        bad.flags = 1 << 10
        refuse("create?unknown-flags", lambda: lib.mr_water_create(
            handle, ctypes.byref(bad), ctypes.byref(ctypes.c_uint32())))
        bad = m27_water_desc()
        bad.reserved = 1
        refuse("create?reserved", lambda: lib.mr_water_create(
            handle, ctypes.byref(bad), ctypes.byref(ctypes.c_uint32())))
        bad = m27_water_desc()
        bad.min_x = 30.0
        refuse("create?inverted-bounds", lambda: lib.mr_water_create(
            handle, ctypes.byref(bad), ctypes.byref(ctypes.c_uint32())))
        bad = m27_water_desc()
        bad.wave_length = 0.0
        refuse("create?wave-length", lambda: lib.mr_water_create(
            handle, ctypes.byref(bad), ctypes.byref(ctypes.c_uint32())))
        bad = m27_water_desc()
        bad.flow_x = float("nan")
        refuse("create?non-finite", lambda: lib.mr_water_create(
            handle, ctypes.byref(bad), ctypes.byref(ctypes.c_uint32())))

        # Clamping is landed at create and echoed by get_params.
        clamped = m27_water_desc()
        clamped.flow_x, clamped.flow_z = 80.0, 0.0
        clamped.wave_height = 9.0
        clamped.wave_speed = 99.0
        clamped.absorption = 77.0
        clamped.roughness = -0.5
        clamped.shallow_color[0] = -1.0
        wid = create(handle, clamped)
        expect(wid == 1, f"first id should be 1, got {wid}")
        cp = get_params(handle, wid)
        expect(f32(cp.flow_x) == MR_WATER_MAX_FLOW and f32(cp.flow_z) == 0.0,
               f"flow clamp lost direction: {cp.flow_x}, {cp.flow_z}")
        expect(f32(cp.wave_height) == MR_WATER_MAX_WAVE_HEIGHT,
               f"wave_height clamp: {cp.wave_height}")
        expect(f32(cp.wave_speed) == MR_WATER_MAX_FLOW,
               f"wave_speed clamp: {cp.wave_speed}")
        expect(f32(cp.roughness) == 0.0, f"roughness clamp: {cp.roughness}")

        bad_params = m27_water_params()
        bad_params.size = MR_WATER_PARAMS_V0_SIZE - 4
        refuse("set_params?size", lambda: lib.mr_water_set_params(
            handle, wid, ctypes.byref(bad_params)))
        bad_params = m27_water_params()
        bad_params.level = float("inf")
        refuse("set_params?non-finite", lambda: lib.mr_water_set_params(
            handle, wid, ctypes.byref(bad_params)))
        bad_sample = m27_water_sample()
        bad_sample.size = MR_WATER_SAMPLE_V0_SIZE - 4
        refuse("sample?size", lambda: lib.mr_water_sample(
            handle, wid, 0.0, 0.0, ctypes.byref(bad_sample)))
        refuse("sample?nan-x", lambda: lib.mr_water_sample(
            handle, wid, float("nan"), 0.0, ctypes.byref(m27_water_sample())))

        # Reset to the canonical water body for sampling, visibility and sweep.
        p = m27_water_params()
        expect(lib.mr_water_set_params(handle, wid, ctypes.byref(p)) == MR_OK,
               "canonical set_params failed")
        frames(handle, 6)
        s = sample(handle, wid, 0.0, 0.0)
        expect(s.inside == 1 and abs(f32(s.surface_y)) <= 0.25 + 1.0e-4,
               f"interior sample is inconsistent: inside={s.inside}, y={s.surface_y}")
        nlen = math.sqrt(sum(v * v for v in s.normal))
        expect(s.normal[1] > 0.0 and abs(nlen - 1.0) < 1.0e-3,
               f"interior normal is not a unit upward vector: {list(s.normal)}")
        expect(f32(s.surface_y - 0.0) <= f32(s.depth) + 1.0e-3,
               "sample depth is smaller than surface height over the flat bed")
        outside = sample(handle, wid, 1000.0, 1000.0)
        expect(outside.inside == 0 and outside.surface_y == 0.0 and
               outside.depth == 0.0 and list(outside.normal) == [0.0, 0.0, 0.0],
               "outside sample must be zeroed")
        first_surface = f32(s.surface_y)
        frames(handle, 12)
        second_surface = f32(sample(handle, wid, 0.0, 0.0).surface_y)
        expect(abs(second_surface - first_surface) > 1.0e-4,
               "wave phase did not advance across frames")
        p.wave_speed = 0.0
        expect(lib.mr_water_set_params(handle, wid, ctypes.byref(p)) == MR_OK,
               "freeze set_params failed")
        frames(handle, 2)
        frozen = f32(sample(handle, wid, 0.0, 0.0).surface_y)
        frames(handle, 6)
        expect(f32(sample(handle, wid, 0.0, 0.0).surface_y) == frozen,
               "wave_speed = 0 must freeze the analytic phase")
        p.wave_speed = 2.0
        expect(lib.mr_water_set_params(handle, wid, ctypes.byref(p)) == MR_OK,
               "resume set_params failed")

        if capture_base:
            shoot(handle, capture_base, "visible")

        # Visible toggle drives the zero-copy / zero-pass branch and back.
        p.visible = 0
        expect(lib.mr_water_set_params(handle, wid, ctypes.byref(p)) == MR_OK,
               "hide set_params failed")
        frames(handle, 3)
        hidden = sample(handle, wid, 0.0, 0.0)
        expect(hidden.inside == 0 and hidden.surface_y == 0.0,
               "hidden body must report inside = 0")
        if capture_base:
            shoot(handle, capture_base, "hidden")
        p.visible = 1
        expect(lib.mr_water_set_params(handle, wid, ctypes.byref(p)) == MR_OK,
               "show set_params failed")

        # Eight simultaneous bodies, ninth rejected, ids monotonic after destroy.
        ids = [wid]
        for index in range(1, MR_WATER_MAX_BODIES):
            extra = m27_water_desc()
            offset = 40.0 * index
            extra.min_x, extra.max_x = offset - 15.0, offset + 15.0
            extra.min_z, extra.max_z = -15.0, 15.0
            ids.append(create(handle, extra))
        expect(ids == list(range(1, MR_WATER_MAX_BODIES + 1)),
               f"water ids are not monotonic: {ids}")
        ninth = m27_water_desc()
        ninth.min_x, ninth.max_x = 400.0, 430.0
        refused_id = ctypes.c_uint32(0)
        refuse("create?ninth", lambda: lib.mr_water_create(
            handle, ctypes.byref(ninth), ctypes.byref(refused_id)))
        frames(handle, 3)
        expect(lib.mr_water_destroy(handle, ids[-1]) == MR_OK,
               "destroy last water failed")
        # 120-frame sweep along the shoreline with the remaining bodies active.
        frames(handle, 120)
        replacement = m27_water_desc()
        replacement.min_x, replacement.max_x = 400.0, 430.0
        next_id = create(handle, replacement)
        expect(next_id == MR_WATER_MAX_BODIES + 1,
               f"destroyed id was reused: {next_id}")
        for body_id in ids[:-1] + [next_id]:
            expect(lib.mr_water_destroy(handle, body_id) == MR_OK,
                   f"destroy({body_id}) failed")
        frames(handle, 4)
        if capture_base:
            shoot(handle, capture_base, "after")
        print(f"abi_ctypes: water: {refusals} refusal(s) verified, "
              f"8-body cap, id monotonicity and 120-frame sweep held")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"abi_ctypes: water: FAIL ({failures} problem(s))")
    return failures


class _M24ClipInfo(ctypes.Structure):
    _fields_ = [
        ("size", ctypes.c_uint32),
        ("clip_index", ctypes.c_uint32),
        ("duration", ctypes.c_float),
    ]


def run_taa_layers_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The M24 face: motion-vector TAA params, 4-layer mixing and clip events."""
    failures = 0
    layout = (
        ("MrTaaParams sizeof", ctypes.sizeof(MrTaaParams), 12),
        ("MrTaaParams.history_weight", MrTaaParams.history_weight.offset, 4),
        ("MrTaaParams.sharpening", MrTaaParams.sharpening.offset, 8),
        ("MR_TAA_PARAMS_V0_SIZE", MR_TAA_PARAMS_V0_SIZE, 12),
        ("MrEntityClipLayerParams sizeof",
         ctypes.sizeof(MrEntityClipLayerParams), 28),
        ("MrEntityClipLayerParams.layer", MrEntityClipLayerParams.layer.offset, 4),
        ("MrEntityClipLayerParams.clip_index",
         MrEntityClipLayerParams.clip_index.offset, 8),
        ("MrEntityClipLayerParams.flags", MrEntityClipLayerParams.flags.offset, 12),
        ("MrEntityClipLayerParams.time", MrEntityClipLayerParams.time.offset, 16),
        ("MrEntityClipLayerParams.speed", MrEntityClipLayerParams.speed.offset, 20),
        ("MrEntityClipLayerParams.weight", MrEntityClipLayerParams.weight.offset, 24),
        ("MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE",
         MR_ENTITY_CLIP_LAYER_PARAMS_V0_SIZE, 28),
        ("MrClipEventDesc sizeof", ctypes.sizeof(MrClipEventDesc), 16),
        ("MrClipEventDesc.clip_index", MrClipEventDesc.clip_index.offset, 4),
        ("MrClipEventDesc.event_id", MrClipEventDesc.event_id.offset, 8),
        ("MrClipEventDesc.time_seconds", MrClipEventDesc.time_seconds.offset, 12),
        ("MR_CLIP_EVENT_DESC_V0_SIZE", MR_CLIP_EVENT_DESC_V0_SIZE, 16),
        ("MrClipEventTrigger sizeof", ctypes.sizeof(MrClipEventTrigger), 20),
        ("MrClipEventTrigger.clip_index", MrClipEventTrigger.clip_index.offset, 4),
        ("MrClipEventTrigger.event_id", MrClipEventTrigger.event_id.offset, 8),
        ("MrClipEventTrigger.layer", MrClipEventTrigger.layer.offset, 12),
        ("MrClipEventTrigger.clip_time", MrClipEventTrigger.clip_time.offset, 16),
        ("MR_CLIP_EVENT_TRIGGER_V0_SIZE", MR_CLIP_EVENT_TRIGGER_V0_SIZE, 20),
        ("MR_ENTITY_CLIP_MAX_LAYERS", MR_ENTITY_CLIP_MAX_LAYERS, 4),
        ("MR_CLIP_EVENT_MAX_PER_CLIP", MR_CLIP_EVENT_MAX_PER_CLIP, 64),
        ("MR_CLIP_EVENT_MAX_TOTAL", MR_CLIP_EVENT_MAX_TOTAL, 1024),
        ("MR_ENTITY_CLIP_EVENT_QUEUE", MR_ENTITY_CLIP_EVENT_QUEUE, 64),
        ("MR_ENTITY_CLIP_LAYER_ALL", MR_ENTITY_CLIP_LAYER_ALL, 0xFFFFFFFF),
        ("MR_ENTITY_CLIP_LAYER_FLAG_LOOP", MR_ENTITY_CLIP_LAYER_FLAG_LOOP, 1),
        ("MR_ENTITY_CLIP_LAYER_FLAG_PAUSED", MR_ENTITY_CLIP_LAYER_FLAG_PAUSED, 2),
        ("MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE", MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE, 4),
    )
    for label, got, want in layout:
        if got != want:
            print(f"abi_ctypes: FAIL taa-layers {label} is {got}, header says {want}")
            failures += 1
    if failures:
        return failures

    def refuse(entry, call, want=MR_INVALID_ARGUMENT):
        nonlocal failures
        got = call()
        message = last_error(lib)
        if got != want or not message:
            print(f"abi_ctypes: FAIL taa-layers {entry} answered {got} {message!r}, "
                  f"wanted {want}")
            failures += 1

    def frames(handle, count):
        nonlocal failures
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL taa-layers mr_begin_frame {index}: "
                      f"{last_error(lib)}")
                failures += 1
                return

    def shoot(handle, base, suffix):
        nonlocal failures
        target = base.with_name(f"{base.stem}-taa-layers-{suffix}{base.suffix}")
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers capture {target}: {last_error(lib)}")
            failures += 1
        return target

    taa = m24_taa_params()
    layer = m24_layer_params()
    event = m24_event_desc()
    trigger = m24_event_trigger()
    out_event = ctypes.c_uint32(0)
    out_count = ctypes.c_uint32(0)
    refuse("mr_set_taa_params?null", lambda: lib.mr_set_taa_params(None, None))
    refuse("mr_get_taa_params?null", lambda: lib.mr_get_taa_params(None, None))
    refuse("mr_entity_clip_layer_set?null",
           lambda: lib.mr_entity_clip_layer_set(None, 0, None))
    refuse("mr_entity_clip_layer_clear?null",
           lambda: lib.mr_entity_clip_layer_clear(None, 0, 0))
    refuse("mr_entity_clip_crossfade?null",
           lambda: lib.mr_entity_clip_crossfade(None, 0, 0, None, 0.0))
    refuse("mr_clip_event_add?null", lambda: lib.mr_clip_event_add(None, None, None))
    refuse("mr_entity_clip_poll_events?null",
           lambda: lib.mr_entity_clip_poll_events(None, 0, None, 0, None))

    model = asset_root + b"/assets/models/animation_layers.glb"
    desc = MrDescRetain()
    create_args = argparse.Namespace(driver=args.driver, width=args.width,
                                     height=args.height, msaa=1, scene_index=-1)
    fill(desc, create_args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL taa-layers mr_create: {last_error(lib)}")
        return failures + 1
    try:
        ok, _ = wait_for_scene(lib, handle, "taa-layers")
        if not ok:
            return failures + 1
        # TAA params are invisible before TAA is turned on.
        refuse("set_taa_params?taa-off",
               lambda: lib.mr_set_taa_params(handle, ctypes.byref(taa)),
               MR_UNAVAILABLE)
        toggles = _GROUP_TYPES_TIER_B[0][2]()
        toggles.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE
        toggles.taa = 1
        if lib.mr_set_pass_toggle_params(handle, ctypes.byref(toggles)) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers taa toggle: {last_error(lib)}")
            failures += 1
        frames(handle, 2)
        taa.history_weight = 0.75
        taa.sharpening = 0.2
        if lib.mr_set_taa_params(handle, ctypes.byref(taa)) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers set params: {last_error(lib)}")
            failures += 1
        readback = m24_taa_params()
        if lib.mr_get_taa_params(handle, ctypes.byref(readback)) != MR_OK or \
                abs(readback.history_weight - 0.75) > 1e-4 or \
                abs(readback.sharpening - 0.2) > 1e-4:
            print(f"abi_ctypes: FAIL taa-layers get params: {last_error(lib)}")
            failures += 1

        # Find an entity touched by at least two clips (walking / running).
        count = query_one(lib, "mr_entity_count", handle)
        entity = 0
        durations = []
        for candidate in range(count):
            probe = ctypes.c_uint32(0)
            if lib.mr_entity_clip_info(handle, candidate, 0, None,
                                       ctypes.byref(probe)) != MR_OK:
                continue
            if probe.value >= 2:
                clips = (_M24ClipInfo * probe.value)()
                filled = ctypes.c_uint32(0)
                if lib.mr_entity_clip_info(handle, candidate, probe.value, clips,
                                           ctypes.byref(filled)) == MR_OK:
                    durations = [(clips[i].clip_index, clips[i].duration)
                                 for i in range(filled.value)]
                    entity = candidate
                    break
        if not durations:
            print("abi_ctypes: FAIL taa-layers fixture has no multi-clip entity")
            return failures + 1

        event_ids = []
        for index, (clip, duration) in enumerate(durations[:2]):
            for slot in range(2):
                event = m24_event_desc()
                event.clip_index = clip
                event.event_id = 100 + index * 10 + slot
                event.time_seconds = duration * (0.15 + 0.25 * slot)
                if lib.mr_clip_event_add(handle, ctypes.byref(event),
                                         ctypes.byref(out_event)) != MR_OK:
                    print(f"abi_ctypes: FAIL taa-layers clip_event_add: "
                          f"{last_error(lib)}")
                    failures += 1
                else:
                    event_ids.append(event.event_id)
        # The additive layer on layer 1 and the base layer on layer 0.
        first = m24_layer_params()
        first.layer = 0
        first.clip_index = durations[0][0]
        first.flags = MR_ENTITY_CLIP_LAYER_FLAG_LOOP
        first.weight = 1.0
        second = m24_layer_params()
        second.layer = 1
        second.clip_index = durations[1][0]
        second.flags = (MR_ENTITY_CLIP_LAYER_FLAG_LOOP |
                        MR_ENTITY_CLIP_LAYER_FLAG_ADDITIVE)
        second.weight = 0.5
        if lib.mr_entity_clip_layer_set(handle, entity,
                                        ctypes.byref(first)) != MR_OK or \
                lib.mr_entity_clip_layer_set(handle, entity,
                                             ctypes.byref(second)) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers layer_set: {last_error(lib)}")
            failures += 1
        # Playback on a layer table is refused; edit the layer instead.
        playback_cls = next(e[2] for e in _GROUP_TYPES_TIER_A
                            if e[0] == "MrPlaybackParams")
        playback = playback_cls()
        playback.size = 20
        playback.loop = 1
        playback.speed = 1.0
        refuse("set_playback?layered",
               lambda: lib.mr_entity_clip_set_playback(
                   handle, entity, ctypes.byref(playback)), MR_UNAVAILABLE)

        def drain():
            got = []
            for _ in range(4):
                out = (MrClipEventTrigger * MR_ENTITY_CLIP_EVENT_QUEUE)()
                count_out = ctypes.c_uint32(0)
                if lib.mr_entity_clip_poll_events(
                        handle, entity, out, MR_ENTITY_CLIP_EVENT_QUEUE,
                        ctypes.byref(count_out)) != MR_OK:
                    print("abi_ctypes: FAIL taa-layers poll_events")
                    failures += 1
                    return got
                got.extend((out[i].layer, out[i].event_id, round(out[i].clip_time, 4))
                           for i in range(count_out.value))
            return got

        # Two identical dt / seed sequences must produce identical event FIFO.
        drain()
        frames(handle, 60)
        first_run = drain()
        for _ in range(2):
            lib.mr_entity_clip_layer_clear(handle, entity, 0)
            lib.mr_entity_clip_layer_clear(handle, entity, 1)
            lib.mr_entity_clip_layer_set(handle, entity, ctypes.byref(first))
            lib.mr_entity_clip_layer_set(handle, entity, ctypes.byref(second))
            drain()
        frames(handle, 60)
        second_run = drain()
        if not first_run or first_run != second_run:
            print(f"abi_ctypes: FAIL taa-layers event sequence mismatch: "
                  f"{first_run} vs {second_run}")
            failures += 1
        # Crossfade to the running clip over 0.25 s, then verify events survive.
        fade = playback_cls()
        fade.size = 20
        fade.loop = 1
        fade.speed = 1.0
        if lib.mr_entity_clip_crossfade(handle, entity, durations[1][0],
                                        ctypes.byref(fade), 0.25) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers crossfade: {last_error(lib)}")
            failures += 1
        frames(handle, 30)
        after_fade = drain()
        if not after_fade:
            print("abi_ctypes: FAIL taa-layers no events after crossfade")
            failures += 1
        if lib.mr_entity_clip_layer_clear(
                handle, entity, MR_ENTITY_CLIP_LAYER_ALL) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers clear all: {last_error(lib)}")
            failures += 1
        # Legacy single clip still works after clearing layers.
        if lib.mr_entity_clip_bind(handle, entity, durations[0][0]) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers legacy bind: {last_error(lib)}")
            failures += 1
        frames(handle, 30)
        if lib.mr_entity_clip_unbind(handle, entity) != MR_OK:
            print(f"abi_ctypes: FAIL taa-layers legacy unbind: {last_error(lib)}")
            failures += 1

        if args.capture:
            base = Path(args.capture)
            shoot(handle, base, "taa-layers")
        print(f"abi_ctypes: taa-layers: TAA params, {len(durations)} clip(s), "
              f"{len(event_ids)} event(s), {len(first_run)} FIFO trigger(s) "
              f"deterministic, crossfade and legacy path held")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"abi_ctypes: taa-layers: FAIL ({failures} problem(s))")
    return failures


def run_instances_arm(lib, args, asset_root: bytes, shader_dir: bytes) -> int:
    """The M25 face: static instance groups, HZB toggle, incremental edits."""
    failures = 0
    layout = (
        ("MrInstanceGroupDesc sizeof", ctypes.sizeof(MrInstanceGroupDesc), 16),
        ("MrInstanceGroupDesc.prototype_entity",
         MrInstanceGroupDesc.prototype_entity.offset, 4),
        ("MrInstanceGroupDesc.max_instances",
         MrInstanceGroupDesc.max_instances.offset, 8),
        ("MrInstanceGroupDesc.flags", MrInstanceGroupDesc.flags.offset, 12),
        ("MR_INSTANCE_GROUP_DESC_V0_SIZE", MR_INSTANCE_GROUP_DESC_V0_SIZE, 16),
        ("MrInstanceTransform sizeof", ctypes.sizeof(MrInstanceTransform), 56),
        ("MrInstanceTransform.translation", MrInstanceTransform.translation.offset, 0),
        ("MrInstanceTransform.rotation", MrInstanceTransform.rotation.offset, 12),
        ("MrInstanceTransform.scale", MrInstanceTransform.scale.offset, 28),
        ("MrInstanceTransform.color", MrInstanceTransform.color.offset, 40),
        ("MR_INSTANCE_TRANSFORM_STRIDE", MR_INSTANCE_TRANSFORM_STRIDE, 56),
        ("MR_INSTANCE_GROUP_MAX_INSTANCES", MR_INSTANCE_GROUP_MAX_INSTANCES, 65536),
        ("MR_INSTANCE_GROUP_MAX_GROUPS", MR_INSTANCE_GROUP_MAX_GROUPS, 64),
        ("MR_INSTANCE_GROUP_TOTAL_MAX", MR_INSTANCE_GROUP_TOTAL_MAX, 262144),
        ("MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE",
         MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE, 28),
        ("MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE",
         MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE, 32),
        ("MrPassToggleParams sizeof", ctypes.sizeof(_GROUP_TYPES_TIER_B[0][2]), 32),
    )
    for label, got, want in layout:
        if got != want:
            print(f"abi_ctypes: FAIL instances {label} is {got}, header says {want}")
            failures += 1
    if failures:
        return failures

    def refuse(entry, call, want=MR_INVALID_ARGUMENT):
        nonlocal failures
        got = call()
        message = last_error(lib)
        if got != want or not message:
            print(f"abi_ctypes: FAIL instances {entry} answered {got} {message!r}, "
                  f"wanted {want}")
            failures += 1

    def frames(handle, count):
        nonlocal failures
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                print(f"abi_ctypes: FAIL instances mr_begin_frame {index}: "
                      f"{last_error(lib)}")
                failures += 1
                return

    def shoot(handle, base, suffix):
        target = base.with_name(f"{base.stem}-instances-{suffix}{base.suffix}")
        if lib.mr_capture(handle, str(target).encode("utf-8")) != MR_OK:
            print(f"abi_ctypes: FAIL instances capture {target}: {last_error(lib)}")
            failures += 1
        return target

    desc_in = m25_group_desc()
    transform_in = m25_transform(0.0, 0.0, 0.0)
    out_group = ctypes.c_uint32(0)
    refuse("mr_instance_group_create?null",
           lambda: lib.mr_instance_group_create(None, None, None))
    refuse("mr_instance_group_destroy?null",
           lambda: lib.mr_instance_group_destroy(None, 1))
    refuse("mr_instance_group_set_transforms?null",
           lambda: lib.mr_instance_group_set_transforms(None, 1, None, 0))
    refuse("mr_instance_group_update_transforms?null",
           lambda: lib.mr_instance_group_update_transforms(None, 1, 0, None, 0))
    refuse("mr_instance_group_set_visible?null",
           lambda: lib.mr_instance_group_set_visible(None, 1, 1))

    model = asset_root + b"/assets/models/instance_stress.glb"
    desc = MrDescRetain()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL instances mr_create: {last_error(lib)}")
        return failures + 1
    try:
        ok, _ = wait_for_scene(lib, handle, "instances")
        if not ok:
            return failures + 1
        # Freeze the villagers' sway so the off / on / hidden captures compare
        # the same pose; restored before the skinned crowd baseline.
        playback_cls = next(e[2] for e in _GROUP_TYPES_TIER_A
                            if e[0] == "MrPlaybackParams")
        saved_playback = playback_cls()
        saved_playback.size = 20
        if lib.mr_get_playback_params(handle, ctypes.byref(saved_playback)) != MR_OK:
            print(f"abi_ctypes: FAIL instances playback readback: {last_error(lib)}")
            failures += 1
        frozen_playback = playback_cls()
        frozen_playback.size = 20
        frozen_playback.loop = saved_playback.loop
        frozen_playback.speed = saved_playback.speed
        frozen_playback.paused = 1
        if lib.mr_set_playback_params(handle, ctypes.byref(frozen_playback)) != MR_OK:
            print(f"abi_ctypes: FAIL instances pause: {last_error(lib)}")
            failures += 1
        frames(handle, 2)
        # The fixture's first static node is the prototype; the second node
        # carries a skin and must be refused.
        desc_in.prototype_entity = 1
        desc_in.max_instances = 0
        refuse("create?zero-max", lambda: lib.mr_instance_group_create(
            handle, ctypes.byref(desc_in), ctypes.byref(out_group)))
        desc_in.max_instances = 1024
        desc_in.flags = 1
        refuse("create?bad-flags", lambda: lib.mr_instance_group_create(
            handle, ctypes.byref(desc_in), ctypes.byref(out_group)))
        desc_in.flags = 0
        desc_in.prototype_entity = 0xFFFFFFFF
        refuse("create?bad-prototype", lambda: lib.mr_instance_group_create(
            handle, ctypes.byref(desc_in), ctypes.byref(out_group)))
        desc_in.prototype_entity = 0
        desc_in.max_instances = 10000
        if lib.mr_instance_group_create(
                handle, ctypes.byref(desc_in), ctypes.byref(out_group)) != MR_OK:
            print(f"abi_ctypes: FAIL instances create: {last_error(lib)}")
            return failures + 1
        gid = out_group.value

        transforms = (MrInstanceTransform * 10000)()
        for index in range(10000):
            item = transforms[index]
            item.translation[0] = (index % 100) * 1.5 - 75.0
            item.translation[1] = 0.0
            item.translation[2] = (index // 100) * 1.5 - 75.0
            item.rotation[3] = 1.0
            item.scale[0] = item.scale[1] = item.scale[2] = 0.4
            item.color[0] = item.color[1] = item.color[2] = item.color[3] = 1.0
        if lib.mr_instance_group_set_transforms(
                handle, gid, transforms, 10000) != MR_OK:
            print(f"abi_ctypes: FAIL instances set_transforms: {last_error(lib)}")
            failures += 1
        refuse("update_transforms?past-end",
               lambda: lib.mr_instance_group_update_transforms(
                   handle, gid, 9995, transforms, 10))
        patch = (MrInstanceTransform * 4)()
        for index in range(4):
            patch[index] = transforms[16 + index]
            patch[index].translation[0] = 3.0 + index
        if lib.mr_instance_group_update_transforms(
                handle, gid, 16, patch, 4) != MR_OK:
            print(f"abi_ctypes: FAIL instances update_transforms: {last_error(lib)}")
            failures += 1
        frames(handle, 6)
        if args.capture:
            base = Path(args.capture)
            shoot(handle, base, "off")

        # HZB toggle round trip; a backend without the path must refuse with
        # UNAVAILABLE and leave the stored flag unchanged.
        toggles = _GROUP_TYPES_TIER_B[0][2]()
        toggles.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE
        if lib.mr_get_pass_toggle_params(handle, ctypes.byref(toggles)) != MR_OK:
            print(f"abi_ctypes: FAIL instances read current toggles: {last_error(lib)}")
            failures += 1
        toggles.occlusion_culling = 1
        rc = lib.mr_set_pass_toggle_params(handle, ctypes.byref(toggles))
        if rc not in (MR_OK, MR_UNAVAILABLE):
            print(f"abi_ctypes: FAIL instances occlusion toggle: {rc} "
                  f"{last_error(lib)}")
            failures += 1
        readback = _GROUP_TYPES_TIER_B[0][2]()
        readback.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE
        if lib.mr_get_pass_toggle_params(handle, ctypes.byref(readback)) != MR_OK \
                or readback.occlusion_culling != (1 if rc == MR_OK else 0):
            print("abi_ctypes: FAIL instances occlusion readback")
            failures += 1
        # M25-03 CPU coarse fallback: explicit opt-in field round trip, restored
        # to 0 before the frames below so the GPU path stays the one exercised.
        cpu_toggle = _GROUP_TYPES_TIER_B[0][2]()
        cpu_toggle.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE
        if lib.mr_get_pass_toggle_params(handle, ctypes.byref(cpu_toggle)) != MR_OK:
            print(f"abi_ctypes: FAIL instances cpu toggle readback: {last_error(lib)}")
            failures += 1
        cpu_toggle.occlusion_culling_cpu = 1
        if lib.mr_set_pass_toggle_params(handle, ctypes.byref(cpu_toggle)) != MR_OK:
            print(f"abi_ctypes: FAIL instances cpu occlusion enable: {last_error(lib)}")
            failures += 1
        readback = _GROUP_TYPES_TIER_B[0][2]()
        readback.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE
        if lib.mr_get_pass_toggle_params(handle, ctypes.byref(readback)) != MR_OK \
                or readback.occlusion_culling_cpu != 1:
            print("abi_ctypes: FAIL instances cpu occlusion readback")
            failures += 1
        cpu_toggle.occlusion_culling_cpu = 0
        if lib.mr_set_pass_toggle_params(handle, ctypes.byref(cpu_toggle)) != MR_OK:
            print(f"abi_ctypes: FAIL instances cpu occlusion disable: {last_error(lib)}")
            failures += 1
        readback = _GROUP_TYPES_TIER_B[0][2]()
        readback.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE
        if lib.mr_get_pass_toggle_params(handle, ctypes.byref(readback)) != MR_OK \
                or readback.occlusion_culling_cpu != 0:
            print("abi_ctypes: FAIL instances cpu occlusion disable readback")
            failures += 1
        frames(handle, 6)
        if args.capture:
            shoot(handle, base, "on")

        # Full group visibility switch and a 100-edits-per-second burst.
        if lib.mr_instance_group_set_visible(handle, gid, 0) != MR_OK:
            print(f"abi_ctypes: FAIL instances hide: {last_error(lib)}")
            failures += 1
        frames(handle, 4)
        if args.capture:
            shoot(handle, base, "hidden")
        if lib.mr_instance_group_set_visible(handle, gid, 1) != MR_OK:
            print(f"abi_ctypes: FAIL instances show: {last_error(lib)}")
            failures += 1

        import time
        duration = 0.0
        added = []
        for index in range(100):
            start = time.perf_counter()
            created = ctypes.c_uint32(0xFFFFFFFF)
            if lib.mr_entity_add(handle, 0, ctypes.byref(created)) != MR_OK:
                print(f"abi_ctypes: FAIL instances entity_add: {last_error(lib)}")
                failures += 1
                break
            added.append(created.value)
            if lib.mr_entity_remove(handle, created.value) != MR_OK:
                print(f"abi_ctypes: FAIL instances entity_remove: {last_error(lib)}")
                failures += 1
                break
            duration += time.perf_counter() - start
        frames(handle, 4)
        if lib.mr_instance_group_destroy(handle, gid) != MR_OK:
            print(f"abi_ctypes: FAIL instances destroy: {last_error(lib)}")
            failures += 1
        refuse("destroy?again", lambda: lib.mr_instance_group_destroy(handle, gid))
        # The destroy only takes effect on the next presented frame; render past
        # it so the crowd baseline does not still count the 10,000 group.
        frames(handle, 2)
        if lib.mr_set_playback_params(handle, ctypes.byref(saved_playback)) != MR_OK:
            print(f"abi_ctypes: FAIL instances resume: {last_error(lib)}")
            failures += 1

        # M25-02 skinned crowd: 1,000 duplicates of the 30-joint villager root
        # (node 18) merge into the prototype's draw and instance stream.
        crowd_base = stats_snapshot(lib, handle)
        crowd_copies = []
        for _ in range(1000):
            created = ctypes.c_uint32(0xFFFFFFFF)
            if lib.mr_entity_duplicate(handle, 18, ctypes.byref(created)) != MR_OK:
                print(f"abi_ctypes: FAIL instances duplicate skinned: {last_error(lib)}")
                failures += 1
                break
            crowd_copies.append(created.value)
        move = MrEntityTransform()
        move.size = ctypes.sizeof(MrEntityTransform)
        move.rotation[3] = 1.0
        move.scale[0] = move.scale[1] = move.scale[2] = 1.0
        for index, entity in enumerate(crowd_copies):
            move.translation[0] = (index % 40) * 1.2 - 24.0
            move.translation[1] = 0.0
            move.translation[2] = (index // 40) * 1.2 - 14.0
            if lib.mr_entity_set_transform(handle, entity, ctypes.byref(move)) != MR_OK:
                print(f"abi_ctypes: FAIL instances crowd transform: {last_error(lib)}")
                failures += 1
                break
        frames(handle, 8)
        crowd = stats_snapshot(lib, handle)
        if crowd is None or crowd_base is None:
            failures += 1
        elif crowd.instances != crowd_base.instances + len(crowd_copies) or \
                crowd.draw_calls != crowd_base.draw_calls or \
                crowd.shadow_instances != crowd_base.shadow_instances + len(crowd_copies) or \
                crowd.shadow_draw_calls != crowd_base.shadow_draw_calls:
            print(f"abi_ctypes: FAIL instances skinned crowd did not merge: "
                  f"draw {crowd_base.draw_calls}->{crowd.draw_calls}, "
                  f"instances {crowd_base.instances}->{crowd.instances}, "
                  f"shadow {crowd_base.shadow_instances}->{crowd.shadow_instances}")
            failures += 1
        if args.capture:
            shoot(handle, base, "crowd")
        for entity in crowd_copies:
            if lib.mr_entity_remove(handle, entity) != MR_OK:
                print(f"abi_ctypes: FAIL instances crowd remove: {last_error(lib)}")
                failures += 1
                break
        frames(handle, 4)

        print(f"abi_ctypes: instances: 10000 transforms, dirty patch, HZB rc={rc}, "
              f"{len(added)} structural edit pair(s) in {duration * 1000.0:.2f} ms")
        print(f"abi_ctypes: instances: skinned crowd {len(crowd_copies)} x 30 joints, "
              f"draw_calls {crowd_base.draw_calls} -> {crowd.draw_calls}, "
              f"instances +{crowd.instances - crowd_base.instances}")
    finally:
        lib.mr_destroy(handle)

    if failures:
        print(f"abi_ctypes: instances: FAIL ({failures} problem(s))")
    return failures


def run_city_arm(lib, args, asset_root: bytes, shader_dir: bytes,
                 cpu_mode: bool = False) -> int:
    """M25-03 acceptance: a block of 24 hidden groups behind a near wall, so
    the HZB pyramid removes overdraw while the frame and bit-identical pixels
    stay. The gate greps the periodic `M25 HZB:` line for the culled counts.

    cpu_mode runs the same scene through the explicit CPU coarse fallback
    (occlusion_culling_cpu, no indirect draw) instead of the GPU indirect cull;
    the periodic `M25 HZB CPU:` line carries its counts and missed-cull metric."""
    import time

    failures = 0

    def expect(cond, text):
        nonlocal failures
        if not cond:
            print(f"abi_ctypes: FAIL city: {text}")
            failures += 1

    model = asset_root + b"/assets/models/instance_stress.glb"
    desc = MrDescRetain()
    fill(desc, args, asset_root, shader_dir, model)
    handle = lib.mr_create(ctypes.byref(desc))
    if not handle:
        print(f"abi_ctypes: FAIL city mr_create: {last_error(lib)}")
        return failures + 1

    def frames(count):
        for index in range(count):
            if lib.mr_begin_frame(handle, 1.0 / 60.0) != MR_OK:
                expect(False, f"mr_begin_frame {index}: {last_error(lib)}")
                return

    def group(items):
        group_desc = m25_group_desc()
        group_desc.prototype_entity = 0
        group_desc.max_instances = len(items)
        out = ctypes.c_uint32(0)
        expect(lib.mr_instance_group_create(handle, ctypes.byref(group_desc),
                                            ctypes.byref(out)) == MR_OK,
               f"group create: {last_error(lib)}")
        array = (MrInstanceTransform * len(items))()
        for index, (x, y, z, sx, sy, sz) in enumerate(items):
            array[index] = m25_transform(x, y, z)
            array[index].scale[0], array[index].scale[1], array[index].scale[2] = sx, sy, sz
        expect(lib.mr_instance_group_set_transforms(handle, out.value, array,
                                                    len(items)) == MR_OK,
               f"group set_transforms: {last_error(lib)}")
        return out.value

    def toggle(on):
        toggles = _GROUP_TYPES_TIER_B[0][2]()
        toggles.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE
        expect(lib.mr_get_pass_toggle_params(handle, ctypes.byref(toggles)) == MR_OK,
               "toggle readback failed")
        if cpu_mode:
            toggles.occlusion_culling = 0
            toggles.occlusion_culling_cpu = 1 if on else 0
        else:
            toggles.occlusion_culling = 1 if on else 0
        rc = lib.mr_set_pass_toggle_params(handle, ctypes.byref(toggles))
        readback = _GROUP_TYPES_TIER_B[0][2]()
        readback.size = MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE
        expect(lib.mr_get_pass_toggle_params(handle, ctypes.byref(readback)) == MR_OK,
               "toggle re-read failed")
        if cpu_mode:
            expect(rc == MR_OK and readback.occlusion_culling_cpu == (1 if on else 0)
                   and readback.occlusion_culling == 0,
                   f"cpu occlusion toggle {on}: rc={rc} {last_error(lib)}")
        else:
            expect(rc == MR_OK and readback.occlusion_culling == (1 if on else 0)
                   and readback.occlusion_culling_cpu == 0,
                   f"occlusion toggle {on}: rc={rc} {last_error(lib)}")
        return rc

    def timed(count):
        samples = []
        for _ in range(count):
            start = time.perf_counter()
            expect(lib.mr_begin_frame(handle, 1.0 / 60.0) == MR_OK, "benchmark frame failed")
            samples.append((time.perf_counter() - start) * 1000.0)
        samples.sort()
        return samples

    try:
        ok, _ = wait_for_scene(lib, handle, "city")
        if not ok:
            return failures + 1
        playback_cls = next(e[2] for e in _GROUP_TYPES_TIER_A if e[0] == "MrPlaybackParams")
        playback = playback_cls()
        playback.size = 20
        expect(lib.mr_get_playback_params(handle, ctypes.byref(playback)) == MR_OK,
               "playback readback failed")
        playback.paused = 1
        expect(lib.mr_set_playback_params(handle, ctypes.byref(playback)) == MR_OK,
               "playback pause failed")
        view = MrCameraView()
        view.size = MR_CAMERA_VIEW_V0_SIZE
        view.position = (0.0, 3.2, 16.0)
        view.target = (0.0, 3.0, 0.0)
        view.up = (0.0, 1.0, 0.0)
        expect(lib.mr_set_camera_view(handle, ctypes.byref(view)) == MR_OK,
               f"camera: {last_error(lib)}")

        # A near wall of 9 x 4 plates covers the view; 24 far blocks of 1,000
        # cubes each sit wholly behind it and within its screen footprint.
        wall = [(-8.0 + col * 2.0, 1.0 + row * 2.0, 8.0, 2.0, 2.0, 0.4)
                for row in range(4) for col in range(9)]
        group(wall)
        for gi in range(24):
            z = -20.0 - gi * 1.25
            items = [(-8.0 + (idx % 25) * 0.66, 0.5 + (idx // 25) * 0.5, z,
                      0.4, 0.4, 0.4) for idx in range(1000)]
            group(items)
        frames(8)

        if toggle(False) not in (MR_OK, MR_UNAVAILABLE):
            return failures + 1
        frames(6)
        off_base = Path(args.capture) if args.capture else None
        tag = "citycpu" if cpu_mode else "city"
        off_capture = None
        if off_base is not None:
            off_capture = off_base.with_name(f"{off_base.stem}-{tag}-off{off_base.suffix}")
            expect(lib.mr_capture(handle, str(off_capture).encode("utf-8")) == MR_OK,
                   "off capture failed")
        off_samples = timed(90)

        if toggle(True) != MR_OK:
            return failures + 1
        frames(6)
        on_capture = None
        if off_base is not None:
            on_capture = off_base.with_name(f"{off_base.stem}-{tag}-on{off_base.suffix}")
            expect(lib.mr_capture(handle, str(on_capture).encode("utf-8")) == MR_OK,
                   "on capture failed")
        on_samples = timed(90)
        # Drain one periodic HZB readback window (every 120 frames) so the
        # gate sees the culled counts logged by the library.
        frames(130)

        off_median = off_samples[len(off_samples) // 2]
        on_median = on_samples[len(on_samples) // 2]
        print(f"abi_ctypes: {tag}: 24 hidden groups, 24000 instances / 288000 triangles "
              f"eligible for HZB; off median {off_median:.2f} ms p95 "
              f"{off_samples[85]:.2f} ms, on median {on_median:.2f} ms p95 "
              f"{on_samples[85]:.2f} ms")
        expect(on_median <= off_median * 1.10 + 1.0,
               f"HZB regressed wall time: off {off_median:.2f} ms on {on_median:.2f} ms")
        expect(on_samples[85] <= 33.4,
               f"HZB p95 {on_samples[85]:.2f} ms over the two-vsync budget")
        if off_capture is not None and on_capture is not None:
            same = off_capture.read_bytes() == on_capture.read_bytes()
            print(f"abi_ctypes: {tag}: off vs on capture byte-identical: {same}")
            expect(same, "HZB changed the rendered pixels of hidden geometry")
    finally:
        lib.mr_destroy(handle)
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description="M7-00 S4 / M8-01 E1 ctypes FFI arms")
    parser.add_argument("--dll", default=str(ROOT / "out/build/x64-release/abi/mr.dll"))
    parser.add_argument("--shaders", default=str(ROOT / "out/build/x64-release/abi/shaders"))
    parser.add_argument("--asset-root", default=str(ROOT / "out/build/x64-release/bin"))
    parser.add_argument(
        "--manifest",
        default=str(ROOT / "out/build/x64-release/api-manifest.txt"),
        help="the configured export register; bind() compares it with what it binds")
    parser.add_argument("--driver", default="direct3d12")
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--msaa", type=int, default=0, help="0 keeps the library default")
    parser.add_argument("--frames", type=int, default=40)
    parser.add_argument("--capture", help="write a BMP from the full-layout run")
    # both keeps its M7-00 meaning: the v0 pair plus the full layout. tier, tier-b,
    # read-only and tier-c are only ever asked for on their own, so a knob write, a query
    # or a swap cannot add a renderer lifetime to the process whose destroy ledger and BMP
    # out/m7-00-verify.sh compares.
    parser.add_argument(
        "--arm",
        choices=("both", "v0", "full", "tier", "tier-b", "read-only", "tier-c", "interop", "events",
                 "entities", "viewport", "introspect", "material", "material-override", "pick",
                 "lines", "camera", "visibility", "lights", "sprites",
                 "world-sources", "ticks", "structure", "csm", "terrain", "fog-particles",
                 "sky", "water", "taa-layers", "instances", "city", "city-cpu"),
        default="both")
    args = parser.parse_args()

    lib = bind(Path(args.dll), Path(args.manifest))
    asset_root = Path(args.asset_root).resolve()
    shader_dir = Path(args.shaders).resolve()
    if not asset_root.is_dir():
        raise SystemExit(f"abi_ctypes: no asset root at {asset_root}")
    if not shader_dir.is_dir():
        raise SystemExit(f"abi_ctypes: no shader directory at {shader_dir}")

    failures = 0
    if args.arm in ("both", "v0"):
        failures += run_v0_arm(lib, args, str(asset_root).encode("utf-8"))
    if args.arm in ("both", "full"):
        failures += run_full_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "tier":
        failures += run_tier_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "tier-b":
        failures += run_tier_b_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "tier-c":
        failures += run_tier_c_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "read-only":
        failures += run_read_only_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "interop":
        failures += run_interop_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "events":
        failures += run_events_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "entities":
        failures += run_entities_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "viewport":
        failures += run_viewport_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "introspect":
        failures += run_introspect_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "material":
        failures += run_material_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "material-override":
        failures += run_material_override_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "pick":
        failures += run_pick_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "lines":
        failures += run_lines_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "camera":
        failures += run_camera_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "visibility":
        failures += run_visibility_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "lights":
        failures += run_lights_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "sprites":
        failures += run_sprites_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "world-sources":
        failures += run_world_sources_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "ticks":
        failures += run_ticks_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "structure":
        failures += run_structure_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "csm":
        failures += run_csm_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "terrain":
        failures += run_terrain_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "fog-particles":
        failures += run_fog_particles_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "sky":
        failures += run_sky_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "water":
        failures += run_water_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "taa-layers":
        failures += run_taa_layers_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "instances":
        failures += run_instances_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "city":
        failures += run_city_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"))
    if args.arm == "city-cpu":
        failures += run_city_arm(
            lib, args, str(asset_root).encode("utf-8"), str(shader_dir).encode("utf-8"),
            cpu_mode=True)

    if failures:
        print(f"abi_ctypes: FAIL ({failures} problem(s))")
        return 1
    print("abi_ctypes: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
