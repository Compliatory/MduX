# ADR-069: A pull-request tier and a complete run at milestones

## Status
Proposed

## Context
Every pull request ran every toolchain, both sanitizer jobs and every rendered-truth test. The verdict took about two
hours, set by the two ASan/UBSan jobs (#584), and each restack of a stack of pull requests ran it again. Measured on
one run (2026-12-10): of the 18 644 CPU-seconds of tests in the Linux sanitizer job, 17 480 were `verify.screen.*`,
and a component gallery screen cost about 560 s there against 12 s unsanitized, once per theme and variant.

## Medical Device Considerations
- IEC 62304: verification activities are unchanged; **when** some of them run changes. A change can now be merged into
  `develop` before every toolchain and the sanitizers have seen it. It cannot be released that way: the release pull
  request to `master` runs the complete set on its own commit.
- Risk management: the residual risk is a defect found after merge instead of before. It is bounded by the run after
  every push to `develop` (all toolchains) and the nightly complete run (sanitizers).
- IEC 62366: none. Cybersecurity: the failure reporter has `issues: write` and, since #652, `actions: write`; it
  checks out nothing and runs on `workflow_run`.
- Nothing here establishes certification or compliance.

## Decision
1. Three sets of jobs, selected by `tools/ci/classify_changes.py` through the `changes` reusable workflow:

   | Run | Linux GCC | Linux Clang | Windows, macOS | ASan + UBSan (Linux, macOS) |
   |---|---|---|---|---|
   | Pull request to `develop` or a predecessor branch | all gates | all but screen verification | skipped | skipped |
   | Push to `develop` | all gates | all gates | all gates | skipped |
   | Pull request to `master`, push to `master`, nightly, `workflow_dispatch` | all gates | all gates | all gates | all |

   Lint, the documentation checks, CodeQL and the security analysis run on every pull request as before.
2. **Job names do not change.** A skipped job satisfies a required check, so the `master` branch protection settings
   stay as they are, and on a pull request to `master` none of them is skipped. That pull request is never classified
   as prose-only.
3. **A release requires the complete run, green, on the commit it releases** - the release pull request's checks.
4. **On demand**: `gh workflow run <workflow> --ref <branch>` runs the complete set for a branch. A change to binary
   parsing or to memory ownership should be run through `sanitizers.yml` this way before merge.
5. **Failures nobody is watching are reported.** A failed run on `develop`, after a push or nightly, opens an issue
   assigned to the maintainer, or comments on the open one (the `report-ci-failure` workflow). Since #652 a run whose
   only unfinished jobs never had a runner is run again first, twice at most: GitHub cancels such a job after 15 minutes
   in the queue, which says nothing about the commit and leaves it unchecked there.
6. **The sanitized rendered-truth tests leave out the theme variants** of each screen, as they already left out the
   pseudo-locale gates. A theme changes colours, not code paths; every theme is still verified unsanitized on every
   toolchain, and the base screen and its right-to-left variant stay sanitized.

7. **The sanitized builds compile at `-O1`**, as the sanitizers' documentation recommends. Measured locally with
   GCC 16.1, ASan and UBSan, one gallery screen's verification: 389 s at `-O0`, 85 s at `-O1`. On GCC one false
   `-Wmaybe-uninitialized` inside `<regex>` is switched off in that job. The coverage report is measured on the
   optimised build, so its line attribution is approximate; it was never a gate.

## Alternatives Considered
- **Select `verify` tests from the changed paths.** Not adopted: a shared module, a baker or a font reaches every
  screen, and a rule that guesses wrong skips the one that fails. The tiers get the time without a guess.
- **Skip the matrix for a restack whose diff is unchanged.** Not adopted: the base moved, so the tree under test did.
- **Run only Linux after a push to `develop`.** Not adopted: the platform runs take minutes, save the compiler
  caches the other branches restore, and name the merge that broke a platform.
- **Shard the sanitized tests across runners.** Not adopted: no longer on the path of daily work.

## Consequences
### Positive
- A pull request to `develop` waits for the two Linux jobs, about ten minutes, and no macOS runner.
- A release cannot proceed on a partial run.

### Negative
- A defect specific to MSVC, to macOS or visible only under a sanitizer appears after merge.
- A pull request's green checks include skipped jobs; "skipped" is not evidence that the tree passed there.

### Risks
- The nightly run is disabled by GitHub after 60 days without repository activity; the release pull request still runs
  the complete set.

## Implementation Notes
- Statements elsewhere that a gate runs "on every leg" or "on all four toolchains" read as: on every leg **of the run**,
  per the table above.
- The `develop` run that a stacked successor waits for ([AGENTS.md](../../AGENTS.md), "Stacked delivery") is the
  second row of the table.
- A local configure that sets neither `MEDUI_CONFORMANCE_DIR` nor `CI` fetches the pinned MedUI corpus, so a new
  diagnostic code fails locally rather than only in CI.

## References
- `tools/ci/classify_changes.py`; the `changes` and `report-ci-failure` workflows under `.github/workflows/`.
- Issues #584, #386, #652.

## Approval
- **Decision Date**: 2026-12-10
- **Approved By**: pending
