#!/usr/bin/env python3
"""CI registration consistency check (SSOT-based).

.github/test-list.sh is the single source of truth for CI test lists. This
script verifies:

  1. every tests/{unit,memory,stress,attack}/test_*.cpp is registered in the
     matching array of test-list.sh, and every array entry exists on disk;
  2. the comprehensive jobs consume the SSOT list: build/asan (ci.yml) and
     coverage/msan (nightly.yml) must source test-list.sh and reference the
     UNIT_TESTS/MEMORY_TESTS arrays; build must additionally reference the
     STRESS_TESTS/ATTACK_TESTS arrays (C++17 is the only standard that runs
     the full suite);
  3. windows-msvc (ci.yml) must source test-list.sh and reference all four
     arrays (its cmake --target line builds exactly what the arrays contain).

Tests added to tests/ but absent from test-list.sh were the most common CI
gap (it happened twice); this turns that into a hard gate instead of a
review catch. Jobs with deliberately partial lists (i386, arm64, cpp26, ...)
are not checked.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TEST_LIST = ROOT / ".github" / "test-list.sh"
CI = ROOT / ".github" / "workflows" / "ci.yml"
NIGHTLY = ROOT / ".github" / "workflows" / "nightly.yml"
TESTS = ROOT / "tests"

ARRAY_DIRS = {
    "UNIT_TESTS": "unit",
    "MEMORY_TESTS": "memory",
    "STRESS_TESTS": "stress",
    "ATTACK_TESTS": "attack",
}

# workflow file -> {job: arrays that the job must reference}
ARRAY_JOBS = {
    "ci.yml": {
        "build": ("UNIT_TESTS", "MEMORY_TESTS", "STRESS_TESTS", "ATTACK_TESTS"),
        "asan": ("UNIT_TESTS", "MEMORY_TESTS"),
        "windows-msvc": ("UNIT_TESTS", "MEMORY_TESTS", "STRESS_TESTS", "ATTACK_TESTS"),
    },
    "nightly.yml": {
        "coverage": ("UNIT_TESTS", "MEMORY_TESTS", "STRESS_TESTS", "ATTACK_TESTS"),
        "msan": ("MEMORY_TESTS",),
    },
}


def parse_arrays(text):
    """Extract NAME=( ... ) arrays from test-list.sh."""
    arrays, current = {}, None
    for line in text.splitlines():
        m = re.match(r"^([A-Z_]+)=\(", line)
        if m:
            current = m.group(1)
            arrays.setdefault(current, []).extend(re.findall(r"\w+", line[m.end():]))
            continue
        if current is not None:
            if line.strip().startswith(")"):
                current = None
            else:
                arrays[current].extend(re.findall(r"\w+", line))
    return arrays


def job_sections(text):
    """Split a workflow into {job_id: section} on 2-space-indented job keys."""
    sections, current, buf = {}, None, []
    for line in text.splitlines():
        m = re.match(r"^  ([a-zA-Z0-9_-]+):\s*$", line)
        if m:
            if current:
                sections[current] = "\n".join(buf)
            current, buf = m.group(1), []
        elif current is not None:
            buf.append(line)
    if current:
        sections[current] = "\n".join(buf)
    return sections


def main():
    arrays = parse_arrays(TEST_LIST.read_text())
    errors = []

    # 1. Disk <-> test-list.sh consistency.
    for arr, d in ARRAY_DIRS.items():
        listed = arrays.get(arr, [])
        disk = sorted(p.stem for p in (TESTS / d).glob("test_*.cpp"))
        for name in disk:
            if name not in listed:
                errors.append(f"{arr} in test-list.sh is missing tests/{d}/{name}.cpp")
        for name in listed:
            if name not in disk:
                errors.append(f"{arr} entry '{name}' has no tests/{d}/{name}.cpp")

    # 2. Comprehensive jobs must consume the SSOT list.
    for wf, jobs in ARRAY_JOBS.items():
        path = ROOT / ".github" / "workflows" / wf
        if not path.exists():
            errors.append(f"{wf} not found")
            continue
        sections = job_sections(path.read_text())
        for job, required in jobs.items():
            if job not in sections:
                errors.append(f"{wf}: job '{job}' not found")
                continue
            body = sections[job]
            if "test-list.sh" not in body:
                errors.append(f"{wf}/{job}: does not source .github/test-list.sh")
            for arr in required:
                if arr not in body:
                    errors.append(f"{wf}/{job}: does not reference {arr}")

    if errors:
        print("CI registration check FAILED:")
        for e in errors:
            print("  -", e)
        print("\nFix: update .github/test-list.sh and/or the workflow jobs.")
        return 1

    total = sum(len(arrays.get(a, [])) for a in ARRAY_DIRS)
    print(f"CI registration check OK: {total} tests registered in test-list.sh, "
          f"consumed by {sorted(j for jobs in ARRAY_JOBS.values() for j in jobs)}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
