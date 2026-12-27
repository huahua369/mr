#!/usr/bin/env python3
"""M25-00 capability probe: SDL_gpu 3.4.14 device facts for D3D12 and Vulkan.

Measures, per backend, what the M25 contract depends on, independently of the
renderer:

  * device identity (SDL_GetGPUDeviceProperties) and accepted shader formats
    (SDL_GetGPUShaderFormats);
  * storage buffer allocation ceiling: a ladder of buffers with
    GRAPHICS_STORAGE_READ, COMPUTE_STORAGE_READ|WRITE and CONCURRENT usage up
    to the first SDL_CreateGPUBuffer refusal (the contract needs single
    buffers of a few MiB - a 7.34 MiB palette and a 39.85 MiB 262,144 x 152 B
    instance stream - not the hardware maximum);
  * indirect argument buffer creation (256 x 32 B, SDL_GPU_BUFFERUSAGE_INDIRECT)
    and a vertex buffer at the worst-case instance stream size.

The draw paths themselves (indexed indirect draw, HZB compute, 152 B
per-instance step, multiple draws per frame) are exercised by the M25 gate on
the real pipelines; this probe covers the device facts SDL exposes.

Run from the repository root:
    python tools/gpu_probe.py --driver direct3d12 --driver vulkan
"""

from __future__ import annotations

import argparse
import ctypes
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

SDL_BUFFERUSAGE_VERTEX = 1 << 0
SDL_BUFFERUSAGE_INDIRECT = 1 << 2
SDL_BUFFERUSAGE_GRAPHICS_STORAGE_READ = 1 << 3
SDL_BUFFERUSAGE_COMPUTE_STORAGE_READ = 1 << 4
SDL_BUFFERUSAGE_COMPUTE_STORAGE_WRITE = 1 << 5

SDL_SHADERFORMATS = (
    ("SPIRV", 1 << 1),
    ("DXBC", 1 << 2),
    ("DXIL", 1 << 3),
    ("MSL", 1 << 4),
    ("METALLIB", 1 << 5),
)

PROP_CREATE_NAME = b"SDL.gpu.device.create.name"
PROP_CREATE_DEBUG = b"SDL.gpu.device.create.debugmode"
PROP_CREATE_SHADERS = {
    "direct3d12": b"SDL.gpu.device.create.shaders.dxil",
    "vulkan": b"SDL.gpu.device.create.shaders.spirv",
}
PROP_DEVICE_QUERY = (
    ("name", b"SDL.gpu.device.name"),
    ("driver", b"SDL.gpu.device.driver_name"),
    ("version", b"SDL.gpu.device.driver_version"),
    ("info", b"SDL.gpu.device.driver_info"),
)

# The contract's real demands, not the hardware maximum: palette storage at
# the current 1000 x 30 skinned tier, the 262,144 x 152 B instance stream,
# and a 256 x 32 B indirect command block.
CONTRACT_SIZES = (7_340_000, 39_845_888)


class SDLGPUBufferCreateInfo(ctypes.Structure):
    _fields_ = [
        ("usage", ctypes.c_uint32),
        ("size", ctypes.c_uint32),
        ("props", ctypes.c_uint32),
    ]


def load_sdl(path: Path) -> ctypes.CDLL:
    lib = ctypes.CDLL(str(path))
    lib.SDL_Init.argtypes = [ctypes.c_uint32]
    lib.SDL_Init.restype = ctypes.c_bool
    lib.SDL_Quit.argtypes = []
    lib.SDL_GetError.restype = ctypes.c_char_p
    lib.SDL_CreateProperties.argtypes = []
    lib.SDL_CreateProperties.restype = ctypes.c_uint32
    lib.SDL_DestroyProperties.argtypes = [ctypes.c_uint32]
    lib.SDL_SetStringProperty.argtypes = [ctypes.c_uint32, ctypes.c_char_p, ctypes.c_char_p]
    lib.SDL_SetStringProperty.restype = ctypes.c_bool
    lib.SDL_SetBooleanProperty.argtypes = [ctypes.c_uint32, ctypes.c_char_p, ctypes.c_bool]
    lib.SDL_SetBooleanProperty.restype = ctypes.c_bool
    lib.SDL_GetStringProperty.argtypes = [ctypes.c_uint32, ctypes.c_char_p, ctypes.c_char_p]
    lib.SDL_GetStringProperty.restype = ctypes.c_char_p
    lib.SDL_CreateGPUDeviceWithProperties.argtypes = [ctypes.c_uint32]
    lib.SDL_CreateGPUDeviceWithProperties.restype = ctypes.c_void_p
    lib.SDL_DestroyGPUDevice.argtypes = [ctypes.c_void_p]
    lib.SDL_GetGPUDeviceProperties.argtypes = [ctypes.c_void_p]
    lib.SDL_GetGPUDeviceProperties.restype = ctypes.c_uint32
    lib.SDL_GetGPUShaderFormats.argtypes = [ctypes.c_void_p]
    lib.SDL_GetGPUShaderFormats.restype = ctypes.c_uint32
    lib.SDL_CreateGPUBuffer.argtypes = [ctypes.c_void_p, ctypes.POINTER(SDLGPUBufferCreateInfo)]
    lib.SDL_CreateGPUBuffer.restype = ctypes.c_void_p
    lib.SDL_ReleaseGPUBuffer.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    return lib


def probe(lib: ctypes.CDLL, driver: str) -> dict:
    result: dict = {"driver": driver}
    props = lib.SDL_CreateProperties()
    lib.SDL_SetStringProperty(props, PROP_CREATE_NAME, driver.encode())
    lib.SDL_SetBooleanProperty(props, PROP_CREATE_DEBUG, False)
    shader_prop = PROP_CREATE_SHADERS.get(driver)
    if shader_prop:
        lib.SDL_SetBooleanProperty(props, shader_prop, True)
    device = lib.SDL_CreateGPUDeviceWithProperties(props)
    lib.SDL_DestroyProperties(props)
    if not device:
        result["error"] = lib.SDL_GetError().decode("utf-8", "replace")
        return result
    try:
        device_props = lib.SDL_GetGPUDeviceProperties(device)
        for label, key in PROP_DEVICE_QUERY:
            result[label] = lib.SDL_GetStringProperty(device_props, key, b"?").decode("utf-8", "replace")
        formats = lib.SDL_GetGPUShaderFormats(device)
        result["shader_formats"] = [name for name, bit in SDL_SHADERFORMATS if formats & bit]

        def try_buffer(size: int, usage: int):
            info = SDLGPUBufferCreateInfo(usage, size, 0)
            handle = lib.SDL_CreateGPUBuffer(device, ctypes.byref(info))
            if not handle:
                return None, lib.SDL_GetError().decode("utf-8", "replace")
            lib.SDL_ReleaseGPUBuffer(device, handle)
            return size, None

        ladder = {}
        for label, usage in (
            ("graphics_storage_read", SDL_BUFFERUSAGE_GRAPHICS_STORAGE_READ),
            ("compute_storage_read_write",
             SDL_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_BUFFERUSAGE_COMPUTE_STORAGE_WRITE),
        ):
            largest = 0
            refusal = None
            size = 8 * 1024 * 1024
            while size <= 512 * 1024 * 1024:
                got, error = try_buffer(size, usage)
                if got is None:
                    refusal = f"{size} B refused: {error}"
                    break
                largest = got
                size *= 2
            ladder[label] = {"largest": largest, "refusal": refusal}
        result["storage_ladder"] = ladder

        contract = {}
        for size in CONTRACT_SIZES:
            got, error = try_buffer(size, SDL_BUFFERUSAGE_VERTEX | SDL_BUFFERUSAGE_GRAPHICS_STORAGE_READ)
            contract[f"{size}_vertex_storage"] = {"ok": got is not None, "error": error}
        got, error = try_buffer(256 * 32, SDL_BUFFERUSAGE_INDIRECT)
        contract["256x32_indirect"] = {"ok": got is not None, "error": error}
        result["contract_buffers"] = contract
    finally:
        lib.SDL_DestroyGPUDevice(device)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description="M25-00 SDL_gpu capability probe")
    parser.add_argument("--sdl", default=str(ROOT / "out/build/x64-release/abi/SDL3.dll"))
    parser.add_argument("--driver", action="append", choices=("direct3d12", "vulkan"))
    args = parser.parse_args()
    drivers = args.driver or ["direct3d12", "vulkan"]

    lib = load_sdl(Path(args.sdl))
    if not lib.SDL_Init(0x20):
        print(f"gpu_probe: SDL_Init failed: {lib.SDL_GetError().decode()}")
        return 1
    failures = 0
    try:
        for driver in drivers:
            result = probe(lib, driver)
            if "error" in result:
                print(f"gpu_probe: FAIL {driver}: {result['error']}")
                failures += 1
                continue
            ladder = result["storage_ladder"]
            print(f"gpu_probe: [{driver}] {result['name']} | {result['driver']} "
                  f"{result['version']} | shader formats {','.join(result['shader_formats'])}")
            for label, entry in ladder.items():
                refusal = entry["refusal"] or "no refusal up to the 512 MiB probe cap"
                print(f"gpu_probe: [{driver}] {label}: largest allocated {entry['largest']} B"
                      f" ({refusal})")
            for label, entry in result["contract_buffers"].items():
                state = "ok" if entry["ok"] else f"REFUSED: {entry['error']}"
                print(f"gpu_probe: [{driver}] {label}: {state}")
                if not entry["ok"]:
                    failures += 1
    finally:
        lib.SDL_Quit()
    if failures:
        print(f"gpu_probe: FAIL ({failures} problem(s))")
        return 1
    print("gpu_probe: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
