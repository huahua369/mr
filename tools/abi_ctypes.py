#!/usr/bin/env python3
"""M7-00 S4 ctypes arm: drive libmr's C ABI from a scripting host.

This is the "C ABI is also the script seam" criterion (docs/implementation-checklist.md,
M7-00 table 5) reduced to what a foreign host can actually observe. ctypes is in the
standard library, so the arm needs no new dependency and no C compiler: it mirrors
MrDesc itself and passes size = ctypes.sizeof(mirror), which is exactly the situation
every FFI binding is in -- the layout is re-declared, not inherited.

Two runs, one process:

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

Nothing here validates pixels, sizes or the export table; tools/check_capi.py owns
the symbol census and the gate owns the byte comparisons.

The window stays visible: under --hidden the Vulkan path has no swapchain images and
the arms would measure a degenerate renderer (architecture section 12, item 45). The
driver is pinned explicitly to direct3d12 so a default-backend change cannot silently
move the pixel baseline.

Run from the repository root:  python tools/abi_ctypes.py --capture out/m7-00/pixel/ctypes.bmp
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


def bind(dll: Path):
    if not dll.is_file():
        raise SystemExit(f"abi_ctypes: no module at {dll} (build Release first)")
    lib = ctypes.CDLL(str(dll))
    lib.mr_create.restype = ctypes.c_void_p
    lib.mr_create.argtypes = [ctypes.c_void_p]
    lib.mr_begin_frame.restype = ctypes.c_uint32
    lib.mr_begin_frame.argtypes = [ctypes.c_void_p, ctypes.c_float]
    lib.mr_destroy.restype = None
    lib.mr_destroy.argtypes = [ctypes.c_void_p]
    lib.mr_get_last_error.restype = ctypes.c_uint32
    lib.mr_get_last_error.argtypes = [ctypes.c_char_p, ctypes.c_uint32]
    lib.mr_capture.restype = ctypes.c_uint32
    lib.mr_capture.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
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
    parser = argparse.ArgumentParser(description="M7-00 S4 ctypes FFI arm")
    parser.add_argument("--dll", default=str(ROOT / "out/build/x64-release/abi/mr.dll"))
    parser.add_argument("--shaders", default=str(ROOT / "out/build/x64-release/abi/shaders"))
    parser.add_argument("--asset-root", default=str(ROOT / "out/build/x64-release/bin"))
    parser.add_argument("--driver", default="direct3d12")
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--msaa", type=int, default=0, help="0 keeps the library default")
    parser.add_argument("--frames", type=int, default=40)
    parser.add_argument("--capture", help="write a BMP from the full-layout run")
    parser.add_argument("--arm", choices=("both", "v0", "full"), default="both")
    args = parser.parse_args()

    lib = bind(Path(args.dll))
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

    if failures:
        print(f"abi_ctypes: FAIL ({failures} problem(s))")
        return 1
    print("abi_ctypes: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
