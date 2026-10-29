#!/usr/bin/env python3
"""M4-05 workflow structural check: text invariants, no PyYAML.

Proves the frozen shape of .github/workflows/ci.yml and the line-ending rules
in .gitattributes: every required piece is present exactly where M4-05 put it,
and the GPU-only arms that a hosted runner cannot run are absent. This is not
a YAML parser -- a green run means "the file still says exactly what the design
table froze", not "GitHub will accept the YAML" (architecture section 12).
"""

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

FORBIDDEN = [
    "--screenshot",   # pixel gates need a GPU
    "m1-08-verify",   # the local six-segment chain, not a CI arm
    "ubuntu-",        # M4-02 is not wired yet
    "macos-",         # M4-03 is not wired yet
    "--driver",       # backend pinning is a local gate concern
]

EOL_RULES = {
    "*.sh": "eol=lf",
    "*.py": "eol=lf",
    "*.yml": "eol=lf",
    "*.yaml": "eol=lf",
    "*.bat": "eol=crlf",
    "*.cmd": "eol=crlf",
}


def block(lines, key, indent=0):
    """Lines under a `key:` line at the given indent, up to the next sibling."""
    prefix = " " * indent
    pattern = re.compile(rf"^{prefix}{re.escape(key)}:\s*$")
    for index, line in enumerate(lines):
        if not pattern.match(line):
            continue
        out = []
        for follower in lines[index + 1:]:
            if not follower.strip() or follower.lstrip().startswith("#"):
                continue
            if len(follower) - len(follower.lstrip()) <= indent:
                break
            out.append(follower)
        return out
    return None


def step_text(lines, marker):
    """The whole `- name: ...` step that contains `marker`, or None."""
    for index, line in enumerate(lines):
        if marker not in line:
            continue
        start = index
        while start > 0:
            start -= 1
            if re.match(r"^\s*- ", lines[start]):
                break
            if re.match(r"^\s*steps:\s*$", lines[start]):
                start += 1
                break
        end = index + 1
        while end < len(lines):
            if re.match(r"^\s*- ", lines[end]) or re.match(r"^\S", lines[end]):
                break
            end += 1
        return "\n".join(lines[start:end])
    return None


def check_workflow(path):
    problems = []
    total = [0]

    def require(condition, message):
        total[0] += 1
        if not condition:
            problems.append(message)

    if not path.is_file():
        return [f"workflow not found: {path}"], 1

    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()

    require(re.search(r"^name:\s*\S", text, re.M) is not None, "missing top-level name:")

    on_block = block(lines, "on")
    require(on_block is not None, "missing top-level on: block")
    for event in ("push", "pull_request", "workflow_dispatch"):
        require(
            any(re.match(rf"^  {event}:", line) for line in (on_block or [])),
            f"on: must include the {event} event",
        )

    jobs = block(lines, "jobs") or []
    job_keys = [m.group(1) for line in jobs if (m := re.match(r"^  ([A-Za-z0-9_.-]+):\s*$", line))]
    require(jobs != [], "missing top-level jobs: block")
    require(job_keys == ["windows"], f"expected exactly one job named 'windows', found {job_keys}")

    require(
        any(re.match(r"^    runs-on:\s*windows-latest\s*$", line) for line in jobs),
        "the windows job must run on windows-latest",
    )
    require(
        any(re.match(r"^    timeout-minutes:\s*\d+\s*$", line) for line in jobs),
        "the windows job must set a numeric timeout-minutes",
    )

    permissions = block(lines, "permissions") or []
    require(
        any(re.match(r"^  contents:\s*read\s*$", line) for line in permissions),
        "permissions must be contents: read",
    )

    concurrency = block(lines, "concurrency") or []
    require(
        any(re.match(r"^  cancel-in-progress:\s*true\s*$", line) for line in concurrency),
        "concurrency must set cancel-in-progress: true",
    )

    defaults = block(lines, "defaults", 4) or []
    require(
        any(re.match(r"^\s+shell:\s*bash\s*$", line) for line in defaults),
        "run steps must default to shell: bash",
    )
    require(
        re.search(r"^\s*uses:\s*actions/checkout@v4\s*$", text, re.M) is not None,
        "missing actions/checkout@v4",
    )

    cache_step = step_text(lines, "actions/cache@v4")
    require(cache_step is not None, "missing actions/cache@v4 step")
    require(
        cache_step is not None and "hashFiles('vcpkg.json')" in cache_step,
        "the cache key must hash vcpkg.json",
    )
    require(
        cache_step is not None and "vcpkg-cache" in cache_step,
        "the cache must store the vcpkg-cache binary directory",
    )

    self_checks = re.findall(r"^\s*run:\s*python tools/check_ci_workflow\.py\s*$", text, re.M)
    require(len(self_checks) == 1, f"python tools/check_ci_workflow.py must appear exactly once, found {len(self_checks)}")

    ci_runs = re.findall(r"^\s*run:\s*bash tools/ci_windows\.sh\s*$", text, re.M)
    require(len(ci_runs) == 1, f"bash tools/ci_windows.sh must appear exactly once, found {len(ci_runs)}")

    upload_step = step_text(lines, "actions/upload-artifact@v4")
    require(upload_step is not None, "missing actions/upload-artifact@v4 step")
    require(upload_step is not None and "if: failure()" in upload_step, "artifact upload must run only on failure")
    require(upload_step is not None and "out/ci-logs" in upload_step, "artifact upload must ship out/ci-logs")

    uses = re.findall(r"^\s*(?:- )?uses:\s*(\S+)\s*$", text, re.M)
    require(len(uses) >= 3, f"expected at least three uses: steps, found {len(uses)}")
    for ref in uses:
        tag = ref.rsplit("@", 1)[1] if "@" in ref else ""
        require(bool(tag) and tag not in ("main", "master"), f"uses: {ref} must pin a version tag")

    for needle, label in (
        ("vcpkg.json", "read the vcpkg baseline from vcpkg.json"),
        ("builtin-baseline", "parse builtin-baseline"),
        ("bootstrap-vcpkg.bat", "bootstrap vcpkg"),
        ("VCPKG_ROOT", "export VCPKG_ROOT for tools/ci_windows.sh"),
        ("VCPKG_BINARY_SOURCES", "point vcpkg at the cached binary store"),
    ):
        require(needle in text, f"missing {label} ({needle})")

    for needle in FORBIDDEN:
        require(needle not in text, f"a hosted runner cannot run '{needle}'")

    return problems, total[0]


def check_gitattributes(path):
    problems = []
    total = [0]

    def require(condition, message):
        total[0] += 1
        if not condition:
            problems.append(message)

    if not path.is_file():
        return [f"gitattributes not found: {path}"], 1

    rules = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) >= 2:
            rules.setdefault(parts[0], set()).update(parts[1:])

    for glob, wanted in EOL_RULES.items():
        require(glob in rules, f"missing line-ending rule for {glob}")
        require(wanted in rules.get(glob, set()), f"{glob} must be {wanted}")

    return problems, total[0]


def main():
    parser = argparse.ArgumentParser(description="M4-05 workflow structural check")
    parser.add_argument("--workflow", default=str(ROOT / ".github" / "workflows" / "ci.yml"))
    parser.add_argument("--gitattributes", default=str(ROOT / ".gitattributes"))
    args = parser.parse_args()

    workflow = Path(args.workflow)
    gitattributes = Path(args.gitattributes)
    wf_problems, wf_total = check_workflow(workflow)
    ga_problems, ga_total = check_gitattributes(gitattributes)
    problems = wf_problems + ga_problems

    print(
        f"workflow: workflow={workflow.name} gitattributes={gitattributes.name} "
        f"checks={wf_total - len(wf_problems)}/{wf_total} "
        f"eol_rules={ga_total - len(ga_problems)}/{ga_total}"
    )
    for problem in problems:
        print(f"workflow: problem: {problem}")
    if problems:
        print("workflow: FAIL")
        return 1
    print("workflow: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
