#!/usr/bin/env python3
"""Decides which C++ build-and-test jobs a workflow run needs (ADR-069).

Host-only tool (ADR-004): standard library only, no third-party dependencies.

Reads the file list GitHub reports for a pull request on standard input and prints ``code=true`` or
``code=false``, a line a workflow step appends to ``$GITHUB_OUTPUT``. The input is one repository-
relative path per line, or with ``--github-files`` one JSON object per line as the pull-request
files API returns them: then both ``filename`` and, for a rename, ``previous_filename`` are
classified. A rename moves a file out of its old path as surely as a deletion does, so
``src/x.cpp`` renamed to ``docs/x.md`` is a source change, not prose. ``code=false`` means every path is prose that no build, test or tool reads, so the
toolchain legs can be skipped; a skipped job still satisfies a required status check.

The rule fails toward building. A path is docs-only only when it is a Markdown file in one of the
places below *and* is not one of the documents a build-time check reads. Anything else - source,
CMake, workflows, schemas, JSON or TOML under ``docs/``, an unknown extension - selects the full
build, and so does an empty list, because an empty list means the file list could not be read
rather than that nothing changed.

With ``--event``, ``--ref`` and ``--base-ref`` it also prints the tier of the run (ADR-069), two
more lines: ``platforms`` says whether the toolchains beyond the pull-request tier (Windows, macOS,
and the screen verification on Clang) run, and ``sanitizers`` whether the ASan/UBSan jobs do. A
pull request that does not target master gets neither; a push to develop gets the platforms; a
release pull request, a push to master, the nightly schedule and a manual dispatch get both. A
pull request to master is also never docs-only: a release needs the complete run on its own commit.

Usage:
    gh api --paginate repos/OWNER/REPO/pulls/N/files --jq '.[]' \\
        | python3 tools/ci/classify_changes.py --github-files

Exit status 0 always when the input was read; the decision is in the output.
"""
from __future__ import annotations

import argparse
import json
import sys
from collections.abc import Iterable
from pathlib import PurePosixPath

# Markdown under these roots, and at the repository root, is prose only.
DOCS_ONLY_ROOTS: tuple[str, ...] = ("docs", "software_development_file", "examples")

# Markdown that a build-time check reads. `tools/docs-lint/check_documented_test_selectors.py` runs
# in the GCC leg against a built CTest tree and parses exactly these files for `ctest -R` selectors,
# so a change to one of them is a change to something that leg verifies.
BUILD_READ_DOCUMENTS: frozenset[str] = frozenset({"AGENTS.md", "docs/getting-started.md"})
BUILD_READ_PREFIXES: tuple[str, ...] = (".agents/",)


def is_docs_only(path: str) -> bool:
    """Returns True when `path` is Markdown that nothing in a build or test reads."""
    normalized = path.strip()
    if normalized.startswith("./"):
        normalized = normalized[2:]
    if not normalized.endswith(".md"):
        return False
    if normalized in BUILD_READ_DOCUMENTS or normalized.startswith(BUILD_READ_PREFIXES):
        return False
    parts = PurePosixPath(normalized).parts
    if len(parts) == 1:
        return True
    return parts[0] in DOCS_ONLY_ROOTS


def needs_code_build(paths: Iterable[str]) -> bool:
    """Returns True unless there is at least one path and every path is docs-only."""
    changed = [path for path in paths if path.strip()]
    if not changed:
        return True
    return not all(is_docs_only(path) for path in changed)


def paths_from_github_files(lines: Iterable[str]) -> list[str]:
    """Every path a pull-request files entry touches: the new one, and the old one of a rename.

    A line that is not a JSON object with a string `filename` raises ValueError, so a malformed
    listing selects the build (see main) instead of being read as an empty, docs-only change.
    """
    paths: list[str] = []
    for line in lines:
        if not line.strip():
            continue
        entry = json.loads(line)
        if not isinstance(entry, dict) or not isinstance(entry.get("filename"), str):
            raise ValueError(f"not a pull-request file entry: {line[:120]!r}")
        paths.append(entry["filename"])
        previous = entry.get("previous_filename")
        if isinstance(previous, str) and previous:
            paths.append(previous)
    return paths


def tier(event: str, ref: str, base_ref: str) -> tuple[bool, bool]:
    """Returns (platforms, sanitizers) for a run. Anything unrecognised gets both."""
    if event == "pull_request":
        complete = base_ref == "master"
        return complete, complete
    if event == "push" and ref == "refs/heads/develop":
        return True, False
    return True, True


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--github-files", action="store_true")
    parser.add_argument("--event")
    parser.add_argument("--ref", default="")
    parser.add_argument("--base-ref", default="")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    lines = sys.stdin.read().splitlines()
    if args.github_files:
        try:
            paths = paths_from_github_files(lines)
        except ValueError:
            # Unreadable input selects the build, like an empty list does.
            paths = []
    else:
        paths = lines
    decision = needs_code_build(paths)
    if args.event is not None:
        if args.event != "pull_request" or args.base_ref == "master":
            decision = True
    print(f"code={'true' if decision else 'false'}")
    if args.event is not None:
        platforms, sanitizers = tier(args.event, args.ref, args.base_ref)
        print(f"platforms={'true' if platforms else 'false'}")
        print(f"sanitizers={'true' if sanitizers else 'false'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
