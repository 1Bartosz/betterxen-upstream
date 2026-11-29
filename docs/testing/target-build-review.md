# Target-Build Bring-Up: Development Cycle and Review

This is how any number of contributors run a project-authorized target build on BetterXen, turn what they find into pull requests, and review each other's work. It applies [AGENTS.md](../../AGENTS.md) Sections 5–7 to target-build work. It does not change those rules. A build counts as project-authorized only under the conditions in AGENTS.md Section 6.

## Roles

- **Bring-up keeper.** One person keeps a running branch (for example `bringup/<milestone>`). It merges the open fix branches, so the title can be run end to end. This branch is never proposed for `main`. The role can rotate.
- **Author.** Turns one finding into one single-track PR.
- **Reviewer.** Anyone other than the author who holds the same authorized materials. Reviews are spread across contributors. Nobody reviews only their own area.
- **Merger.** A maintainer other than the original author, as AGENTS.md Section 7 requires.

Work is organised by **area**, not by person. Areas follow the tracks in [parallel-tracks.md](../architecture/parallel-tracks.md): memory and storage, D3D12, XG, runtime and audio, shaders, tests and tooling. Each contributor claims an issue in an area. As more people join, an area takes more claims, but its file scope stays the same.

## Cycle

1. **Measure on the bring-up branch.** Run the title only through the offline-run procedure below. Find the first blocker with BetterXen's own diagnostics (the opt-in switches listed below).
2. **Record the evidence privately.** Logs, addresses, decompiled output, screenshots and notes go in the team's private evidence store, never in this repository. Each note gets an ID.
3. **Open an issue** for the blocker. Name the API or contract. Do not name the title.
4. **Fix it on a track branch off `main`.** Stay within the issue's file scope. Add or update a synthetic conformance test for every contract the fix relies on.
5. **Open a PR**, using the description template below. The bring-up keeper merges the branch into the bring-up branch so that later blockers can be found.
6. **Review independently** (see "What a reviewer does").
7. **Merge and re-sync.** After a merge, the bring-up keeper rebases the bring-up branch on `main` and drops the merged branch.
8. **Advance the milestone ladder** once its evidence is recorded:
   boots → first frame → frame loop for 10 minutes → first rendered pixels → menu → in-game.
   Each PR states which rung it affects.

## PR description template

```text
Contract:     the derived facts (sizes, offsets, slot orders, flags, units, return values)
Source:       "authorized SDK documentation" and/or "target-build observation";
              never quote header text, never name the title or build
Evidence:     private evidence note ID(s)
Reproduce:    the BX_* switches and log events a reviewer checks on the bring-up branch
Test:         the conformance test that asserts the contract, and how its expected
              values were derived independently of the implementation
Milestone:    the rung this affects, and the measured result before and after
```

## What a reviewer does

The reviewer re-derives the contract and does not rely on the PR's conclusions (AGENTS.md Section 5).

1. **Documentation facts.** Compile a local probe against their own copy of the authorized headers and print the sizes, offsets and constants. Probes and their output stay outside this repository.
2. **Title behaviour.** If the fix depends on how the title uses an API (for example, units it stores or flags it passes), check this independently in the reviewer's own analysis project.
3. **Title run.** Run the title from the PR branch merged into the bring-up branch, using the offline-run procedure. Confirm the stated before-and-after result.
4. **Checks.** Run the AGENTS.md Section 8 checks. Confirm that the conformance test's expected values do not come from the code under test.
5. **Post the review.** Say what was re-derived and what was run, without proprietary details. Refer to the private evidence note IDs.

## Offline-run procedure

Every title run must be unable to reach the network. Some titles upload crash dumps.

1. Stop the bottle's `wineserver`.
2. Inside the same sandbox that will run the title, run a network probe that must report that the network is blocked. If it does not, do not start the title.
3. Start the title with `bx-cli run --bottle <bottle> --backend d3dmetal`, inside a `sandbox-exec` profile that denies outbound IP traffic.

Everyone uses the same pinned environment: the same build version, CrossOver version, macOS version and `bx-cli` profile. A result is reported together with that environment.

## Diagnostics

All diagnostic switches are off unless set:

| Switch | Effect |
| --- | --- |
| `BX_TRACE_D3D=1` | Logs every D3D12 call through the Xbox-layout tables |
| `BX_NULL_RENDER=1` | Pipelines that cannot be built become null pipelines; their draws are skipped and logged |
| `BX_PRESENT_DUMP=<folder>` | Writes presented frames as BMP files, every Nth present (`BX_PRESENT_DUMP_EVERY`, default 64) |
| `BX_XMEM_TRACE=1` | Logs physical page allocations, frees and mappings |
| `BX_DSTORAGE_TRACE=1` | Logs DirectStorage requests and how each one was completed |
| `BX_VEH_AV_CONTEXT=1`, `BX_VEH_AV_ALL=1` | Access-violation context, including the stack |
| `BX_VEH_HIT=<addresses>` | Software code breakpoints |
| `BX_VEH_WATCH`, `BX_VEH_WATCH_RANGE` | Write watches over one address or a range |
| `BX_VEH_SAMPLE=<ms>` | Sampling profiler |

Their output can contain title addresses and file names. It stays in the private evidence store.

## What never enters the repository

AGENTS.md Section 6 lists these in full. In particular, never commit or post:

- SDK header or documentation text;
- the title's name or file names;
- hashes, addresses or raw logs;
- decompiled code or disassembly;
- screenshots;
- personal paths.

Contracts are recorded as derived facts only.
