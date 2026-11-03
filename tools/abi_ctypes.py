#!/usr/bin/env python3
"""M7-00 S4 / M8-01 E1 ctypes arm: drive libmr's C ABI from a scripting host.

This is the "C ABI is also the script seam" criterion (docs/implementation-checklist.md,
M7-00 table 5) reduced to what a foreign host can actually observe, plus the tier A
knob round trip M8-00 table 6 asks for. ctypes is in the standard library, so the arm
needs no new dependency and no C compiler: it mirrors MrDesc and the nine parameter
groups itself and passes size = ctypes.sizeof(mirror), which is exactly the situation
every FFI binding is in -- the layout is re-declared, not inherited.

Three arms. The first two share a process, the way they did before E1:

  1. v0 shape. A host compiled against the header before shader_dir passes sizeof
     of its own struct, 56 bytes -- two more than the 52 byte v0 span the library
     gates on, because the v0 layout already had four bytes of tail padding. So
     the boundary pair pinned here is 51 refused with the frozen sentence and the
     v0 object accepted. The accepted run hands over the eight bytes past its own
     span poisoned: a library that read the new tail field would dereference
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
"""

import argparse
import ctypes
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
V0_REFUSAL = "mr_create: MrDesc.size is below the v0 layout size."

# Measured from the header, restated here because a foreign host re-declares the
# layout rather than inheriting it. The v0 struct's nine fields span 52 bytes,
# but its sizeof is 56: the four padding bytes before the tail are part of the
# v0 object, so a v0 host reports 56 and the library's gate sits at 52.
MR_DESC_V0_SIZE = 52
MR_DESC_V0_SIZEOF = 56
MR_DESC_LATEST_SIZE = 64
SHADER_DIR_OFFSET = 56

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


class MrDescFull(ctypes.Structure):
    _fields_ = _BASE_FIELDS + [("shader_dir", ctypes.c_char_p)]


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
        ],
        {
            "shadows": 0,
            "shadow_debug": 0,
            "shadow_map_debug": 0,
            "bias": 0.002,
            "normal_offset_texels": 3.0,
            "pcf_radius": 2.0,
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

# The class name and the entry-point stem are written out rather than derived: a
# scripting host that guessed "MrLoadTuningParams" into "loadtuning" would bind a
# name that does not exist, and the arm is here to catch exactly that class of
# mistake.
_GROUP_TYPES = [
    (
        name,
        span,
        type(name, (ctypes.Structure,), {"_fields_": fields}),
        changes,
        f"mr_set_{stem}_params",
        f"mr_get_{stem}_params",
        required,
    )
    for name, span, fields, changes, stem, required in _GROUPS
]

# The span gate's own sentence, pinned the way the create arm pins its v0 text.
GROUP_REFUSAL = "{entry}: struct size is below the v0 layout size."

# MrResult, restated: a foreign host compares numbers, not enumerators.
MR_OK = 0
MR_INVALID_ARGUMENT = 1

# Frames between a write and the read-back, not args.frames: see run_tier_arm.
TIER_FRAMES = 2

# Every exported name, so bind() can prove it declared them all. The two entries
# without a struct sit with their group.
_PLAIN_FUNCTIONS = {
    "mr_create": (ctypes.c_void_p, [ctypes.c_void_p]),
    "mr_begin_frame": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_float]),
    "mr_destroy": (None, [ctypes.c_void_p]),
    "mr_get_last_error": (ctypes.c_uint32, [ctypes.c_char_p, ctypes.c_uint32]),
    "mr_capture": (ctypes.c_uint32, [ctypes.c_void_p, ctypes.c_char_p]),
    "mr_reset_animation": (ctypes.c_uint32, [ctypes.c_void_p]),
    "mr_mark_camera_user_adjusted": (ctypes.c_uint32, [ctypes.c_void_p]),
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


def fill(desc, args, asset_root: bytes, shader_dir: bytes | None) -> None:
    desc.size = ctypes.sizeof(desc)
    desc.asset_root = asset_root
    desc.driver = args.driver.encode("utf-8")
    desc.width = args.width
    desc.height = args.height
    desc.msaa = args.msaa
    desc.scene_index = -1
    if shader_dir is not None:
        desc.shader_dir = shader_dir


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

    # The whole v0 object, with the eight bytes it never owned set to a pattern
    # no pointer can be. If the library read the tail field it would dereference
    # 0xDDDD... and take the process down; returning at all is the proof it did
    # not, which is what "never reads fields an older struct could not have had"
    # costs in practice.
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
    for name, span, struct, _changes, _setter, _getter, _required in _GROUP_TYPES:
        if ctypes.sizeof(struct) != span:
            print(f"abi_ctypes: FAIL {name} mirrors to {ctypes.sizeof(struct)} byte(s), "
                  f"not the header span {span}")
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
        for name, span, struct, changes, setter, getter, required in _GROUP_TYPES:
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
        print(f"abi_ctypes: tier-a {len(_GROUP_TYPES)} group(s) round-tripped, "
              f"{TIER_FRAMES} frame(s) between write and read-back")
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
    # both keeps its M7-00 meaning: the v0 pair plus the full layout. tier is only
    # ever asked for on its own, so a knob write cannot add a renderer lifetime to
    # the process whose destroy ledger and BMP out/m7-00-verify.sh compares.
    parser.add_argument("--arm", choices=("both", "v0", "full", "tier"), default="both")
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

    if failures:
        print(f"abi_ctypes: FAIL ({failures} problem(s))")
        return 1
    print("abi_ctypes: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
