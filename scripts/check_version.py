#!/usr/bin/env python3
"""Check that all version representations agree with the root VERSION file.

The root VERSION file drives CMake, Conan and vcpkg. version.hpp additionally
exposes the version to C++ users, so its numeric macros and string must match.
When --tag is supplied (release workflow), the release tag must match too.
"""

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERSION_FILE = ROOT / "VERSION"
HEADER = ROOT / "include" / "emhash" / "version.hpp"
README = ROOT / "README.md"
VERSION_RE = re.compile(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", help="release tag to validate, e.g. v1.3.0")
    args = parser.parse_args()

    errors = []
    source = VERSION_FILE.read_text(encoding="utf-8").strip()
    match = VERSION_RE.fullmatch(source)
    if not match:
        print(f"Version check FAILED: invalid VERSION {source!r}; expected numeric X.Y.Z")
        return 1

    major, minor, patch = match.groups()
    header = HEADER.read_text(encoding="utf-8")
    expected_macros = {
        "EMHASH_VERSION_MAJOR": major,
        "EMHASH_VERSION_MINOR": minor,
        "EMHASH_VERSION_PATCH": patch,
    }

    for name, expected in expected_macros.items():
        found = re.search(rf"^#define\s+{name}\s+(\S+)\s*$", header, re.MULTILINE)
        if not found:
            errors.append(f"missing {name} in {HEADER.relative_to(ROOT)}")
        elif found.group(1) != expected:
            errors.append(f"{name} is {found.group(1)}, expected {expected}")

    string_match = re.search(r'^#define\s+EMHASH_VERSION_STRING\s+"([^"]+)"\s*$', header, re.MULTILINE)
    if not string_match:
        errors.append("missing EMHASH_VERSION_STRING in version.hpp")
    elif string_match.group(1) != source:
        errors.append(f"EMHASH_VERSION_STRING is {string_match.group(1)!r}, expected {source!r}")

    readme = README.read_text(encoding="utf-8")
    badge = re.search(r"img\.shields\.io/badge/version-([0-9A-Za-z.-]+)-green", readme)
    if not badge:
        errors.append("README version badge not found")
    elif badge.group(1) != source:
        errors.append(f"README version badge is {badge.group(1)!r}, expected {source!r}")

    fetch_tag = re.search(r"GIT_TAG\s+v([0-9A-Za-z.-]+)", readme)
    if not fetch_tag:
        errors.append("README FetchContent GIT_TAG not found")
    elif fetch_tag.group(1) != source:
        errors.append(f"README FetchContent GIT_TAG is v{fetch_tag.group(1)}, expected v{source}")

    # vcpkg reads the port manifest, so its literal version must track VERSION
    # (the installed manifest copy is rendered from vcpkg.json.in by the portfile).
    vcpkg_manifest = ROOT / "scripts" / "vcpkg" / "vcpkg.json"
    if vcpkg_manifest.exists():
        manifest = vcpkg_manifest.read_text(encoding="utf-8")
        port_version = re.search(r'"version"\s*:\s*"([^"]*)"', manifest)
        if not port_version:
            errors.append("scripts/vcpkg/vcpkg.json is missing a version entry")
        elif port_version.group(1) != source:
            errors.append(
                f"scripts/vcpkg/vcpkg.json version is {port_version.group(1)!r}, expected {source!r}"
            )

    if args.tag is not None:
        tag = args.tag[1:] if args.tag.startswith("v") else args.tag
        tag_match = re.fullmatch(r"(\d+\.\d+\.\d+)(?:-[0-9A-Za-z.-]+)?", tag)
        if not tag_match or tag_match.group(1) != source:
            errors.append(f"release tag {args.tag!r} does not match VERSION {source!r}")

    if errors:
        print("Version consistency check FAILED:")
        for error in errors:
            print("  -", error)
        print("\nFix: update VERSION, include/emhash/version.hpp and README release references together.")
        return 1

    tag_message = f", tag {args.tag}" if args.tag else ""
    print(f"Version consistency check OK: {source} (CMake/Conan/vcpkg and C++ macros){tag_message}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
