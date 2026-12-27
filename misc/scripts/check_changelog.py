#!/usr/bin/env python3
"""Verify that a pull request adds a timestamped description entry to CHANGELOG.md."""
import argparse
from datetime import date
import json
import re
import subprocess
import sys

CHANGELOG_PATH = "CHANGELOG.md"
CHANGELOG_MIN_DESC_CHARS = 15
CHANGELOG_ENTRY = re.compile(
    r"^\s*(?:[-*]\s+)?\[?"
    r"(?P<year>\d{4})-(?P<month>\d{2})-(?P<day>\d{2})"
    r"[T ](?P<hour>\d{2}):(?P<minute>\d{2})(?::(?P<second>\d{2}))?"
    r"(?:\s*(?:UTC|Z|[+-]\d{2}:?\d{2}))?\]?"
    r"\s*(?:[-:\u2014|]\s*)?(?P<desc>.+?)\s*$",
    re.IGNORECASE,
)
CHANGELOG_PLACEHOLDER = re.compile(
    r"^(?:tbd|todo|wip|n/a|placeholder|update changelog|changelog)\.?$",
    re.IGNORECASE,
)


def valid_changelog_entry(text: str) -> bool:
    match = CHANGELOG_ENTRY.match(text)
    if match is None:
        return False
    try:
        date(int(match.group("year")), int(match.group("month")), int(match.group("day")))
    except ValueError:
        return False
    hour = int(match.group("hour"))
    minute = int(match.group("minute"))
    second = int(match.group("second") or 0)
    if not (0 <= hour <= 23 and 0 <= minute <= 59 and 0 <= second <= 59):
        return False
    desc = re.sub(r"\s+", " ", match.group("desc")).strip(" -:\u2014|")
    if len(desc) < CHANGELOG_MIN_DESC_CHARS or CHANGELOG_PLACEHOLDER.match(desc):
        return False
    return re.search(r"[A-Za-z0-9]", desc) is not None


def extract_added_lines(patch: str) -> list[str]:
    added = []
    for line in patch.splitlines():
        if line.startswith("+++") or not line.startswith("+"):
            continue
        added.append(line[1:])
    return added


def check_pr_files(files: list[dict]) -> str | None:
    entry = next(
        (item for item in files if item.get("filename") == CHANGELOG_PATH and item.get("status") != "removed"),
        None,
    )
    if entry is None or int(entry.get("additions", 0)) <= 0:
        return (
            f"PR must add a timestamped entry to {CHANGELOG_PATH} "
            "(format: '- [YYYY-MM-DD HH:MM UTC] Clear description of what the PR does')"
        )
    patch = entry.get("patch")
    if patch is None:
        return f"{CHANGELOG_PATH} diff patch was unavailable; keep the changelog addition concise so CI can verify it"
    if not any(valid_changelog_entry(line) for line in extract_added_lines(patch)):
        return (
            f"{CHANGELOG_PATH} addition must include a valid timestamp (YYYY-MM-DD HH:MM UTC) "
            f"and at least {CHANGELOG_MIN_DESC_CHARS} characters describing what the PR does"
        )
    return None


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", required=True)
    parser.add_argument("--pr", type=int, required=True)
    args = parser.parse_args(argv)
    out = subprocess.run(
        ["gh", "api", f"repos/{args.repo}/pulls/{args.pr}/files?per_page=100", "--paginate", "--jq", ".[]"],
        check=True,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
    ).stdout
    files = [json.loads(line) for line in out.splitlines() if line.strip()]
    error = check_pr_files(files)
    if error:
        print(f"::error file={CHANGELOG_PATH}::{error}")
        return 1
    print(f"OK: {CHANGELOG_PATH} contains a valid timestamped entry.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
