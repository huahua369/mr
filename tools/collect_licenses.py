#!/usr/bin/env python3
"""Collect the verbatim third-party license texts that ship with mr.

Sources of truth, in order:
  out/vcpkg_installed/vcpkg/status            the installed package closure
  out/vcpkg_installed/<triplet>/share/<port>/vcpkg.spdx.json
                                              version + SPDX expression
  out/vcpkg_installed/<triplet>/share/<port>/copyright
                                              the text we redistribute

Every package in the closure must have a copyright file; it is copied byte for
byte to LICENSES/<port>.txt -- no summarising, no rewording, no trimming.
KTX-Software is a REUSE repository whose aggregate license is unresolved, so
its bundled texts under share/ktx/LICENSES are mirrored whole under
LICENSES/ktx/.

    python tools/collect_licenses.py           # write / refresh LICENSES/
    python tools/collect_licenses.py --check   # verify only, never writes
"""

import hashlib
import io
import json
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INSTALLED = os.path.join(REPO, "out", "vcpkg_installed")
LICENSES = os.path.join(REPO, "LICENSES")
TRIPLETS = ("x64-windows-static", "x64-windows")
# Bundled license directories that a port installs next to its own copyright.
BUNDLED_DIRS = {"ktx": "ktx"}


def read(path):
    with io.open(path, "rb") as handle:
        return handle.read()


def parse_status(path):
    """The vcpkg status file is a Control-style stream of blank-line blocks."""
    packages = []
    for block in read(path).decode("utf-8", "replace").split("\n\n"):
        fields = {}
        for line in block.splitlines():
            key, sep, value = line.partition(":")
            if sep:
                fields[key.strip()] = value.strip()
        # vcpkg writes every installed feature as its own block repeating the
        # parent Package, so only blocks without Feature are ports.
        if fields.get("Package") and not fields.get("Feature"):
            packages.append(fields)
    return packages


def locate(port):
    """Return (triplet, share_dir) for an installed port, or None."""
    for triplet in TRIPLETS:
        share = os.path.join(INSTALLED, triplet, "share", port)
        if os.path.isfile(os.path.join(share, "copyright")):
            return triplet, share
    return None


def spdx_info(share):
    path = os.path.join(share, "vcpkg.spdx.json")
    if not os.path.isfile(path):
        return "", "", ""
    doc = json.loads(read(path).decode("utf-8", "replace"))
    for package in doc.get("packages", []):
        if package.get("SPDXID") == "SPDXRef-port":
            return (
                package.get("versionInfo", ""),
                package.get("licenseConcluded", ""),
                package.get("homepage", "") or "",
            )
    return "", "", ""


def collect():
    entries = []
    status = os.path.join(INSTALLED, "vcpkg", "status")
    if not os.path.isfile(status):
        raise SystemExit("vcpkg status file not found: %s" % status)
    for fields in parse_status(status):
        port = fields["Package"]
        where = locate(port)
        if where is None:
            raise SystemExit("port %s has no installed copyright file" % port)
        triplet, share = where
        text = read(os.path.join(share, "copyright"))
        version, license_expression, homepage = spdx_info(share)
        entries.append(
            {
                "port": port,
                "triplet": triplet,
                "status_version": fields.get("Version", ""),
                "version": version,
                "license": license_expression,
                "homepage": homepage,
                "target": "LICENSES/%s.txt" % port,
                "bytes": len(text),
                "sha256": hashlib.sha256(text).hexdigest(),
                "text": text,
                "bundled": False,
            }
        )
        bundled = BUNDLED_DIRS.get(port)
        if bundled:
            source = os.path.join(share, "LICENSES")
            for name in sorted(os.listdir(source)):
                if not name.endswith(".txt"):
                    continue
                data = read(os.path.join(source, name))
                entries.append(
                    {
                        "port": port,
                        "triplet": triplet,
                        "status_version": fields.get("Version", ""),
                        "version": version,
                        "license": name[:-4],
                        "homepage": homepage,
                        "target": "LICENSES/%s/%s" % (bundled, name),
                        "bytes": len(data),
                        "sha256": hashlib.sha256(data).hexdigest(),
                        "text": data,
                        "bundled": True,
                    }
                )
    return entries


def census(entries):
    lines = ["%s  %s" % (e["sha256"], e["target"]) for e in sorted(entries, key=lambda e: e["target"])]
    return "\n".join(lines) + "\n"


def table(entries):
    """One row per installed port (bundled texts fold into their port's row)."""
    rows = {}
    for entry in entries:
        if entry["bundled"]:
            continue
        rows[entry["port"]] = entry
    lines = []
    for port in sorted(rows):
        e = rows[port]
        lines.append("| `%s` | `%s` | %s | `%s` | %s |"
                     % (port, e["triplet"], e["version"], e["license"], e["homepage"] or "(none)"))
    return "\n".join(lines) + "\n"


def main():
    check = "--check" in sys.argv[1:]
    entries = collect()
    # A port that installs several features gets one status block per feature
    # (ICU does), all pointing at the same share/<port>/copyright. Deduplicate
    # by target so the census, the byte total and the write count all count one
    # file once.
    seen = set()
    unique = []
    for entry in entries:
        if entry["target"] in seen:
            continue
        seen.add(entry["target"])
        unique.append(entry)
    entries = unique
    if "--table" in sys.argv[1:]:
        sys.stdout.write(table(entries))
        return 0
    if check:
        problems = []
        for entry in entries:
            path = os.path.join(REPO, entry["target"].replace("/", os.sep))
            if not os.path.isfile(path):
                problems.append("missing %s" % entry["target"])
            elif read(path) != entry["text"]:
                problems.append("differs from the installed copyright: %s" % entry["target"])
        listed = set()
        for root, _, names in os.walk(LICENSES):
            for name in names:
                rel = os.path.relpath(os.path.join(root, name), REPO)
                listed.add(rel.replace(os.sep, "/"))
        declared = {e["target"] for e in entries}
        for extra in sorted(listed - declared):
            problems.append("unlisted file in LICENSES/: %s" % extra)
        for missing in sorted(declared - listed):
            problems.append("not present on disk: %s" % missing)
        sys.stdout.write(census(entries))
        if problems:
            for problem in problems:
                print("FAIL %s" % problem, file=sys.stderr)
            return 1
        print("license census: %d files, %d bytes, all verbatim"
              % (len(entries), sum(e["bytes"] for e in entries)))
        return 0

    written = 0
    for entry in entries:
        path = os.path.join(REPO, entry["target"].replace("/", os.sep))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with io.open(path, "wb") as handle:
            handle.write(entry["text"])
        written += 1
    sys.stdout.write(census(entries))
    print("wrote %d license files, %d bytes" % (written, sum(e["bytes"] for e in entries)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
