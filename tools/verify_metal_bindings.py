#!/usr/bin/env python3
"""Offline audit of the Metal (metallib) resource bindings for every shader entry.

SDL's Metal backend assigns MSL argument slots by resource category:

  [[buffer]]  : uniform buffers, read-only storage buffers, read-write storage buffers
  [[texture]] : sampled textures, read-only storage textures, read-write storage textures
  [[sampler]] : indices corresponding to the sampled textures

Slang's default register(b/t/u, space) mapping for HLSL sources does not match
that order, so MR_METAL renumbers the Metal-only register declarations in the
shaders. This tool compiles every mr_add_shader_variant entry twice with slangc
(--target hlsl reflection for the logical bindings, which works on every host,
and -target metal -DMR_METAL for the emitted MSL signature) and checks that
every MSL index follows SDL's order.

Usage: python3 tools/verify_metal_bindings.py [slangc-path]
"""
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STAGE_SUFFIX = {"vertex": "vert", "fragment": "frag", "compute": "compute"}
STORAGE_BUFFER_SHAPES = {"structuredBuffer", "byteAddressBuffer", "rawBuffer", "textureBuffer"}


def find_slangc(explicit=None):
    if explicit:
        return Path(explicit)
    env = os.environ.get("MR_SLANGC")
    if env:
        return Path(env)
    root = os.environ.get("VCPKG_ROOT")
    if root:
        for sub in ("installed/x64-windows/tools/shader-slang/slangc.exe",
                    "installed/x64-windows-static/tools/shader-slang/slangc.exe",
                    "installed/arm64-osx/tools/shader-slang/slangc"):
            candidate = Path(root) / sub
            if candidate.is_file():
                return candidate
    for sub in ("out/vcpkg_installed/x64-windows/tools/shader-slang/slangc.exe",
                "out/vcpkg_installed/arm64-osx/tools/shader-slang/slangc",
                "out/vcpkg_installed/x64-linux/tools/shader-slang/slangc"):
        candidate = ROOT / sub
        if candidate.is_file():
            return candidate
    return Path("slangc")


def variants():
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    return [(f"{shader}.{STAGE_SUFFIX[stage]}", shader, stage, entry)
            for shader, stage, entry in
            re.findall(r"^mr_add_shader_variant\((\w+)\s+(\w+)\s+(\w+)\)", text, re.M)]


def classify(param_type, kind):
    if kind == "constantBuffer":
        return "ubo"
    if kind == "samplerState":
        return "sampler"
    shape = param_type.get("baseShape")
    access = param_type.get("access")
    if kind == "unorderedAccess":
        return "rw-sb" if shape in STORAGE_BUFFER_SHAPES else "rw-tex"
    if kind == "shaderResource":
        if shape in STORAGE_BUFFER_SHAPES:
            return "ro-sb"
        if access in ("readWrite", "write"):
            return "rw-tex"
        return "sampled"
    return "unknown:" + str(kind) + ":" + str(shape)


def parse_msl_sig(msl, entry):
    idx = msl.find(" " + entry + "(")
    if idx < 0:
        return {}
    start = idx + len(entry) + 1
    depth, i = 0, start
    while i < len(msl):
        if msl[i] == "(":
            depth += 1
        elif msl[i] == ")":
            depth -= 1
            if depth == 0:
                break
        i += 1
    params, depth, cur = [], 0, []
    for ch in msl[start + 1:i]:
        if ch in "<([":
            depth += 1
        elif ch in ">)]":
            depth -= 1
        if ch == "," and depth == 0:
            params.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    if "".join(cur).strip():
        params.append("".join(cur))
    found = {}
    for p in params:
        m = re.search(r"([A-Za-z_]\w*?)_(\d+)\s+\[\[(buffer|texture|sampler)\((\d+)\)\]\]", p)
        if m:
            found[m.group(1)] = (m.group(3), int(m.group(4)))
    return found


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def audit_one(slangc, name, shader, stage, entry, tmp):
    src = str(ROOT / "shaders" / f"{shader}.slang")
    inc = str(ROOT / "shaders/include")
    base = [str(slangc), "-profile", "sm_6_0", "-entry", entry, "-stage", stage,
            "-matrix-layout-column-major", "-I", inc]

    hlsl_json = tmp / (name + ".hlsl.json")
    r = run(base + ["-target", "hlsl", "-reflection-json", str(hlsl_json),
                    "-o", str(tmp / (name + ".hlsl")), src])
    if r.returncode != 0 or not hlsl_json.exists():
        return ["hlsl reflection failed: " + (r.stderr or r.stdout).strip()[-300:]]

    msl_path = tmp / (name + ".metal")
    r = run(base + ["-target", "metal", "-DMR_METAL", "-o", str(msl_path), src])
    if r.returncode != 0 or not msl_path.exists():
        msg = (r.stderr or r.stdout).strip().splitlines()
        err = [l for l in msg if "error" in l.lower()]
        return ["metal failed: " + (err[0] if err else "no output")]

    refl = json.loads(hlsl_json.read_text(encoding="utf-8"))
    types = {p["name"]: p["type"] for p in refl["parameters"]}
    ep = next(e for e in refl["entryPoints"] if e["name"] == entry and e["stage"] == stage)
    sig = parse_msl_sig(msl_path.read_text(encoding="utf-8"), entry)

    entries, problems = [], []
    for b in ep.get("bindings", []):
        bind = b.get("binding", {})
        if not bind.get("used", 0):
            continue
        pname = b["name"]
        cat = classify(types.get(pname, {}), bind.get("kind"))
        entries.append((pname, cat, bind.get("space", 0), bind.get("index", 0)))
        if cat.startswith("unknown"):
            problems.append(f"{pname}: unclassified {cat}")

    ubos = sorted([e for e in entries if e[1] == "ubo"], key=lambda e: e[3])
    ro_sb = sorted([e for e in entries if e[1] == "ro-sb"], key=lambda e: e[3])
    rw_sb = sorted([e for e in entries if e[1] == "rw-sb"], key=lambda e: e[3])
    sampled = sorted([e for e in entries if e[1] == "sampled"], key=lambda e: e[3])
    rw_tex = sorted([e for e in entries if e[1] == "rw-tex"], key=lambda e: e[3])
    samplers = sorted([e for e in entries if e[1] == "sampler"], key=lambda e: e[3])

    expected = {}
    for rank, e in enumerate(ubos):
        if e[3] != rank:
            problems.append(f"{e[0]}: uniform buffer index {e[3]} not contiguous from 0")
        expected[e[0]] = ("buffer", e[3])
    U = len(ubos)
    for rank, e in enumerate(ro_sb):
        expected[e[0]] = ("buffer", U + rank)
    for rank, e in enumerate(rw_sb):
        expected[e[0]] = ("buffer", U + len(ro_sb) + rank)
    S = len(sampled)
    for rank, e in enumerate(sampled):
        if e[3] != rank:
            problems.append(f"{e[0]}: sampled texture index {e[3]} not contiguous from 0")
        expected[e[0]] = ("texture", e[3])
    for rank, e in enumerate(rw_tex):
        expected[e[0]] = ("texture", S + rank)
    for e in samplers:
        if e[3] >= S:
            problems.append(f"{e[0]}: sampler index {e[3]} does not match a sampled texture slot")
        expected[e[0]] = ("sampler", e[3])

    for pname, exp in sorted(expected.items()):
        act = sig.get(pname)
        if act is None:
            problems.append(f"{pname}: not found in MSL signature (expected {exp[0]}({exp[1]}))")
        elif act != exp:
            problems.append(f"{pname}: MSL {act[0]}({act[1]}), expected {exp[0]}({exp[1]})")
    return problems


def main():
    slangc = find_slangc(sys.argv[1] if len(sys.argv) > 1 else None)
    vs = variants()
    print(f"metal bindings: slangc={slangc} entries={len(vs)}", flush=True)
    bad = 0
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        for name, shader, stage, entry in vs:
            problems = audit_one(slangc, name, shader, stage, entry, tmp)
            if problems:
                bad += 1
                print(f"FAIL {name} ({shader}:{stage}/{entry})")
                for p in problems:
                    print("   ", p)
    print(f"metal bindings: {len(vs)} entries, {bad} failing")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
