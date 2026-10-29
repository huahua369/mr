#!/usr/bin/env python3
"""M4-08 documentation check: the docs and the release notes stay consistent.

Six criteria, all recomputed from disk rather than trusted from prose:

  1. every relative link / image in the Markdown set resolves to a real file
  2. the root README "文档" and docs/README "文档索引" both link the release notes
  3. every --flag in the README "主要 CLI" table exists in `mr.exe --help`
  4. the release-notes "发布物" table matches the zip and CMakeLists.txt
  5. no unfinished markers and no machine absolute paths in the Markdown set
  6. the package category counts still equal the M4-04 frozen shape

`--selftest` builds throwaway fixtures and requires four failure modes to be
caught: a broken link, a wrong sha256, a nonexistent CLI flag, a forbidden
string. A green run means "the documents still describe what is on disk"; it
does not render anything (architecture section 5.33).
"""

import argparse
import hashlib
import io
import re
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO_ROOT = ROOT
DOCS = ROOT / "docs"
RELEASE_NOTES = DOCS / "release-notes.md"
README = ROOT / "README.md"
DOCS_README = DOCS / "README.md"
PACKAGE_DIR = ROOT / "out" / "dist"
CMAKE = ROOT / "CMakeLists.txt"
DEFAULT_MR = REPO_ROOT / "out" / "build" / "x64-release" / "bin" / "mr.exe"

FROZEN = {
    "files": 134,
    "exe": 1,
    "map": 1,
    "shader": 74,
    "dxil": 37,
    "spv": 37,
    "asset": 27,
    "license": 30,
    "declaration": 1,
}

MARKERS = ["TODO", "TBD", "待补"]
MACHINE_PATH = re.compile(r"[A-Za-z]:\\[^\s`|]+")

# These five matches are recorded evidence, not accidents: the author-machine
# environment table in the build doc, and three frozen survey quotes in the
# checklist (the VS path is cut at its first space by the pattern). Anything
# beyond these counts is a new machine path and fails.
MACHINE_PATH_ALLOWED = {
    "docs/build-and-toolchain.md": {
        "E:\\sdk\\vcpkg": 1,
        "E:\\sdk\\vcpkg\\installed": 1,
    },
    "docs/implementation-checklist.md": {
        "C:\\Users\\hua\\AppData\\Local\\Temp\\pin_survey.py": 1,
        "E:\\sdk\\vcpkg": 1,
        "C:\\Program": 1,
    },
}

FENCED = re.compile(r"^```.*?^```", re.S | re.M)
LINK = re.compile(r"!?\[[^\]]*\]\(([^)]+)\)")
FLAG = re.compile(r"--[a-z0-9][a-z0-9-]*")
ADD_TEST = re.compile(r"add_test\(")
PROJECT_VERSION = re.compile(r"project\(\s*mr\s+VERSION\s+([0-9][0-9.]*)")

failures = []


def fail(msg):
    failures.append(msg)
    print("FAIL %s" % msg)


def ok(msg):
    print("ok   %s" % msg)


def read(path):
    with io.open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def configure(root):
    """Point every derived path at `root`; the gate uses throwaway copies."""
    global ROOT, DOCS, RELEASE_NOTES, README, DOCS_README, PACKAGE_DIR, CMAKE
    ROOT = Path(root).resolve()
    DOCS = ROOT / "docs"
    RELEASE_NOTES = DOCS / "release-notes.md"
    README = ROOT / "README.md"
    DOCS_README = DOCS / "README.md"
    PACKAGE_DIR = ROOT / "out" / "dist"
    CMAKE = ROOT / "CMakeLists.txt"


def section(text, heading):
    start = text.index(heading)
    nxt = text.find("\n## ", start + 1)
    return text[start:nxt if nxt != -1 else len(text)]


def display(path):
    try:
        return path.relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def markdown_files():
    return [README] + sorted(DOCS.glob("*.md"))


# --------------------------------------------------------------------------
# 1 + 2: links and index entries
# --------------------------------------------------------------------------
def link_failures(files):
    broken = []
    checked = 0
    for path in files:
        text = FENCED.sub("", read(path))
        for match in LINK.finditer(text):
            target = match.group(1).strip()
            if target.startswith("<") and ">" in target:
                target = target[1:target.index(">")]
            target = target.split()[0] if target.split() else ""
            if not target or target.startswith(("#", "http://", "https://", "mailto:")):
                continue
            target = target.split("#", 1)[0]
            if not target:
                continue
            checked += 1
            resolved = (path.parent / target).resolve()
            if not resolved.is_file():
                broken.append("%s -> %s" % (display(path), target))
    return broken, checked


def check_links(files):
    broken, checked = link_failures(files)
    for item in broken:
        fail("broken relative link %s" % item)
    if not broken:
        ok("links: %d relative target(s) in %d document(s), 0 broken" % (checked, len(files)))


def index_failures(readme_text, docs_readme_text):
    missing = []
    if "(docs/release-notes.md)" not in section(readme_text, "## 文档"):
        missing.append("root README '## 文档' has no docs/release-notes.md entry")
    if "(release-notes.md)" not in section(docs_readme_text, "## 文档索引"):
        missing.append("docs/README.md '## 文档索引' has no release-notes.md entry")
    return missing


def check_index():
    missing = index_failures(read(README), read(DOCS_README))
    for item in missing:
        fail(item)
    if not missing:
        ok("index: release notes linked from root README and docs/README.md")


# --------------------------------------------------------------------------
# 3: README CLI table against mr.exe --help
# --------------------------------------------------------------------------
def cli_flags(readme_text):
    flags = []
    try:
        body = section(readme_text, "### 主要 CLI")
    except ValueError:
        return flags
    for line in body.splitlines():
        if not line.startswith("|"):
            continue
        cells = line.strip().strip("|").split("|")
        if len(cells) < 2 or set(cells[0].strip()) <= set("- "):
            continue
        flags.extend(FLAG.findall(cells[0]))
    return flags


def cli_failures(readme_text, help_text):
    known = set(FLAG.findall(help_text))
    return sorted({flag for flag in cli_flags(readme_text) if flag not in known})


def help_text(mr_exe):
    import subprocess

    result = subprocess.run([str(mr_exe), "--help"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode != 0:
        raise SystemExit("mr.exe --help exited %d: %s" % (result.returncode, result.stderr.strip()))
    return result.stdout


def check_cli(mr_exe):
    flags = cli_flags(read(README))
    missing = cli_failures(read(README), help_text(mr_exe))
    for flag in missing:
        fail("README CLI flag %s is not in mr.exe --help" % flag)
    if not missing:
        ok("cli: %d flag(s) in the README table, all present in mr.exe --help" % len(flags))


# --------------------------------------------------------------------------
# 4 + 6: release table against the zip and CMakeLists.txt
# --------------------------------------------------------------------------
def release_table(text):
    rows = {}
    try:
        body = section(text, "## 发布物")
    except ValueError:
        return rows
    for line in body.splitlines():
        if not line.startswith("|") or "---" in line:
            continue
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if len(cells) >= 2:
            rows[cells[0].strip("`").strip()] = cells[1]
    return rows


def plain(cell):
    return cell.replace("`", "").strip()


def number(cell):
    found = re.match(r"`?([0-9][0-9,]*)`?", cell.strip())
    return int(found.group(1).replace(",", "")) if found else None


def categorize(names):
    counts = dict(exe=0, map=0, shader=0, asset=0, license=0, declaration=0)
    dxil = spv = 0
    for name in names:
        if name.endswith(".exe"):
            counts["exe"] += 1
        elif name.endswith(".map"):
            counts["map"] += 1
        elif name.endswith(".dxil"):
            counts["shader"] += 1
            dxil += 1
        elif name.endswith(".spv"):
            counts["shader"] += 1
            spv += 1
        elif "/LICENSES/" in name:
            counts["license"] += 1
        elif name.endswith("third-party-licenses.md"):
            counts["declaration"] += 1
        else:
            counts["asset"] += 1
    return counts, dxil, spv


def package_facts(zip_path, version):
    with zipfile.ZipFile(zip_path) as archive:
        names = [name for name in archive.namelist() if not name.endswith("/")]
    counts, dxil, spv = categorize(names)
    data = zip_path.read_bytes()
    return {
        "files": len(names),
        "counts": counts,
        "dxil": dxil,
        "spv": spv,
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "name": zip_path.name,
        "version": version,
    }


def cmake_version(text):
    found = PROJECT_VERSION.search(text)
    return found.group(1) if found else ""


def release_failures(text, facts, test_count):
    rows = release_table(text)
    problems = []
    wanted = ["版本", "包", "字节", "sha256", "文件", "着色器", "单元测试"]
    for key in wanted:
        if key not in rows:
            problems.append("release table is missing the '%s' row" % key)
    if problems:
        return problems

    if plain(rows["版本"]) != facts["version"]:
        problems.append("release version %s != project(mr VERSION) %s" % (plain(rows["版本"]), facts["version"]))
    if plain(rows["包"]) != facts["name"]:
        problems.append("release package %s != %s" % (plain(rows["包"]), facts["name"]))
    if number(rows["字节"]) != facts["bytes"]:
        problems.append("release bytes %s != %d" % (number(rows["字节"]), facts["bytes"]))
    if plain(rows["sha256"]) != facts["sha256"]:
        problems.append("release sha256 %s != %s" % (plain(rows["sha256"]), facts["sha256"]))

    file_cell = rows["文件"]
    match = re.match(r"`([0-9]+)`（(.+)）", file_cell.strip())
    if not match:
        problems.append("release '文件' row is not '<total>（<breakdown>）'")
    else:
        total = int(match.group(1))
        parts = match.group(2)
        expected_parts = {
            "exe": r"(\d+) exe",
            "map": r"(\d+) map",
            "shader": r"(\d+) 着色器",
            "asset": r"(\d+) 资产",
            "license": r"(\d+) 许可文本",
            "declaration": r"(\d+) 声明",
        }
        for key, pattern in expected_parts.items():
            found = re.search(pattern, parts)
            if not found or int(found.group(1)) != facts["counts"][key]:
                problems.append("release breakdown %s %s != %d" % (key, found.group(1) if found else "?", facts["counts"][key]))
        if total != facts["files"]:
            problems.append("release file total %d != %d in the zip" % (total, facts["files"]))

    shader_numbers = [int(value) for value in re.findall(r"`?([0-9]+)`?", rows["着色器"])]
    if shader_numbers[:3] != [facts["counts"]["shader"], facts["dxil"], facts["spv"]]:
        problems.append("release shader counts %s != %d = %d + %d" % (shader_numbers[:3], facts["counts"]["shader"], facts["dxil"], facts["spv"]))

    if number(rows["单元测试"]) != test_count:
        problems.append("release test count %s != %d add_test( lines" % (number(rows["单元测试"]), test_count))
    return problems


def frozen_failures(facts):
    problems = []
    if facts["files"] != FROZEN["files"]:
        problems.append("package has %d files, M4-04 froze %d" % (facts["files"], FROZEN["files"]))
    for key in ("exe", "map", "shader", "asset", "license", "declaration"):
        if facts["counts"][key] != FROZEN[key]:
            problems.append("package %s count %d != frozen %d" % (key, facts["counts"][key], FROZEN[key]))
    if facts["dxil"] != FROZEN["dxil"] or facts["spv"] != FROZEN["spv"]:
        problems.append("package shaders %d .dxil + %d .spv != frozen %d + %d" % (facts["dxil"], facts["spv"], FROZEN["dxil"], FROZEN["spv"]))
    return problems


def check_release():
    version = cmake_version(read(CMAKE))
    if not version:
        fail("CMakeLists.txt has no project(mr VERSION ...)")
        return
    zip_path = PACKAGE_DIR / ("mr-%s-windows-x64.zip" % version)
    if not zip_path.is_file():
        fail("release package missing: %s" % zip_path)
        return
    facts = package_facts(zip_path, version)
    test_count = len(ADD_TEST.findall(read(CMAKE)))

    problems = release_failures(read(RELEASE_NOTES), facts, test_count)
    for item in problems:
        fail(item)
    if not problems:
        ok("release: version %s, %s, %d bytes, sha256 matches, %d files" % (facts["version"], facts["name"], facts["bytes"], facts["files"]))

    problems = frozen_failures(facts)
    for item in problems:
        fail(item)
    if not problems:
        ok("package: %d files = %d exe + %d map + %d shaders + %d assets + %d licenses + %d declaration (M4-04 frozen)" % (
            facts["files"], facts["counts"]["exe"], facts["counts"]["map"], facts["counts"]["shader"],
            facts["counts"]["asset"], facts["counts"]["license"], facts["counts"]["declaration"]))


# --------------------------------------------------------------------------
# 5: unfinished markers and machine paths
# --------------------------------------------------------------------------
def forbidden_failures(files):
    problems = []
    pinned = 0
    for path in files:
        allowed = MACHINE_PATH_ALLOWED.get(display(path), {})
        seen = {}
        for number, line in enumerate(read(path).splitlines(), 1):
            # A line that states the rule itself names all three markers; only
            # such a line is allowed to contain them.
            if not all(marker in line for marker in MARKERS):
                for marker in MARKERS:
                    if marker in line:
                        problems.append("%s:%d contains %s" % (display(path), number, marker))
            for found in MACHINE_PATH.finditer(line):
                value = found.group(0)
                seen[value] = seen.get(value, 0) + 1
                if seen[value] <= allowed.get(value, 0):
                    pinned += 1
                    continue
                problems.append("%s:%d contains machine path %s" % (display(path), number, value))
    return problems, pinned


def check_forbidden(files):
    problems, pinned = forbidden_failures(files)
    for item in problems:
        fail(item)
    if not problems:
        ok("forbidden strings: %d document(s), no unfinished marker, %d machine path(s) pinned as recorded evidence" % (len(files), pinned))


# --------------------------------------------------------------------------
# selftest
# --------------------------------------------------------------------------
def selftest():
    configure(REPO_ROOT)
    caught = []
    with tempfile.TemporaryDirectory() as temporary:
        fixture = Path(temporary)
        good = fixture / "good.md"
        good.write_text("[peer](peer.md)\n", encoding="utf-8")
        (fixture / "peer.md").write_text("# peer\n", encoding="utf-8")
        broken = fixture / "broken.md"
        broken.write_text("[gone](gone.md)\n", encoding="utf-8")
        if not link_failures([good])[0] and link_failures([broken])[0]:
            caught.append("broken link")
            print("ok   selftest caught a broken link")
        else:
            print("FAIL selftest did not catch a broken link")

        version = cmake_version(read(CMAKE))
        zip_path = PACKAGE_DIR / ("mr-%s-windows-x64.zip" % version)
        facts = package_facts(zip_path, version)
        test_count = len(ADD_TEST.findall(read(CMAKE)))
        text = read(RELEASE_NOTES).replace(facts["sha256"], "0" * 64)
        if release_failures(text, facts, test_count):
            caught.append("wrong sha256")
            print("ok   selftest caught a wrong sha256")
        else:
            print("FAIL selftest did not catch a wrong sha256")

        text = read(README).replace("### 主要 CLI\n", "### 主要 CLI\n\n| `--selftest-no-such-flag` | fixture |\n", 1)
        if cli_failures(text, help_text(DEFAULT_MR)) == ["--selftest-no-such-flag"]:
            caught.append("nonexistent flag")
            print("ok   selftest caught a nonexistent CLI flag")
        else:
            print("FAIL selftest did not catch a nonexistent CLI flag")

        marker = fixture / "marker.md"
        marker.write_text("TODO: finish\n", encoding="utf-8")
        marker_problems, _ = forbidden_failures([marker])
        if any("TODO" in item for item in marker_problems):
            caught.append("forbidden string")
            print("ok   selftest caught a forbidden string")
        else:
            print("FAIL selftest did not catch a forbidden string")

    if len(caught) != 4:
        print("m4-08 docs selftest: FAIL (%d/4 arms caught)" % len(caught))
        return 1
    print("m4-08 docs selftest: PASS (4/4 arms caught)")
    return 0


def main():
    parser = argparse.ArgumentParser(description="Check the M4-08 docs against disk.")
    parser.add_argument("--mr", default=str(DEFAULT_MR), help="mr.exe used for the CLI truth (default: %(default)s)")
    parser.add_argument("--root", default=str(REPO_ROOT), help="repository root to check (default: %(default)s)")
    parser.add_argument("--selftest", action="store_true", help="require four injected failure modes to be caught")
    arguments = parser.parse_args()

    if arguments.selftest:
        return selftest()

    configure(arguments.root)
    files = markdown_files()
    check_links(files)
    check_index()
    check_cli(arguments.mr)
    check_release()
    check_forbidden(files)

    print("m4-08 docs check: %d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
