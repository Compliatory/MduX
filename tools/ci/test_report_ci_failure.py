#!/usr/bin/env python3
"""Runs the script of report-ci-failure.yml against a stand-in for `gh`.

The workflow checks nothing out (ADR-069), so its script stays inside the YAML file; this test reads it from
there. Job records have the shape of the REST API's answer for the runs #652 reported.
"""
from __future__ import annotations

import json
import os
import subprocess
import tempfile
import textwrap
import unittest
from pathlib import Path

WORKFLOW = Path(__file__).resolve().parents[2] / ".github" / "workflows" / "report-ci-failure.yml"

PASSED = {"name": "changes", "conclusion": "success", "runner_id": 1000012455, "steps": [{}]}
SKIPPED = {"name": "macOS arm64 ASan + UBSan (Clang)", "conclusion": "skipped", "runner_id": None, "steps": []}
UNSTARTED = {"name": "macOS arm64 (Clang, MoltenVK)", "conclusion": "cancelled", "runner_id": 0, "steps": []}
CUT_SHORT = {"name": "macOS arm64 (Clang, MoltenVK)", "conclusion": "cancelled", "runner_id": 7, "steps": [{}]}
FAILED = {"name": "ASan + UBSan (GCC 16)", "conclusion": "failure", "runner_id": 8, "steps": [{}]}

# Logs each call; answers the jobs request and the issue list, and fails where the test asks it to.
FAKE_GH = """\
#!/bin/bash
printf '%s\\n' "$*" >> "$FAKE/calls"
case "$1 $2" in
  "api --paginate") [ -f "$FAKE/jobs" ] && cat "$FAKE/jobs" ;;
  "run rerun") [ ! -f "$FAKE/refuse-rerun" ] ;;
  "issue list") cat "$FAKE/issues" ;;
esac
"""


def script() -> str:
    """The `run: |` block of the workflow's one step."""
    _, _, block = WORKFLOW.read_text(encoding="utf-8").partition("      run: |\n")
    return textwrap.dedent(block)


class ReportCiFailureTests(unittest.TestCase):
    def report(self, pages: list[list[dict]] | None, attempt: int = 1, issues: list[dict] | None = None,
               refuse_rerun: bool = False) -> str:
        """Runs the script and returns the `gh` calls it made, in order."""
        with tempfile.TemporaryDirectory() as name:
            fake = Path(name)
            (fake / "gh").write_text(FAKE_GH, encoding="utf-8")
            (fake / "gh").chmod(0o755)
            if pages is not None:
                (fake / "jobs").write_text("".join(json.dumps({"jobs": page}) for page in pages), encoding="utf-8")
            (fake / "issues").write_text(json.dumps(issues or []), encoding="utf-8")
            if refuse_rerun:
                (fake / "refuse-rerun").touch()
            environment = {"PATH": f"{fake}:{os.environ['PATH']}", "FAKE": name, "GH_REPO": "owner/name",
                           "WORKFLOW": "Nightly", "EVENT": "schedule", "SHA": "abc", "URL": "https://example.invalid/1",
                           "RUN_ID": "42", "ATTEMPT": str(attempt), "ASSIGNEE": "someone"}
            subprocess.run(["bash", "-c", script()], env=environment, check=True, capture_output=True, text=True)
            return (fake / "calls").read_text(encoding="utf-8")

    def test_a_run_whose_only_loss_had_no_runner_is_run_again(self) -> None:
        for attempt in (1, 2):
            with self.subTest(attempt=attempt):
                calls = self.report([[PASSED, UNSTARTED, SKIPPED]], attempt)
                self.assertIn(f"runs/42/attempts/{attempt}/jobs", calls)
                self.assertIn("run rerun 42 --failed", calls)
                self.assertNotIn("issue", calls)

    def test_the_third_attempt_is_reported(self) -> None:
        calls = self.report([[PASSED, UNSTARTED]], attempt=3)
        self.assertNotIn("run rerun", calls)
        self.assertIn("issue create --title CI failure on develop: Nightly", calls)
        self.assertIn("- macOS arm64 (Clang, MoltenVK): never given a runner", calls)

    def test_a_failure_is_reported_at_once_and_names_every_job(self) -> None:
        # Over two pages, as the API answers a long job list.
        calls = self.report([[PASSED, UNSTARTED], [FAILED]])
        self.assertNotIn("run rerun", calls)
        self.assertIn("- macOS arm64 (Clang, MoltenVK): never given a runner", calls)
        self.assertIn("- ASan + UBSan (GCC 16): failure", calls)

    def test_a_job_cancelled_while_it_ran_is_reported(self) -> None:
        calls = self.report([[PASSED, CUT_SHORT]])
        self.assertNotIn("run rerun", calls)
        self.assertIn("- macOS arm64 (Clang, MoltenVK): cancelled", calls)

    def test_a_run_with_no_job_to_blame_is_reported(self) -> None:
        # A workflow file GitHub could not start has no job at all.
        self.assertIn("issue create", self.report([[]]))

    def test_what_cannot_be_read_or_run_again_is_still_reported(self) -> None:
        self.assertIn("issue create", self.report(None))
        self.assertIn("issue create", self.report([[UNSTARTED]], refuse_rerun=True))

    def test_an_open_issue_takes_a_comment(self) -> None:
        issues = [{"number": 5, "title": "CI failure on develop: Other"}, {"number": 9, "title": "CI failure on develop: Nightly"}]
        calls = self.report([[FAILED]], issues=issues)
        self.assertIn("issue comment 9 --body The schedule run of Nightly failed on abc", calls)
        self.assertNotIn("issue create", calls)


if __name__ == "__main__":
    unittest.main()
