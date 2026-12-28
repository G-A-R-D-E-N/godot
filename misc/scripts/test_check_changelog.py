#!/usr/bin/env python3
"""Self-tests for misc/scripts/check_changelog.py."""
import importlib.util
from pathlib import Path
import unittest

SPEC = importlib.util.spec_from_file_location(
    "check_changelog", Path(__file__).resolve().parent / "check_changelog.py"
)
checker = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(checker)


def changelog_file(lines, status="modified"):
    patch = "@@ -1,1 +1,2 @@\n ## Garden Engine Fork Entries\n" + "\n".join(f"+{line}" for line in lines)
    return {"filename": "CHANGELOG.md", "status": status, "additions": len(lines), "patch": patch}


class CheckChangelogTest(unittest.TestCase):
    def test_missing_changelog_fails(self):
        err = checker.check_pr_files([{"filename": "core/os/os.cpp", "status": "modified", "additions": 3}])
        self.assertIn("must add a timestamped entry", err)

    def test_date_only_without_time_fails(self):
        err = checker.check_pr_files([changelog_file(["- [2026-12-27] Fixed Vulkan descriptor sync."])])
        self.assertIn("valid timestamp", err)

    def test_invalid_date_time_and_placeholder_fail(self):
        self.assertIsNotNone(checker.check_pr_files([changelog_file(["- [2026-02-31 15:54 UTC] Fixed Vulkan descriptor sync."])]))
        self.assertIsNotNone(checker.check_pr_files([changelog_file(["- [2026-12-27 25:99 UTC] Fixed Vulkan descriptor sync."])]))
        self.assertIsNotNone(checker.check_pr_files([changelog_file(["- [2026-12-27 15:54 UTC] Update changelog."])]))
        self.assertIsNotNone(checker.check_pr_files([changelog_file(["- [2026-12-27 15:54 UTC] fix"])]))

    def test_valid_utc_and_iso_pass(self):
        self.assertIsNone(checker.check_pr_files([changelog_file(["- [2026-12-27 15:54 UTC] Fix Jolt heightmap bounds check."])]))
        self.assertIsNone(checker.check_pr_files([changelog_file(["- 2026-12-27T15:54:00Z - Add DLSS 5 upscaling core."])]))

    def test_removed_changelog_fails(self):
        err = checker.check_pr_files([changelog_file(["- [2026-12-27 15:54 UTC] Removed."], status="removed")])
        self.assertIn("must add a timestamped entry", err)


if __name__ == "__main__":
    unittest.main()
