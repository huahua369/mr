#!/usr/bin/env python3
"""M4-05 shader product census.

The shader directory is judged against the product list CMake registered at
configure time (shader-manifest.txt), never against a directory glob: a local
build dir also holds four retired ibl_env.* products with no .slang source
(architecture section 12, item 34 note 3). Unregistered files are reported as
extras and do not fail the census; a fresh CI checkout has none.

Checks: 164 registered products, 82 .dxil + 82 .spv, every variant has both
formats, every product exists and is non-empty, and dxil-validated.stamp is not
older than any .dxil container. The stamp depends only on the DXIL outputs, so
a .spv compiled later in the same mr_shaders target is allowed to be newer.

Linux builds register 72 SPIR-V products and no DXIL at all (slangc writes no
DXIL container off Windows, so mr_dxil_validate and its stamp are WIN32-only).
--no-stamp selects that shape: it requires --expect-dxil 0, skips the
both-formats pairing check and skips the stamp, and still requires every
registered product to exist and be non-empty.

macOS builds register one .metallib per shader variant (M4-03):
--expect-metallib counts that extension, and the same --no-stamp shape applies
because Apple has neither DXIL nor the validator stamp.

--selftest builds its own fixtures in a temp dir and requires every failure
mode below to be caught, the same way dxil_validate --selftest proves its
rejection path.
"""

import argparse
import os
import sys
import tempfile
import time
from pathlib import Path

STAMP_NAME = "dxil-validated.stamp"


def read_manifest(path):
    names = []
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line:
            names.append(os.path.basename(line.replace("\\", "/")))
    return names


def inspect(
    manifest_path,
    shader_dir,
    expect_products=164,
    expect_dxil=82,
    expect_spv=82,
    expect_metallib=0,
    stamp_name=STAMP_NAME,
    require_stamp=True,
):
    problems = []
    stats = {
        "manifest": 0,
        "dxil": 0,
        "spv": 0,
        "metallib": 0,
        "variants": 0,
        "missing": 0,
        "empty": 0,
        "stale": 0,
        "extra": 0,
    }
    if not Path(manifest_path).is_file():
        problems.append(f"manifest not found: {manifest_path}")
        return stats, problems, []
    names = read_manifest(manifest_path)
    if len(names) != len(set(names)):
        seen = set()
        dupes = []
        for name in names:
            if name in seen:
                dupes.append(name)
            seen.add(name)
        problems.append(f"manifest has {len(dupes)} duplicate entr(ies), e.g. {', '.join(sorted(set(dupes))[:5])}")
    if len(names) != expect_products:
        problems.append(f"manifest lists {len(names)} product(s), expected {expect_products}")

    dxil = [n for n in names if n.endswith(".dxil")]
    spv = [n for n in names if n.endswith(".spv")]
    metallib = [n for n in names if n.endswith(".metallib")]
    other = [n for n in names if not n.endswith((".dxil", ".spv", ".metallib"))]
    if len(dxil) != expect_dxil:
        problems.append(f"manifest lists {len(dxil)} .dxil product(s), expected {expect_dxil}")
    if len(spv) != expect_spv:
        problems.append(f"manifest lists {len(spv)} .spv product(s), expected {expect_spv}")
    if len(metallib) != expect_metallib:
        problems.append(f"manifest lists {len(metallib)} .metallib product(s), expected {expect_metallib}")
    if other:
        problems.append(f"manifest lists {len(other)} entr(ies) that are not a known product format, e.g. {', '.join(other[:5])}")

    variants_dxil = {n[: -len(".dxil")] for n in dxil}
    variants_spv = {n[: -len(".spv")] for n in spv}
    variants_metallib = {n[: -len(".metallib")] for n in metallib}
    if expect_dxil > 0:
        only_dxil = sorted(variants_dxil - variants_spv)
        only_spv = sorted(variants_spv - variants_dxil)
        if only_dxil:
            problems.append(f"{len(only_dxil)} variant(s) have .dxil but no .spv, e.g. {', '.join(only_dxil[:5])}")
        if only_spv:
            problems.append(f"{len(only_spv)} variant(s) have .spv but no .dxil, e.g. {', '.join(only_spv[:5])}")

    shader_dir = Path(shader_dir)
    missing = []
    empty = []
    dxil_mtimes = []
    for name in names:
        product = shader_dir / name
        if not product.is_file():
            missing.append(name)
            continue
        stat = product.stat()
        if stat.st_size == 0:
            empty.append(name)
        if name.endswith(".dxil"):
            dxil_mtimes.append(stat.st_mtime_ns)
    if missing:
        problems.append(f"{len(missing)} registered product(s) missing, e.g. {', '.join(missing[:5])}")
    if empty:
        problems.append(f"{len(empty)} registered product(s) are empty, e.g. {', '.join(empty[:5])}")

    stamp = shader_dir / stamp_name
    stale = False
    if require_stamp:
        if not stamp.is_file():
            problems.append(f"{stamp_name} is missing (dxil.dll validation did not run)")
        elif dxil_mtimes and stamp.stat().st_mtime_ns < max(dxil_mtimes):
            stale = True
            problems.append(f"{stamp_name} is older than a .dxil container (validation did not re-run)")

    present = {
        path.name
        for path in shader_dir.iterdir()
        if path.is_file() and path.suffix in (".dxil", ".spv", ".metallib")
    }
    extras = sorted(present - set(names))

    stats = {
        "manifest": len(names),
        "dxil": len(dxil),
        "spv": len(spv),
        "metallib": len(metallib),
        "variants": len(variants_dxil | variants_spv | variants_metallib),
        "missing": len(missing),
        "empty": len(empty),
        "stale": int(stale),
        "extra": len(extras),
    }
    return stats, problems, extras


def print_report(stats, problems, extras):
    print(
        "shader census: manifest={manifest} dxil={dxil} spv={spv} metallib={metallib} "
        "variants={variants} missing={missing} empty={empty} stale={stale} extra={extra}".format(**stats)
    )
    if extras:
        print(f"shader census: extra (unregistered) product(s): {' '.join(extras)}")
    for problem in problems:
        print(f"shader census: problem: {problem}")
    if problems:
        print("shader census: FAIL")
    else:
        print("shader census: PASS")


def selftest():
    names = []
    for index in range(72):
        names.append(f"v{index:02d}.vert.dxil")
        names.append(f"v{index:02d}.vert.spv")

    def build_fixture(root):
        shaders = root / "shaders"
        shaders.mkdir(parents=True)
        for name in names:
            (shaders / name).write_bytes(b"x")
        stamp = shaders / STAMP_NAME
        stamp.write_bytes(b"")
        manifest = root / "shader-manifest.txt"
        manifest.write_text("\n".join(names) + "\n", encoding="utf-8")
        return manifest, shaders, stamp

    def expect(condition, label):
        if not condition:
            print(f"selftest: FAIL ({label})")
            sys.exit(1)

    with tempfile.TemporaryDirectory(prefix="mr-ci-census-") as temp:
        root = Path(temp)

        manifest, shaders, stamp = build_fixture(root / "good")
        stats, problems, extras = inspect(
            manifest, shaders,
            expect_products=144, expect_dxil=72, expect_spv=72)
        expect(not problems and not extras, "clean fixture must pass")
        expect(stats["manifest"] == 144 and stats["dxil"] == 72 and stats["spv"] == 72, "clean fixture counts")

        (shaders / names[0]).unlink()
        _, problems, _ = inspect(manifest, shaders, expect_products=144, expect_dxil=72, expect_spv=72)
        expect(problems, "missing product must fail")

        (shaders / names[0]).write_bytes(b"x")
        now = time.time_ns()
        os.utime(stamp, ns=(now - 2_000_000_000, now - 2_000_000_000))
        os.utime(shaders / names[0], ns=(now, now))
        _, problems, _ = inspect(manifest, shaders, expect_products=144, expect_dxil=72, expect_spv=72)
        expect(problems, "stale stamp must fail")

        (shaders / names[0]).write_bytes(b"x")
        os.utime(shaders / names[0], None)

        stamp.write_bytes(b"")
        os.utime(stamp, None)
        manifest.write_text("\n".join(names[:-1]) + "\n", encoding="utf-8")
        _, problems, _ = inspect(manifest, shaders, expect_products=144, expect_dxil=72, expect_spv=72)
        expect(problems, "short manifest must fail")

        manifest.write_text("\n".join(names) + "\n", encoding="utf-8")
        broken = list(names)
        broken[1] = names[0]
        manifest.write_text("\n".join(broken) + "\n", encoding="utf-8")
        _, problems, _ = inspect(manifest, shaders, expect_products=144, expect_dxil=72, expect_spv=72)
        expect(problems, "variant without a second format must fail")

        manifest.write_text("\n".join(names) + "\n", encoding="utf-8")
        (shaders / "retired.frag.dxil").write_bytes(b"x")
        _, problems, extras = inspect(manifest, shaders, expect_products=144, expect_dxil=72, expect_spv=72)
        expect(not problems and extras == ["retired.frag.dxil"], "unregistered extra must be reported, not fatal")

        # Linux shape: 72 SPIR-V products, no DXIL, no stamp.
        spv_only = [n for n in names if n.endswith(".spv")]
        linux_shaders = root / "linux" / "shaders"
        linux_shaders.mkdir(parents=True)
        for name in spv_only:
            (linux_shaders / name).write_bytes(b"x")
        linux_manifest = root / "linux" / "shader-manifest.txt"
        linux_manifest.write_text("\n".join(spv_only) + "\n", encoding="utf-8")
        stats, problems, _ = inspect(
            linux_manifest, linux_shaders,
            expect_products=72, expect_dxil=0, expect_spv=72, require_stamp=False,
        )
        expect(not problems, "spv-only fixture passes with --no-stamp")
        expect(stats["variants"] == 72 and stats["stale"] == 0, "spv-only fixture counts")
        (linux_shaders / spv_only[0]).unlink()
        _, problems, _ = inspect(
            linux_manifest, linux_shaders,
            expect_products=72, expect_dxil=0, expect_spv=72, require_stamp=False,
        )
        expect(problems, "spv-only fixture still fails on a missing product")

        # macOS shape: 72 metallib products, no DXIL and no SPIR-V.
        metal_only = [f"v{index:02d}.vert.metallib" for index in range(72)]
        mac_shaders = root / "mac" / "shaders"
        mac_shaders.mkdir(parents=True)
        for name in metal_only:
            (mac_shaders / name).write_bytes(b"x")
        mac_manifest = root / "mac" / "shader-manifest.txt"
        mac_manifest.write_text("\n".join(metal_only) + "\n", encoding="utf-8")
        stats, problems, _ = inspect(
            mac_manifest, mac_shaders,
            expect_products=72, expect_dxil=0, expect_spv=0, expect_metallib=72, require_stamp=False,
        )
        expect(not problems, "metallib-only fixture passes with --no-stamp")
        expect(stats["metallib"] == 72 and stats["variants"] == 72, "metallib-only fixture counts")
        (mac_shaders / metal_only[0]).unlink()
        _, problems, _ = inspect(
            mac_manifest, mac_shaders,
            expect_products=72, expect_dxil=0, expect_spv=0, expect_metallib=72, require_stamp=False,
        )
        expect(problems, "metallib-only fixture still fails on a missing product")

    print("selftest: PASS")
    return 0


def main():
    parser = argparse.ArgumentParser(description="M4-05 shader product census")
    parser.add_argument("--manifest", help="shader-manifest.txt written by CMake at configure time")
    parser.add_argument("--shaders", help="build shader directory")
    parser.add_argument("--stamp", default=STAMP_NAME, help=f"validation stamp name (default: {STAMP_NAME})")
    parser.add_argument("--expect-products", type=int, default=164)
    parser.add_argument("--expect-dxil", type=int, default=82)
    parser.add_argument("--expect-spv", type=int, default=82)
    parser.add_argument("--expect-metallib", type=int, default=0)
    parser.add_argument(
        "--no-stamp",
        action="store_true",
        help="Linux/macOS shape: no DXIL products, no dxil-validated.stamp (requires --expect-dxil 0)",
    )
    parser.add_argument("--selftest", action="store_true", help="prove the census catches its failure modes")
    args = parser.parse_args()

    if args.selftest:
        return selftest()
    if not args.manifest or not args.shaders:
        parser.error("--manifest and --shaders are required unless --selftest is used")
    if args.no_stamp and args.expect_dxil != 0:
        parser.error("--no-stamp requires --expect-dxil 0")

    stats, problems, extras = inspect(
        args.manifest,
        args.shaders,
        args.expect_products,
        args.expect_dxil,
        args.expect_spv,
        args.expect_metallib,
        args.stamp,
        require_stamp=not args.no_stamp,
    )
    print_report(stats, problems, extras)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
