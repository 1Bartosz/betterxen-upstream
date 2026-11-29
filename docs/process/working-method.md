# Working Method: the Blocker Loop

**Status: proposed.** This replaces issue-wave planning for everything from M3 on. It needs the rule changes listed [at the end](#rule-changes-this-needs) before it is binding.

Every collaborator has the project-authorized target build and can run it. That changes how the project should work: the build itself tells us what to do next. This document says how we listen to it.

## Why change

What the first target-build runs taught us, in one week:

- **The build finds what tests cannot.** M1 was verified complete, and the build still stopped on a missing handle-duplication call, an untrapped instruction loop and a page-remapping race. Nobody would have written an issue for any of them.
- **Guessing is expensive.** A stall was blamed on network polling for a day. A thread sample showed in ten minutes that the presenting thread was zeroing memory one trapped instruction at a time.
- **A helpful workaround can hide the real path.** Null-render mode answered every pipeline call with success. That kept the frame loop alive and hid the fact that the build falls back to shader containers when its pipeline cache is refused.
- **One run proves little.** The build takes different start-up paths from run to run. Two separate blockers looked like one "intermittent early stop" until runs were counted and compared.
- **Process cost outran progress.** Large pull requests with long descriptions waited on reviews; five were merged by owner bypass to keep moving. Two sessions shared one game bottle and waited on each other. A full disk broke a batch of runs.

## Principles

1. **The run decides.** The next task is the first blocker in the latest run report, not the next item in a plan written earlier.
2. **Measure before fixing.** A fix starts from a recorded observation: a logged call, a thread sample, a fault record. A hypothesis is not a reason to write code.
3. **Smallest fix, then run again.** One blocker, one change, ten runs.
4. **Fail loudly where the console would fail.** A call BetterXen cannot perform returns an error and logs it. It never returns success with an empty result unless a switch that says so is on.
5. **Every contract gets a test.** A fix that teaches a shim a new contract adds a synthetic conformance test for it, so the lesson survives.
6. **Risks first.** A question that could stop the whole route is tested before the work that depends on it.

## The loop

```text
run x10 → run report → first blocker → evidence → smallest fix + test → run x10 → merge → next
```

| Step | Who | Output |
| --- | --- | --- |
| **Run** | The driver (rotates weekly) runs `main` ten times each working day | The day's run report, posted to the ladder issue |
| **Triage** | Driver and lane leads, 15 minutes | Each new blocker has one owner and one lane, or is marked "needs evidence" |
| **Evidence** | Owner | What the build asked for and what it got: the call, its arguments' shape, the result, the thread that stopped |
| **Fix** | Owner | The smallest change that removes the blocker, plus its conformance test |
| **Proof** | Owner | Ten runs before and after, from the run report |
| **Review** | One reviewer from another lane | Reads the diff, runs the test, checks the proof |
| **Merge** | Reviewer or any maintainer | `main` moves; the ladder issue is updated |

A blocker nobody can explain within a day gets a second person and a thread sample or disassembly session, not more log reading.

## Run protocol

A run is comparable only if it is made the same way.

- **Build:** the current `main` (or `main` plus exactly one branch under test), built with `scripts/build-shims.sh`.
- **Sandbox:** the offline runner. It refuses to start unless a probe confirms outbound network is blocked.
- **Bottle:** one bottle per collaborator and per agent session, named for its owner. Bottles are never shared between concurrent runs.
- **Count:** ten runs for any claim. Report every run, not the best one.
- **Length:** long enough for the rung (5 minutes for M3).
- **Machine:** state the chip and memory. Gates are judged on a 16 GB machine.

**The run report** is produced by the launcher, not written by hand. Per run it gives:

- the outcome: frames presented, clean timeout, early exit and its status, or hang;
- the path taken: which optional start-up branches the build followed;
- every unimplemented call reached, counted;
- every fault inside a BetterXen module;
- the pipelines drawn with: translated, passed through, skipped;
- when a run stops presenting: a sample of every thread's stack.

Two reports are compared by a tool, so "what changed" is a table, not a reading exercise.

## Lanes

Tracks A–F remain as **directory ownership** (who reviews what). Day-to-day work is organised by lanes that follow the build's needs. A lane has a lead and takes blockers in its area whatever directory they touch.

| Lane | Area | Directories it usually touches |
| --- | --- | --- |
| **Runtime** | Game runtime services, users, saves, async and task queues, audio, input | `shims/xgameruntime/`, `shims/audio/`, `shims/gameinput/` |
| **Memory & storage** | Virtual and physical memory, page mapping, DirectStorage, texture layout | `shims/xmem/`, `shims/xcrdapi/`, `shims/xg_xs/` |
| **Graphics device** | D3D12 objects, descriptors, command lists, pipelines, presentation | `shims/d3d12_xs/` |
| **Shaders** | The translator, its corpus, D3DMetal capability checks | `shader-transpiler/`, `shims/d3d12_xs/` (bridge only) |
| **Tooling** | Runner, run report, sampler, diagnostics, CI | `launcher/`, `shims/runtime_veh/`, `scripts/` |

The **driver** role rotates weekly across lanes. The driver does not fix blockers; the driver keeps the ladder issue true.

Two collaborators never investigate the same blocker unless triage paired them. The ladder issue shows who holds what.

## Sources of truth, in order

When a fix needs to know what the console does, use the strongest source available and say which one in the pull request.

| Rank | Source | Use |
| --- | --- | --- |
| 1 | **Authorized GDK documentation and headers** | Slot orders, structure layouts, flag values, documented behaviour. Derived facts may be committed; the files never are. |
| 2 | **Our own compiler output for our own source** | Shader binary conventions, checked with the console compiler from the GDK. |
| 3 | **Observation of the target build at run time** | What it calls, with what, and what it does with the answer. |
| 4 | **Call-site analysis of the target build** (a disassembler such as Ghidra) | When run-time observation cannot explain a wait or a branch. Local only: record the contract learned, never code, addresses or names from the build. |
| 5 | **The authorized upstream emulator's source** | A hint about what the build needs. It is not a reference for correctness: confirm with ranks 1–4 or with a run. |

Collaborators may install the GDK and a disassembler for this work. The conditions in AGENTS.md §6 are unchanged.

## Pull requests

**One blocker per pull request.** A pull request description has five short parts and nothing else:

1. **Blocker:** what the build did, in one sentence, with the run-report line.
2. **Contract:** what the console does, and the source rank it comes from.
3. **Fix:** what changed.
4. **Test:** the conformance test added, and that it fails without the fix.
5. **Proof:** runs before and after (for example "status-5 exits: 4/10 → 0/10").

**Review** is by one person from another lane, within one working day. The reviewer runs the test and reads the proof.

**Deep review** (a second reviewer who re-derives the contract from the source) is required only for:

- a change under `abi/`;
- a new or changed translator instruction class;
- a contract taken from source rank 4 or 5;
- anything touching security, licensing or the sandbox.

**Merging.** The author does not merge their own pull request. If a pull request has waited a full working day with green checks and no reviewer, a maintainer other than the author may merge it and record why in the pull request. That replaces ad-hoc bypasses.

**No stacked pull requests deeper than two.** A long stack means the base should have merged already.

## References and evidence

- **Private evidence store.** Each collaborator keeps run logs, dumps, disassembly and captures outside the repository. Nothing from the build goes into git, an issue or a pull request: no bytes, no file names, no hashes, no addresses.
- **What may be published:** counts, sizes, the shape of a call, the contract learned.
- **Reference images.** For M4 and M7 we need to know what correct looks like. Sources, in order: a collaborator's own capture from a real console running the same content; published footage. References live in the private store. A pull request cites "matches reference screen 3", not the image.
- **The ladder issue** is the one public place for status: the current rung, the gate's latest ten-run result, and the open blockers with owners.

## Environment

- `bx-cli doctor` must pass before a run counts. It checks the toolchain, CrossOver, free disk space (at least 10 GB) and that the bottle is not in use.
- Scratch Wine prefixes and build directories are removed after use; they are the main reason disks fill.
- At most four build jobs and one GPU workload per machine (AGENTS.md §3 already says this; two concurrent game runs on one machine break it).

## What we stop doing

- Opening issues for subsystems the build has not asked for.
- Claiming a milestone from synthetic tests alone.
- Reporting a single good run.
- Returning success from a call we do not implement.
- Writing long pull-request descriptions and research documents about work not yet done.
- Running two investigations of the same symptom in parallel sessions.

## The first two weeks

In order. Each item names the rung it serves.

| # | Action | Lane | Serves |
| --- | --- | --- | --- |
| 1 | Move the offline runner, the per-run report and the thread sampler into the repository; add the ten-run summary and the report diff | Tooling | Every later step |
| 2 | Land the `CLZERO` loop fix with a conformance test | Tooling | M3 |
| 3 | Land the missing runtime calls, one pull request per interface, each with a test | Runtime | M3 |
| 4 | Make the serialized-pipeline calls fail and log; narrow null-render mode to draws, not creation results | Graphics device | M3, M4 |
| 5 | Replace the storage-fault retry with an atomic remap in `xmem`; keep the retry until then | Memory & storage | M3 |
| 6 | Capture the unexplained status-1 exit with the run report's exit record | Tooling | M3 |
| 7 | Run the M3 gate: ten runs, five minutes each | Driver | M3 exit |
| 8 | D3DMetal capability checks, one synthetic test each | Shaders | M4 back-end gate |
| 9 | Vendor the upstream translator with its provenance entries; amend ADR 0008 | Shaders | M4 |
| 10 | Translate and draw with the clear pipeline and the display-mapping compute shader | Shaders, Graphics device | M4 |
| 11 | Find what the build waits for after sign-in (thread sample first, call-site analysis if needed) | Runtime | M4, M5 |
| 12 | Agree the reference images for the first screens | Driver | M4 reference gate |

Items 1–6 can run in parallel across lanes. Items 8 and 9 start as soon as someone in the Shaders lane is free; they do not wait for M3.

## Rule changes this needs

These are proposals for maintainers. Until they are accepted, AGENTS.md stands as written.

| Where | Change |
| --- | --- |
| AGENTS.md §0 | Task selection for M3 onward: the ladder issue's open blockers come before backlog issues. |
| AGENTS.md §2 | Add lanes beside tracks: a lane fix may touch another track's directory with that track's reviewer. |
| AGENTS.md §5 | "No silent fallbacks" also covers returning success for an unimplemented call. Independent re-derivation becomes the deep-review list above; other changes need one cross-lane review. |
| AGENTS.md §6 | Name the source ranks; allow call-site analysis tools explicitly under the existing conditions. |
| AGENTS.md §7 | Add the one-working-day merge rule; cap stacks at two. |
| AGENTS.md §8 | Add the ten-run target-build check for changes that claim a ladder effect; keep the existing commands. |
| AGENTS.md §9 | One bottle per session; check free disk space before runs. |
| `docs/roadmap.md` | Replaced by the game ladder (same pull request). |
