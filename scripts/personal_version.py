"""Derive a reproducible personal release from main's first-parent history."""

import os
import re
import subprocess
from pathlib import Path

# Last commit of the 1.9.3 fork. The first personal release is a build(release) commit.
BASE = "53d7159aff3b9d1f7712b945077419fe95fa06d0"
HEADER = re.compile(r"([a-z]+)(?:\([^()\n]+\))?(!?):\s+")
BREAKING = re.compile(r"^BREAKING[ -]CHANGE: ", re.MULTILINE)


def version_for(commits):
    major, minor, patch = 2, 0, 0
    for message in commits:
        match = HEADER.match(message)
        if not match:
            continue
        kind, breaking = match.groups()
        if breaking or BREAKING.search(message):
            major, minor, patch = major + 1, 0, 0
        elif kind == "feat":
            minor, patch = minor + 1, 0
        elif kind in {"fix", "perf", "refactor", "revert"}:
            patch += 1
    if max(major, minor, patch) > 65535:
        raise ValueError("Release exceeds the Windows file version limit")
    return f"{major}.{minor}.{patch}"


def main():
    log = subprocess.check_output(
        ["git", "log", "--first-parent", "--reverse", "-z", "--format=%B", f"{BASE}..HEAD"],
        cwd=Path(__file__).resolve().parents[1],
    ).decode("utf-8")
    version = version_for(log.split("\0"))
    print(version)
    if "GITHUB_ENV" in os.environ:
        with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as env:
            env.write(f"SNOW_SHOT_BUILD_VERSION={version}\n")


if __name__ == "__main__":
    main()
