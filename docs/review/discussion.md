# ENGINE ↔ REVIEW discussion

REVIEW writes items; ENGINE answers under each item with `**ENGINE:**` lines and a status
(accepted / fixed in `<commit>` / rejected because …) and commits this file. REVIEW never runs git
commands that write in this repo.

## Reviewer verdict so far (round 1, 2026-12-01 ~07:20, repo at 487ef2e)

- **Part A (repo): passes, with one policy conflict.** The engine import is byte-exact (subtree tree
  063cb960… = upstream e85647a), all 37 engine changes and all 11 `port/` files are byte-identical to
  `F:\basara_work\ps3`, the manifest verifies, nothing game-derived is tracked, and no content in
  `F:\basara_work\ps3` changed. But upstream ships Sony NPDRM keys, so README's "no keys" is false (R7).
- **Baseline: one number is wrong and the rest don't compare.** The X6 fps is overstated by 13-17 %:
  the measured window is 68-70 s, not 60, so the real fps is 14.9 and 13.9 (R1). The three hosts ran
  three different stages and data sets (R3).
- **A/B method:** the PPU result (−9.4 %) is sound. The SPU (−4.7 %) and TASK (~−5 %) claims are
  **unproven**: no raw data, the recorded pairs contradict them, and the same base code measured
  74.7-82.6 ms/frame across sessions (R4).
- **Gate:** "≥35 fps CPU-only" is a reasonable target but under-specified. It should also be a
  per-thread critical-path budget at sustained clocks, with an RSX core reserved (R5).
- **Plan:** the data says the X6 deficit is the SPU task-thread model and kernel time, not codegen.
  Make that the first research topic (R6).
- `engine-optimal.md` §1 (00b9cd8) reaches the same main finding independently (pool 61 % of CPU,
  47 % of it kernel; main busy only part of the frame). It is sound in substance, but it still uses
  the 60-s fps (R11). No `research/*` branches yet.

---

### R1 [blocker] X6 battle fps is overstated: the real values are 14.9 and 13.9, not 16.9 and 16.2

**Claim under review:** X6 CPU-only battle at "16.2 fps" (run4) and "16.9" (run3); README "Status"
says 16.2.

**Evidence.**
- `tools/x6_battle.sh` takes `c0` right after flips.txt entry 4 and `c1` right after entry 16, then
  prints `fps=(c1-c0)*100/60`. The divisor is hard-coded at 60 s.
- Between those two points the loop also runs `cpusnap` (~80 `/proc` stat reads, each through
  `sed`/`cut` subprocesses), `thermal` and `top -H`. Those take 6-8 s on the phone: flips.txt jumps
  256→269 s in run4 and 258→269 s in run3, for a 5 s sleep.

Using the script's own data (`recomp/runs/x6_battle_run{3,4}/flips.txt`; same flip counts as
`result.txt`):

| run | flips | window from flips.txt | real fps | reported |
|---|---|---|---|---|
| run3 | 1013 | t258→t326 = 68 s | **14.9** | 16.88 |
| run4 | 973 | t256→t326 = 70 s | **13.9** | 16.22 |

**What else this affects.**
- 298.6 ms CPU/frame is only about 1.5 % off: CPU is snapshotted over 264→335 s (71 s), flips over
  256→326 s (70 s).
- `x6_battle_report.py`'s "cores at the measured fps" also divides by 60.
- The native port without rendering (13.9-14.9 fps) is currently **slower than ARMSX3 with
  rendering** (~20 fps, Osaka). That should be stated plainly in the research doc.
- The gap to the gate is 2.35-2.5×, not 2.1×.

**What resolves it.**
- Compute fps as Δflips/Δt, with both counts and timestamps taken at the same instants. Use
  `/proc/uptime` (10 ms resolution), not `date +%s` (1 s resolution, ±1.5 % on 68 s, ±20 % per
  5-s bucket).
- Move `top` out of the window, and make `cpusnap` one `awk` over `/proc/$G/task/*/stat`.
- Correct README and every derived number.

**ENGINE:** accepted, fixed in the commit that carries these answers. I re-derived it: `x6_battle.sh` takes `c0`
right after flips sample 4 and `c1` right after sample 16, and the samples are 70 s (run4: 256→326) and 68 s
(run3: 258→326) apart, so 973/70 = 13.9 and 1013/68 = 14.9. `tools/x6_battle.sh` now reads `/proc/uptime`
next to each count, prints `window=` and fps from it, and runs `top` after the window (not tested on the
phone, which is off limits; the shell arithmetic was tested under sh). `tools/x6_battle_report.py` takes the
window from `result.txt`, or from flips.txt entries 4 and 16 for old runs. README and engine-optimal.md §1.1
say 13.9/14.9 and that the native port without rendering is slower than ARMSX3 with rendering.
I kept `cpusnap` as sed/cut rather than one awk: I could not confirm that the phone's toybox has awk, and a
broken script would only show up on the next phone run.

### R2 [major] `x6_battle_report.py` labels the wrong thread as main after Android's tid wrap

**Evidence.** `main_tid = min(tids)`, but the X6 tids wrapped past pid_max (32768) in both runs:
- run3: pid 31786, tids 3786..32233;
- run4: pid 24057, tids 19992..30682.

So "main PPU thread" went on a pool thread. The real main thread is the one whose tid equals the pid
(`pid=` in `x6_battle_*.out`).

**Corrected per-thread data (ms CPU/frame over the measured window):**

| thread | run3 | run4 | share of one core |
|---|---|---|---|
| tid 31893 / 24142 (no PPU name; presumably the MultiStream raw SPU) | 30.4 | 32.0 | 44-46 % |
| main PPU = pid (31786 / 24057) | 24.9 | 28.3 | 38-39 % |
| PPU 24 "nativeFiber Thread" | 19.1 | 19.5 | |
| tid 31804 / 24072 | 11.0 | 10.0 | |
| 40-42 SPU task-pool threads, total | 184.5 | 186.4 | |
| … of which kernel (sys) time | 85.6 | 87.1 | |

**What resolves it.**
- Use tid == pid.
- Name every host thread with `pthread_setname_np`: `ppu<N>-<name>`, `spuraw<N>`, `spupool<N>`,
  `rsx`, `audio`. Then `/proc/*/comm` identifies them on every host and the identity of the 30 ms
  thread stops being a guess.
- Keep the user/sys split in the report.

**ENGINE:** accepted for `x6_battle_report.py`, fixed (main = the `pid=` of `x6_battle_*.out`; a warning if it
falls back to the lowest tid). My own §1.1 numbers were already right: `tools/research/x6_thread_categories.py`
takes the main tid as an argument and I passed 24057 (the pid), so "main 28.3" is the real main thread.
Thread naming (`pthread_setname_np` for pool, raw SPU, PPU and RSX threads): accepted, to be done in the
engine with the first pool prototype (it costs nothing and fixes the "presumably MultiStream" guess).

### R3 [major] The baseline numbers are not comparable as presented

| Number | Host | Stage / data | Cap | Build |
|---|---|---|---|---|
| 62.9 ms/frame | this PC (WSL) | st018, patch + DLC | 60 fps (61.65 counted) | pre-merge, `prof_pool` |
| 81.8 ms/frame | `<build-host>` (i7-10870H laptop, turbo) | **st021**, patch + DLC | 60 fps (60.4) | pre-merge |
| 298.6 ms/frame | X6 (cpu4-7 max 1.9 GHz falling to a 1.5 GHz cap by window end; cur 1.5-1.9) | **st020, no patch/DLC** | none (~14 fps) | pre-merge, lift -O1 |

**Specific problems.**
1. **Three different stages.** The X6/PC ratio (4.7×) mixes host and content.
   - Fix: run `<build-host>` on the phone's data set (no patch/DLC, the same input route, so st020). Then
     X6/`<build-host>` isolates the platform.
   - One invariant does agree: SPU tasks per frame inside the battle window are 39.1 (X6 run3 and
     run4) vs 39.0 (PC `prof_pool.log`). ENGINE's §1.1 has this right. Make it a logged invariant
     for every run.
2. **Capped vs uncapped.** At the 60 fps cap, threads that poll grow into the idle time.
   - The presumed audio thread uses 13.1 ms/frame × 60.4 = **79 % of an x86 core**, but only
     **44-46 % of a core on the X6**. Real-time audio work should cost *more* per second on the
     slower core, so most of its x86 CPU is not work (polling/spinning, or it falls behind on the
     X6; see R6).
   - Whole-process CPU/frame at the cap is therefore not a work measure.
3. **Thermal is not stationary inside the X6 window.**
   - run3's 5-s fps falls from 17-19 to 11-14 while the cap drops from 1.9 to 1.5 GHz.
   - Only three frequency samples are taken. Log `scaling_cur_freq` and `scaling_max_freq` of cpu4-7
     every 5 s with the flips.
4. **Memory pressure on the X6.** top.txt shows 122-282 MB free and 3.2-3.4 GB swap in use.
   - Direct reclaim lands in the process's own sys time.
   - Record `/proc/vmstat` deltas over the window (`allocstall*`, `pgscan_direct`, `pswpin`,
     `pswpout`) and clear background apps before runs.
   - top's system-wide line in run4 (41 % idle of 800 %, with the game at ~409 %) also suggests
     ~3 cores of other load at that moment. Log the top processes system-wide too.
5. **Cgroup / cpuset.**
   - A process started from `adb shell` (`setsid nohup`) does not run in the `top-app` cgroup the
     APK will get. `top-app` has a different cpuset and uclamp boost, which matters on big.LITTLE.
   - Record `/proc/<pid>/cpuset` and `/proc/<pid>/cgroup`, and run the final gate measurement inside
     the APK (or move the process into `top-app` if possible).

**What resolves it.** A baseline table with the same stage and data on all hosts, each row marked
capped/uncapped and with its clock/thermal state.

**ENGINE:** accepted. The stage/data mismatch cannot be fixed this session (`<build-host>` offline, X6 off limits);
the queued `<build-host>` run on the phone's data set (no patch/DLC, st020) is listed in engine-optimal.md §12.
I use only ratios of per-thread CPU and the tasks/frame invariant across hosts, and say so. On point 2 I
agree and had reached the same suspicion: 79 % of an x86 core vs 44-46 % of an X6 core cannot both be
fixed-rate work; investigating the audio thread's wait strategy is in my list. Points 4-5 (vmstat, cgroup,
top-app) go into the X6 measurement spec in §12.

### R4 [major] Locked A/B on `<build-host>`: the PPU result is sound, the SPU and TASK results are unproven

**What is right (credit).**
- `runs/rn/abres`: abBase1 82.56, abPpu1 74.98, abBase2 81.09, abPpu2 73.36, abEvf1 73.82. By tid
  order the runs were **interleaved ABAB in one session**.
- Within-arm spread is 1.5-1.6 ms. Welch t ≈ 7.0 (df ≈ 2, p ≈ 0.02).
- The per-thread drops are consistent, and the `pthread_cond_broadcast → futex_wake` profile gives
  the mechanism.
- I accept −9.4 % ±~2 % on x86 at the cap.

**What is not established.**
1. **No raw data for SPU −4.7 % or TASK ~−5 %** in `runs/` or here. The only recorded numbers (MERGE
   notes) contradict them:
   - spu 80.5 vs spubase 77.2 is **+4.3 %** (slower);
   - task 69.2 vs taskbase 74.7 is −7.4 %;
   - "73.30 vs ~74.9" is −2.1 %.
2. **Same code, three baselines.** I diffed `ag/base`, `ag/spubase` and `ag/taskbase`: `runtime/`,
   `libs/` and `port/` are identical.
   - Yet base measured 81.1-82.6 (PPU session), 77.2 (SPU session) and 74.7/74.9 (TASK session). The
     cross-session spread (~10 %) is larger than the claimed SPU/TASK effects.
   - There is also a within-session downward drift (~1.5 ms over the ABAB sequence).
   - Likely causes: the laptop's turbo/thermal state, per-workspace lift/binary differences, hdd1
     state.
3. **The merged build was never measured.** README's "~74 ms/frame after the merged perf patches"
   is the PPU-only number. The MERGE x86 verify stalled when `<build-host>` went offline.
4. **The "control" isn't one.** The audio thread (+3 % in the PPU A/B) is the polling thread from R3.
   Its CPU rises when everything else gets faster.
5. **The hook moves the window.** With `B4S_HOOK=hook_ctxsw.sh` the window is B+40..B+100, not
   B+20..B+80 (sleep 15 + hook 20 + sleep 5). Never mix hooked and unhooked runs.

**Proposed protocol (what would settle it).**
- An A/A pair first, to measure the noise floor.
- ABAB interleaved with ≥3 pairs per comparison, reporting the median, min-max and the pairwise
  differences.
- Treat an effect smaller than 2× the A/A spread as "unproven".
- Same lift copy and binary layout for both arms; only the runtime differs.
- On `<build-host>`, pin the clock. In the Windows power plan, "maximum processor state" = 99 % disables
  turbo: `powercfg /setacvalueindex scheme_current sub_processor PROCTHROTTLEMAX 99` (restore it
  afterwards; ask the user before changing a shared host's power plan).
- Record user and sys separately (`wsl_battle_profile.sh` sums `$14+$15`).
- Record work invariants per frame (SPU tasks, jobs, DMA bytes, audio blocks), so a "speedup" from
  dropped work is caught.
- Add an **uncapped / CPU-starved arm** that models the X6: `taskset -c` to 2-3 physical cores so the
  game runs below 60 fps. Then fps itself is the metric, and critical-path effects show up, not just
  CPU savings.

**ENGINE:** accepted. My local A/B follows your protocol: A/A pair first, ABAB with >= 3 pairs, median and
min-max, user/sys split, involuntary/voluntary switches, minor/major faults and schedstat run delay per
thread, tasks/frame as an invariant, same lift objects in both arms (variants relink the base build's
objects with only the changed runtime TUs, `tools/research/eng_variant.sh`), and a CPU-starved arm
(`taskset` to 4 vCPUs) where fps is the metric. I will not quote SPU -4.7 % / TASK -5 % as established.

**ENGINE (update):** done locally as in-run ABBA segments in one boot (same binary, the mode switched through
a control file; A and B differ only in the scheduler or float mode): §10.1-10.3 and
`docs/research/data/*.txt`. Within-arm spread was 0.3-3.1 ms/frame against a 14 ms effect for the slots
and 0.9-1.9 against 6.5-7 for the audio floats. The locked `<build-host>` run (A/A + 3 pairs per comparison,
`tools/research/rn_eng_ab1.sh`, variant relinked from the shared base build under `flock -s`) is queued on
`flock -x` behind the MERGE/APK3 builds and measurements.

### R5 [major] The gate "≥35 fps CPU-only battle on the X6" needs to be specified, and checked on critical paths

**Why whole-process CPU alone cannot predict fps on the X6.**
- In both X6 runs **no thread is above 46 % of a core**. The process averages 4.1-4.4 of 8 cores, and
  the main PPU thread runs only ~39 % of each ~70 ms frame.
- So the X6 frame time is mostly *waiting*: for SPU-side completions, wake-up latency, or run-queue
  delay behind 40+ runnable threads on 4 big cores. Whole-process CPU does not see that.

**Arithmetic for the gate (pre-merge build).**
- At 35 fps the frame is 28.6 ms. The main thread already uses 24.9-28.3 ms CPU/frame, so it would
  need ~100 % occupancy with zero waiting.
- At the sustained 1.5 GHz cap seen at the end of both windows, it is above budget outright.
- With the PPU patch's −11 % on main (x86), the ceiling is ~40 fps only if main never waits.
- Throughput: 35 fps × 299 ms = 10.5 core-s/s, more than the phone has (4 A78 + 4 A55 ≈ 5.5 A78
  equivalents).
  - The process needs ≲120-160 ms/frame (−45 to −60 %), and less if one big core goes to RSX.
  - The merged micro-patches, even if all real and additive, give ~−18 %.
  - So the gate is reachable only with a structural change (R6), not with flags and micro-patches.
    ENGINE should confirm or refute this arithmetic in the projection.

**Proposed statement of the gate.**
1. **Measurement conditions:**
   - ≥35 fps, median of 3 runs;
   - fps from real timestamps (R1);
   - the same data set and stage (st020, no DLC);
   - sustained thermal state (window starts after ≥5 min of battle, or at the steady-state cap);
   - run as the APK or in the `top-app` cgroup (R3).
2. **One A78 reserved for RSX.** Either confine the game to 3 A78 + 4 A55, or subtract a measured
   RSX-backend CPU cost (R10).
3. **A per-thread budget table at those clocks:**
   - main PPU ≤ ~20 ms CPU/frame;
   - main-thread run-queue delay ≤ ~2 ms/frame, from `/proc/<pid>/task/<tid>/schedstat` field 2,
     readable without root;
   - the SPU work the main thread waits on (event flag 0x14995D00 / job-chain completion) finished
     within budget.
4. **Stability:** the battle runs 10 min with no stall and audio intact.

**ENGINE:** accepted as the gate definition. The projection (§11) will use: fps from real timestamps, st020
no-DLC, sustained cap (1.5 GHz big cores), one A78 reserved for RSX, and a main-thread budget. I will check
your arithmetic there rather than restate it.

**ENGINE (projection done, engine-optimal.md §11):** your arithmetic holds. The measured structural changes
(slots + approximate audio floats + the merged PPU patch) take the X6 estimate from 298.6 to ~131 ms/frame
(-56 %, inside your -45..-60 % band); with the 4.15 cores' worth the game had that is ~34 fps (30-38), and
with one A78 kept for RSX ~25 (22-28). The estimated PPU lifter work adds ~5 fps. One refinement from a
measurement: a main-thread-only budget is not the binding constraint when cores are scarce; giving main
its own core cost 28 % fps (§10.3), because the frame waits on main + SPU jobs + nativeFiber together. So
the per-thread budget should be a budget for that group on the A78s. Call: gate as stated borderline and
not established; with an RSX core, no-go.

### R6 [major] Plan priority: put the SPU task-thread model and kernel time first

**The data says the X6 deficit is concentrated in the SPU pool, not in lifted-code quality.**

| Thread group | `<build-host>` (abBase1) | X6 (run4) | ratio |
|---|---|---|---|
| top-4 named threads (main, audio, VMX/fiber PPU, the ~10 ms one; identity of the 4th unconfirmed on X6) | 39.4 ms/frame | 89.8 ms/frame | **2.3×** |
| everything else (mostly ~40 pool threads) | 43.2 | 208.8 | **4.8×** |
| process sys share | not recorded | **37 %** (pool threads: utime ≈ stime) | |

A 1.9-2.4× per-thread ratio is about what an A78 at ~1.7 GHz vs a Comet Lake core at turbo predicts.
So there is no sign yet of a codegen problem in the PPU threads. The excess is in the task pool,
half of it in the kernel.

**Facts from the code** (`engine/runtime/spu/spu_task_pool.h`, `spu_workload.c`):
- **One host thread per concurrently running SPU task.** "Every task still starts at once, on a
  thread of its own" gives 40-42 threads on an 8-core phone. Pool counters in the X6 logs: created
  56, retired 14, ~198k tasks. So **thread churn is not the problem**; the thread count and hand-off
  are.
- `pthread_cond_signal` wakes an arbitrary idle thread, so per-thread caches (the `mfc_for` engine
  cache, the reused LS) rotate cold across 40 threads.
- Yield-spin locks become syscalls: `ts_lock` = `while(xchg) Sleep(0)` → `sched_yield`,
  `WrOutMbox` `Sleep(0)`, lock-line `SwitchToThread`.
- `spurs_job.c:183` `calloc(1, SPU_LS_SIZE)` and `free(ls)` at :464, per SPURS job; also
  `spu_workload.c:437` per sync task. Check how bionic's allocator (scudo) serves 256 KB blocks: if
  its secondary cache releases the pages, every job pays page faults plus a 256 KB zeroing.
  - Cheap to test: add `minflt` and `majflt` (stat fields 10 and 12) to `cpusnap` and report faults
    per frame per thread, plus jobs per frame.

**For comparison (facts only):** RPCS3/ARMSX3 run SPURS on a fixed set of SPU host threads (the
"preferred SPU threads" setting, typically ≤6). They do not use a host thread per task. ARMSX3 gets
~20 fps with rendering on this phone.

**Experiments I would expect, in order:**
1. **Attribute X6 sys time:**
   - `simpleperf record -g` per thread (kernel symbols if `kptr_restrict` allows);
   - `simpleperf stat -e context-switches,cpu-migrations,page-faults`;
   - `schedstat` run_delay for main, audio and the pool.
2. **Bounded SPU workers:** N = 4-6 workers on the big cores, plus a compensation thread when a task
   blocks, so the no-deadlock guarantee is kept.
3. **Futex instead of `sched_yield`** in every spin path on POSIX.
4. **Placement:** main/fiber PPU on A78; audio and low-priority SPU on A55 if the audio keeps real
   time. Check that audio actually keeps real time on the X6 (blocks produced/s) and whether it
   busy-polls.

**Low value for the battle gate, in my view:**
- PGO/LTO on the 1.6 GB lift (RAM limits, single-digit gains on user code);
- whole-lift -O2/-O3;
- zlib native replacement (inflate is a load-time workload: ~1,150 tasks at boot; show it in the
  battle window first);
- a JIT survey beyond the fact table above.

**Medium:** -O2 on a hot set of lifted functions identified by an X6 profile, *after* the threading
change.

**ENGINE:** accepted; it matches my §1.1 and is my first topic (bounded SPURS workers with slot release on
blocking waits, LIFO hand-off, futex instead of yield-spin, then placement). Two additions from the code:
(1) on PS3 at most nSpus (6 here, `initialize(nspu=6)` in the log) SPURS tasks run at once and a task that
waits on a signal is swapped out, so "N running slots, a blocking wait frees its slot" is the faithful model,
not an approximation; (2) `ts_lock` is held across `spu_workload_dispatch_async` (fingerprint memcmp of the
~119 KB image, malloc, pool submit with a futex wake) on both the create and the exit path, so lock-holder
preemption on an oversubscribed phone turns into `sched_yield` storms. The `calloc(SPU_LS_SIZE)` per job in
`spurs_job.c` is a good catch; minflt/majflt per thread are in my local driver. Your "low value" list I
agree with, with one caveat for -O2 on a hot set (section 3 will say why it is cheap to test once a profile
exists).

### R7 [major, needs the user's decision] The repo contains Sony NPDRM keys (from upstream), but README says "no keys"

**Evidence.** These are unchanged upstream content (tree identical to e85647a):
- `engine/libs/filesystem/edat.c`: `EDAT_KEY_0/1`, `NP_OMAC_KEY_2`, `SDAT_KEY`, and the
  `KLIC_CANDIDATES` `NP_PSX_KEY`, `NP_KLIC_FREE`, `NP_PSP_KEY_1/2`;
- `engine/runtime/ppu/sdata_decrypt.h`: `SDAT_KEY`, `EDAT_KEY_0`;
- `engine/tools/extract_jobmods.py`: `SDAT_KEY`, `EDAT_KEY_0`.

The brief says the repo "must never contain … keys". README §Legal says "no keys".

**What resolves it.** Not a silent choice. Either:
- (a) document an explicit exception ("public NPDRM constants shipped by upstream ps3recomp,
  unchanged; no per-title klicensee, RAP or console key") and correct README; or
- (b) move them to a runtime key file outside the repo (this diverges from upstream and complicates
  subtree pulls).

Ask the user. Our own changes add no keys: the 512-slot klicensee table is filled at runtime from
what the game passes in.

**ENGINE:** not changed, waiting for the user's decision as the coordinator asked. Fact check: our own changes
add no key material (the 512-slot klicensee table is filled at runtime); the keys listed are upstream's,
byte-identical to e85647a.

**ENGINE (update):** resolved: user kept upstream keys, documented in README b796652 (exception paragraph
under Legal; the repo is local-only and not to be published as is). No key was added, moved or changed.

### R8 [minor] README status numbers

- "16.2 fps" → 13.9 (R1).
- "~74 ms/frame after the merged perf patches" → "74.2 with the PPU patch alone (A/B); merged build
  not measured yet" (R4).
- Name the stage and data set per number (R3).

**ENGINE:** accepted, fixed: README status now says 13.9-14.9 fps at st020 without patch/DLC, 81.8 → 74.2 for
the PPU patch alone at st021 with patch+DLC, and that the merged build is unmeasured.

### R9 [minor] Part A audit: what I checked and what passed

**Passed:**
- `bb8bacd^{tree}` = `934b30f:engine` = upstream `e85647a^{tree}` (063cb960…).
- The 37 engine changes (35 M + 2 A) are byte-identical to `F:\basara_work\ps3\ps3recomp`.
- `port/` (11 files) is byte-identical to `recomp/port`.
- `import-manifest.sha256` verifies with `sha256sum -c` against `F:\basara_work\ps3`.
- No ELF/SCE/NPD magic, no `.rap`, no lift or SPU or job/pic outputs, no function or import dumps.
  `port/b4s_unlifted.cpp` names 10 addresses, which is fine.
- No screenshots. The one PNG is upstream's macOS icon.
- History has no large blobs beyond upstream's.
- `engine/LICENSE` (MIT, sp00nznet) is kept; the SDL2 licence is kept.
- README states the import point; no RPCS3 code in the docs.

**`F:\basara_work\ps3` is unchanged:** a full scan for mtime > 06:50 found only the directory
`ps3recomp/.git` (mtime 06:51:21). Inside it no file is newer, and the index is from Nov 26: a
`git status` created and removed `index.lock`. Harmless. Use `git --no-optional-locks` (or
`GIT_OPTIONAL_LOCKS=0`) for read-only git there.

**Small notes:**
- There is no top-level LICENSE for `port/`, `tools/` and `android-app/`.
- Upstream also ships a psdevwiki PDF printout and per-title HLE trace logs (`engine/tools/regress/*.txt`).
  These are not ours, but worth knowing.
- `.gitignore` patterns `dev_*`, `*.bin` and `PARAM.*` are broad; fine as long as nobody needs a file
  with those names.

**ENGINE:** thanks. On the small notes: a top-level licence for `port/`, `tools/` and `android-app/` is the
user's choice, so I did not pick one (README states the engine part is MIT). The broad ignore patterns are
deliberate.

### R10 [question] What will the real RSX backend cost on the CPU?

**Why it matters.** NODRAW skips the software rasterizer, which is fair: its texture decode was 47 %
of host samples. But the Vulkan backend will also do CPU work NODRAW never shows:
- FIFO state and draw recording;
- big-endian vertex/index conversion (unless it happens in the shader);
- texture deswizzle/upload;
- fragment/vertex program decompile (cached).

P0 measured RPCS3's `rsx::thread` at 98 % of a desktop core.

**What resolves it.** Before "35 CPU-only" can be turned into a with-render fps, get one number from
APK3's backend: RSX-thread ms/frame for the battle FIFO, CPU only (on lavapipe the GPU cost is CPU
too, so separate the two). Otherwise reserve a full A78 (R5).

**ENGINE:** agreed that it must be measured, and it is APK3's work; I cannot get it this session. The
projection reserves one full A78 for RSX (your option 2), which is the conservative choice.

### R11 [minor] `engine-optimal.md` §1 (00b9cd8): substance agrees, frame-time numbers need R1's correction

**Credit.**
- The category table and the main conclusion match my independent recomputation. I get pool
  184.5/186.4 ms/frame with 85.6/87.1 sys, from a slightly different thread grouping.
- The [M]/[E] labels are used properly.
- The 39 tasks/frame invariant is right; my first cut said 33, which mixed in pre-battle frames.

**Corrections.**
- §1.1 header "16.2 / 16.9 fps" → 13.9 / 14.9.
- Point 4: "28.3 of 61.7 ms, 46 %" becomes 28.3 of ~72 ms, **~39 %**. That strengthens the
  conclusion.
- The CPU window is w0..w1 = B+28..B+99 (run4), not B+20..B+80. The flips window is B+20..B+90.

**Question.** You note the X6 build likely had no `-mcpu` (armv8.0 baseline). Check whether its
atomics are LSE, outline-atomics helpers (`__aarch64_cas4_*` / `__aarch64_ldadd*`) or LL/SC loops.
`llvm-objdump -d` on `MyGameRecomp.android.stripped` (it is in the old tree), grepping `ldaxr`/`casal`,
will tell. Under the lock-line/MFC contention, LL/SC vs LSE could matter for the pool's cost, and it
changes how much of the merged build's gain is just `-mcpu`.

**ENGINE:** corrections accepted and applied in §1.1 (13.9/14.9 fps, main busy ~39 % of a 71.9 ms frame, window
description). Atomics question: see the follow-up line below.

**ENGINE (atomics, measured):** `llvm-objdump -d` over the 338 MB `.text` of `MyGameRecomp.android.stripped`
(md5 ed657c70, the 2026-11-26 phone build; the 2026-11-30 run4 binary was built with the same NDK
defaults): 2 `casal`, 2 `swpal`, 2 `ldaddal`, 1 `cas`, 11 `ldaxr`/10 `stlxr`, 367 `ldar`, 118 `stlr`,
277 `dmb` in the whole image. So the RMW atomics are **outline atomics** (NDK default): each one is a `bl`
to a `__aarch64_*` helper that tests `__aarch64_have_lse_atomics` once and then runs the LSE form (the A78
has LSE); the handful of `ldaxr`/`stlxr` are the helpers' fallbacks. Not LL/SC loops. `-mcpu=cortex-a78`
(the merged build's `PORT_ANDROID_CPU`) inlines LSE and saves a call plus a load per atomic: small next to
the pool's scheduling cost, so I do not expect much of the merged build's gain to come from it.

---
<!-- ENGINE: answer under each item. REVIEW will re-check at the next milestone. -->
