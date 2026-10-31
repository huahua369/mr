#!/usr/bin/env python3
"""M4-05/M4-02/M4-03 workflow structural check: text invariants, no PyYAML.

Proves the frozen shape of .github/workflows/ci.yml and the line-ending rules
in .gitattributes: three jobs (windows on windows-latest, linux on the pinned
ubuntu-24.04, macos on the pinned macos-14), every required piece of each job
present exactly where the designs put it, and the GPU-only arms that a hosted
runner cannot run absent. This is not a YAML parser -- a green run means "the
file still says exactly what the design tables froze", not "GitHub will accept
the YAML" (architecture section 12).
"""

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

FORBIDDEN = [
    "--screenshot",   # pixel gates need a GPU
    "m1-08-verify",   # the local six-segment chain, not a CI arm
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
    require(job_keys == ["windows", "linux", "macos"], f"expected jobs 'windows', 'linux' then 'macos', found {job_keys}")

    def job_body(name):
        start = None
        for index, line in enumerate(jobs):
            if re.match(rf"^  {re.escape(name)}:\s*$", line):
                start = index + 1
                break
        if start is None:
            return None
        body = []
        for line in jobs[start:]:
            if re.match(r"^  [A-Za-z0-9_.-]+:\s*$", line):
                break
            body.append(line)
        return body

    bodies = {name: job_body(name) for name in ("windows", "linux", "macos")}
    runners = {"windows": "windows-latest", "linux": "ubuntu-24.04", "macos": "macos-14"}
    scripts = {
        "windows": "bash tools/ci_windows.sh",
        "linux": "bash tools/ci_linux.sh",
        "macos": "bash tools/ci_macos.sh",
    }
    bootstraps = {
        "windows": "bootstrap-vcpkg.bat",
        "linux": "bootstrap-vcpkg.sh",
        "macos": "bootstrap-vcpkg.sh",
    }

    for name, runner in runners.items():
        body = bodies[name] or []
        require(bodies[name] is not None, f"missing the {name} job")
        require(
            any(re.match(rf"^    runs-on:\s*{re.escape(runner)}\s*$", line) for line in body),
            f"the {name} job must run on {runner}",
        )
        require(
            any(re.match(r"^    timeout-minutes:\s*\d+\s*$", line) for line in body),
            f"the {name} job must set a numeric timeout-minutes",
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

    for name in ("windows", "linux", "macos"):
        body = bodies[name] or []
        cache_step = step_text(body, "actions/cache@v4")
        require(cache_step is not None, f"the {name} job must restore the vcpkg binary cache")
        require(
            len(re.findall(r"actions/cache@v4", "\n".join(body))) == 1,
            f"the {name} job must have exactly one actions/cache@v4 step",
        )
        key_line = ""
        if cache_step is not None:
            key_line = next(
                (line for line in cache_step.splitlines() if re.match(r"^\s*key:\s*\S", line)),
                "",
            )
        require(
            "hashFiles('vcpkg.json')" in key_line,
            f"the {name} cache key must hash vcpkg.json",
        )
        require(
            "runner.os" in key_line,
            f"the {name} cache key must include runner.os so the jobs never share bytes",
        )
        require(
            cache_step is not None and "vcpkg-cache" in cache_step,
            f"the {name} cache must store the vcpkg-cache binary directory",
        )

    windows_body = "\n".join(bodies["windows"] or [])
    linux_body = "\n".join(bodies["linux"] or [])
    macos_body = "\n".join(bodies["macos"] or [])
    for name in ("windows", "linux", "macos"):
        body = "\n".join(bodies[name] or [])
        require(bootstraps[name] in body, f"the {name} job must bootstrap vcpkg with {bootstraps[name]}")
        require(scripts[name] in body, f"the {name} job must call {scripts[name]}")
    require(
        bootstraps["windows"] not in linux_body and bootstraps["windows"] not in macos_body,
        "bootstrap-vcpkg.bat belongs to the windows job only",
    )
    require(bootstraps["linux"] not in windows_body, "bootstrap-vcpkg.sh has no place in the windows job")
    require(bootstraps["macos"] not in windows_body, "bootstrap-vcpkg.sh has no place in the windows job")

    require("apt-get install" in linux_body, "the linux job must install its system libraries with apt-get install")
    require("apt-get" not in windows_body, "apt-get has no place in the windows job")
    require("apt-get" not in macos_body, "apt-get has no place in the macos job")

    for name in ("windows", "linux", "macos"):
        body = "\n".join(bodies[name] or [])
        self_checks = re.findall(r"^\s*run:\s*python3? tools/check_ci_workflow\.py\s*$", body, re.M)
        require(
            len(self_checks) == 1,
            f"the {name} job must run python tools/check_ci_workflow.py exactly once, found {len(self_checks)}",
        )

    for script in scripts.values():
        found = re.findall(rf"^\s*run:\s*{re.escape(script)}\s*$", text, re.M)
        require(len(found) == 1, f"{script} must appear exactly once, found {len(found)}")

    for name in ("windows", "linux", "macos"):
        body = bodies[name] or []
        upload_step = step_text(body, "actions/upload-artifact@v4")
        require(upload_step is not None, f"the {name} job must upload ci logs on failure")
        require(
            upload_step is not None and "if: failure()" in upload_step,
            f"the {name} artifact upload must run only on failure",
        )
        require(
            upload_step is not None and "out/ci-logs" in upload_step,
            f"the {name} artifact upload must ship out/ci-logs",
        )

    uses = re.findall(r"^\s*(?:- )?uses:\s*(\S+)\s*$", text, re.M)
    require(len(uses) >= 8, f"expected at least eight uses: steps, found {len(uses)}")
    for ref in uses:
        tag = ref.rsplit("@", 1)[1] if "@" in ref else ""
        require(bool(tag) and tag not in ("main", "master"), f"uses: {ref} must pin a version tag")

    for needle, label in (
        ("vcpkg.json", "read the vcpkg baseline from vcpkg.json"),
        ("builtin-baseline", "parse builtin-baseline"),
        ("bootstrap-vcpkg.bat", "bootstrap vcpkg on windows"),
        ("bootstrap-vcpkg.sh", "bootstrap vcpkg on linux"),
        ("VCPKG_ROOT", "export VCPKG_ROOT for the CI scripts"),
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
