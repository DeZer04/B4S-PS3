# The optimal PS3 engine for the Poco X6: research notes

Agent ENGINE, started 2026-12-01. Written continuously; sections marked *(open)* are not done yet.
Question: what design and changes give the fastest PS3 execution on Android arm64 (Poco X6,
Snapdragon 7s Gen 2: 4x Cortex-A78 @ 2.4 GHz + 4x A55, Adreno 710), how much each is worth, and
whether **>= 35 fps CPU-only battle on the X6** is reachable.

Labels used below: **[M]** measured (with the source), **[E]** estimated (with the reasoning).

## Summary (2026-12-01, after review round 4)

(Section numbers 7 and 8 are not used; the order below is the reading order.)

- **Where the X6 time goes** (§1): the SPURS task pool is **61 %** of the CPU in battle (182 of 298.6 ms
  per frame), **47 % of it kernel time**, from ~41 host threads each running about one of the ~39 job-runner
  tasks per frame. Per thread the X6 is 2.3-3.2x slower than x86 for busy threads but 4.4x for the pool.
  The real X6 fps of the 2026-11-30 runs is **13.9-14.9**, not 16.2-16.9 (REVIEW R1).
- **Lifted code** (§2): guest state lives in memory, flags are computed eagerly, a VMX `vmaddfp` is ~35
  NEON instructions, an exact SPU float op 45-86. -O2 changes little (§3); the lifter is the lever.
- **Prototypes, measured on this PC with in-run ABBA segments, x86, pre-merge base** (§10):
  - `research/spu-slots` (6 run slots, like 6 SPUs; v2 with an adaptive stall valve and unit tests):
    **-19 to -21 % process CPU, -41 % pool CPU, involuntary switches 700-1200 → 0 with idle cores**;
    **no fps effect when starved to 2 vCPUs** (-0.3 ± 0.4 fps with a time term; round 1's +2.6 % was
    drift); **+8 % fps (t 5.2) on the locked `<build-host>` run, which was main-thread-bound with idle hardware
    threads: the slots cut main's own CPU by 9 %** (§10.6). Its X6 effect cannot be measured on a PC.
  - `research/spu-xfloat` (approximate floats on the audio programs; v2 is NaN/Inf-free by construction
    and has a shadow mode): **the audio thread -42 % (hardened; -55 % unhardened), process -8 to -12 %**,
    the audio output unchanged by every numeric check (blocks/s, non-finite, clipping, RMS, peak).
  - `research/audio-stats`: **the game's audio is real-time work: with idle cores it fills all 187.5
    blocks/s, on 2 vCPUs only 68-77 % of them.** On the X6 it needs ~1.8-2.3 A78-s/s exact, ~1.05-1.3 with
    approximate floats [E]; run4's 0.445 s/s implies most audio blocks were dropped there.
  - A dedicated core for main on 2 vCPUs: -28 % fps (don't starve the other frame-critical threads).
- **Projection** (§11, round 3): the measured package gives **~12-35 fps CPU-only on all cores, ~8-27 with
  one A78 kept for RSX**; the spread is the unknown X6 slots effect and the audio's real-time load
  (1.07-1.31 A78-s/s with hardened approximate floats).
- **Merged-tree smoke on `<build-host>`** (§10.7, round 4): no wedge or resync in 18 segments, including six on 2
  threads (the R21 rerun with `GCM_PARK_GRACE_MS=5000`); slots vs pool +6.8 fps and −30 % process CPU on 16
  threads, +4.9 fps on 2. **The exact-mode audio filled only 61-83 % of its blocks even with idle cores;
  approximate floats 98-99 %** (at −3 fps, the cost of the audio work that exact mode skipped). The audio is one
  serial chain, so on the X6 it must fit in one core.
- **Call:** the ≥ 35 fps CPU-only gate is **unlikely**; with a core for the renderer it is a **no-go** on
  current evidence. The X6 session (§12: `tools/x6_abhost.sh` + `x6_abrun.sh`; ready, not run yet) decides the
  slots step and the audio load. Decision rule: cpu0-6, median of ≥ 3 sustained runs with audio in real time:
  ≥ 30 go, 24-30 prototype the lifter work and require ≥ +15 % on the X6, < 24 stop (§11).

## 0. Hosts and what could be measured

- `<build-host>` (the locked A/B host) was **offline** all session (ssh timeout at 2026-12-01 morning).
- This PC: WSL `Ubuntu-24.04` (i5-13400, 6P+4E, 16 vCPU, 7.8 GB), shared with other sessions, so no
  locked measurements here; A/B runs here are interleaved and repeated, and reported with their spread.
  WSL itself restarted under other sessions twice during the morning (`Wsl/Service/E_UNEXPECTED`).
- The X6 is off limits; all X6 numbers are from the 2026-11-30 runs in `recomp/runs/x6_battle_run{3,4}`
  of the old tree (a build from before the merged perf patches, lift at -O1, most likely without
  `-mcpu`: `PORT_ANDROID_CPU` arrived with the merge).

## 1. Where the time goes

### 1.1 X6, battle st020, CPU only (run4: 13.9 fps; run3: 14.9 fps) [M]

Correction (REVIEW R1): `x6_battle.sh` divided the flips by a fixed 60 s, but its own snapshots made the
window 70 s (run4) and 68 s (run3), so the 2026-11-30 figures 16.2/16.9 fps are really **13.9/14.9 fps**.
The script now measures the window with `/proc/uptime`. The CPU ms/frame figures stay within ~1.5 %
(CPU and flips are taken over nearly the same ~70 s). Without rendering, the native port is therefore
**slower than ARMSX3 with rendering** on the same phone (~20 fps, Osaka).

Per-thread `utime`/`stime` deltas over the measured window (flips B+20..B+90, CPU snapshots a few seconds
later at each end), divided by the flips in it
(`tools/research/x6_thread_categories.py recomp/runs/x6_battle_run4 24057`):

| Category | threads | user ms/frame | sys ms/frame | total | share |
|---|---|---|---|---|---|
| SPURS task pool (job runner tasks) | 41 | 95.6 | 86.4 | **182.1** | 61 % |
| MultiStream audio (raw SPU thread, lifted SPU + flash plug-ins) | 1 | 31.5 | 0.5 | 32.0 | 11 % |
| main PPU thread (game update, task dispatch) | 1 | 23.1 | 5.1 | 28.3 | 9.5 % |
| PPU "nativeFiber Thread" (VMX math) | 1 | 16.3 | 3.3 | 19.5 | 6.5 % |
| runtime thread tid+15 (not a PPU thread; the GCM/RSX FIFO walker, see 1.3) | 1 | 9.0 | 0.9 | 10.0 | 3.3 % |
| other PPU threads (sSound::UpdateThread 4.3, DecodeThread 2.9, snddrv_ms 2.6, ...) | 21 | ~9 | ~5 | ~14 | 4.7 % |
| other host threads | 14 | 1.8 | 8.2 | 10.0 | 3.3 % |
| **process** | | **187.0** | **111.6** | **298.6** | |

Run3 (14.9 fps) has the same shape: pool 180.1 (95.1 user + 85.1 sys), audio 30.4, main 24.9, nativeFiber 19.1.

Facts that follow from it:

1. **The SPURS task pool is 61 % of the CPU and 47 % of it is kernel time.** The battle starts
   **~39 job-runner tasks per frame** on both hosts [M: `task pool: tasks=` lines per `SetPrepareFlip`
   in the battle part of `prof_pool.log` (PC, 60 fps): 37-39; `x6_battle_run{3,4}/run.log`: 38-41], so
   the count is per frame, not per second (no physics sub-stepping at low fps): CPU per frame is comparable
   across hosts.
2. On the X6 one task costs **~4.7 ms of CPU** (182 / 39), on `<build-host>` ~1.1 ms and on this PC ~0.8 ms
   (below). The X6/`<build-host>` ratio is **4.4x for pool threads but only 1.9x for the main thread** and
   2.3-2.4x for the audio and VMX threads, which run continuously.
3. The pool rotates every task through ~41 threads (a `pthread_cond_signal` wakes the longest waiter), so
   each thread runs about one task per frame. **[E]** On a big.LITTLE phone this is the worst case for
   the scheduler: every pool thread looks small to PELT/EAS utilisation tracking, so the tasks land on the
   A55s and on cold caches, and each hand-off is a futex wake plus a migration. That is consistent with the
   4.4x ratio (an A55 is ~2-3x slower than an A78 at equal clock) and with the 86 ms/frame of sys time.
   Not proven: there is no per-thread core residency data from the X6 run (queued, section 12).
4. The main thread is busy only **~39 %** of the frame on the X6 (28.3 of 71.9 ms) against ~89 % on `<build-host>`
   at the 60 fps cap (14.8 of 16.7 ms). On the X6 it spends ~44 ms per frame waiting, mostly on the job
   runner tasks (the game creates ~39 tasks and joins them ~100 times a frame; comment in
   `engine/runtime/spu/spu_workload.c` at `spu_taskset_exit_wake`). **So on the X6 the frame is bound by
   the SPU task latency/throughput, not by PPU code.** At 35 fps (28.6 ms/frame) the main thread's own
   CPU (28.3 ms pre-merge, ~25 ms with the merged PPU patch [E: -11.4 % measured on `<build-host>`]) would also be
   at the limit, so both must drop.
5. top during the X6 window [M: `x6_battle_run4/top.txt`]: 424 % user, 283 % sys, 45 % irq, 41 % idle of
   800 % (system-wide, so ~3 cores of it may be other load, REVIEW R3); 3.4 GB swap in use; big cores capped at 1.5-1.9 GHz (`thermal.txt`), cpu0 (A55) at 1.8 GHz.

### 1.2 PC, battle (`<build-host>` st021, locked; this PC st018) [M]

From `recomp/runs/rn/abres` (PPU agent report) and `recomp/runs/prof_pool.*`:

| Thread | `<build-host>` base (abBase avg) | `<build-host>` merged PPU patch (abPpu avg) | this PC, 2026-11-26 "pool" build |
|---|---|---|---|
| process | 81.8 | 74.2 | 62.9 |
| main PPU | 14.76 | 13.08 | 10.84 |
| MultiStream audio SPU | 13.14 | 13.55 | 10.62 |
| nativeFiber (VMX) | 8.30 | 7.14 | 6.07 |
| next runtime thread | 2.98 | 2.51 | 2.00 |
| SPURS pool, ~40 threads | ~41 (1.0-1.03 each) | ~35 (0.88 each) | ~32 (0.28 each, ~100 threads) |

Profile shape on `<build-host>` (perf -g on the whole process, `HARNESS_READY.txt`): kernel 31 % of samples:
`__schedule` 13.6 % (10.2 % reached through `sched_yield` from a frame-pointer-less caller),
`_raw_spin_unlock_irqrestore` 5.5 % (futex wakes from `spu_workload_dispatch_async`), syscall entry 4 %,
`do_sched_yield` 3 %; libc 8.4 % (memmove 4.1 %, memset 1 %). Lifted SPU code of the job runner
(`spu_76bc0d5c...`) and the MultiStream DSP (`spu_3cf4c9b0...`, `mstreami3dl2_*`, `flashatrac_*`)
dominate user time; `vmx_vmaddfp` is the top PPU symbol (it is an out-of-line call per VMX op).

### 1.3 Categories, as far as the data allows

| Category | Where it shows | Size |
|---|---|---|
| SPU task hand-off, scheduling, kernel | pool threads' sys time, `__schedule`/futex/`sched_yield` | X6: ~86 ms sys + an unknown part of the 96 ms user [M]; PC: ~30 % of samples [M] |
| lifted SPU code (job runner jobs) | pool user time | X6: <= 96 ms/frame [M upper bound] |
| lifted SPU code (MultiStream audio DSP) | audio thread | X6 32 ms, PC 13 ms [M] |
| lifted PPU code | main + nativeFiber + other PPU threads | X6 ~55 ms user [M]; VMX helpers are ~18 % of the VMX thread and ~6 % of main on x86 [M, DWARF] |
| HLE runtime (SPURS, syscalls) | main thread sys time, fingerprint/dispatch | X6 main sys 5.1 ms [M]; fingerprint 3.4 % of main on PC before the fix [M] |
| guest memory access, byteswap | inside lifted code | not separable from the profiles; see section 2 |
| indirect-call dispatch | `ps3_indirect_call_impl` | 1.1 % of main on PC [M] |
| fiber switches | nativeFiber thread | small on PC (no fiber symbol in the top 40) [M] |

Per-thread split of the `<build-host>` perf samples (`ppuperf_ppu0.txt`, top 40 symbols per thread, % of all
process samples) [M]: the **nativeFiber (VMX) thread: VMX helpers 8.8 % vs lifted PPU code 7.8 %** — the
out-of-line VMX helpers are more than half of what is visible on that thread; main: lifted PPU 8.4 %, VMX
helpers 2.7 %, runtime 2.9 %; the audio thread: lifted SPU 27.2 %, runtime 2.1 %. The busy non-PPU runtime
thread (`<build-host>` tid+5, X6 tid+15) is the **GCM/RSX FIFO walker**: `gcm_rsx_process_fifo_unlocked`,
`rsx_process_method`, `rsx_process_vp_run`/`rsx_vp_const_word` (the game's per-draw uploads of
vertex-program microcode and constants into the RSX state, which any backend needs) and memmove. So it is
FIFO decoding, not an artifact of the null backend; a real backend adds its own work on top (REVIEW R10).

### 1.4 This PC, fresh baseline (2026-12-01, old 2026-11-26 build, st018, full 16 vCPUs) [M]

`tools/research/eng_battle.sh base_all_1 ~/eng/bin/base -` (window 60.7 s by `/proc/uptime`):
59.3 fps (vsync cap), **64.5 ms CPU/frame (56.4 user + 8.1 sys)**, 39.2 tasks/frame.

| Category | n | user | sys | total | vol cs/frame | **invol cs/frame** | run-queue wait ms/frame |
|---|---|---|---|---|---|---|---|
| SPURS pool | 40 | 28.6 | 4.8 | 33.4 | 155 | **890** | 9.9 |
| main PPU | 1 | 9.5 | 1.5 | 11.0 | 37 | 1.0 | 0.04 |
| unnamed host thread (MultiStream raw SPU, by elimination) | 1 | 10.8 | 0.1 | 10.9 | 4 | 0.2 | 0.04 |
| ppu24 nativeFiber Thread | 1 | 5.6 | 0.5 | 6.1 | 57 | 0.0 | 0.08 |

Two facts the older data did not show:
- **890 involuntary context switches per frame in the pool** (22 per thread per frame) with 16 vCPUs for
  ~4 busy threads. On Linux a `sched_yield` that switches counts as involuntary, so this is the yield-spin
  paths (`Sleep(0)`/`SwitchToThread` → `sched_yield`: `ts_lock`, the DMA repeat-poll back-off in
  `spu_dma.h`, `WrOutMbox`), not preemption by load.
- The MultiStream thread sleeps only ~4 times per frame and runs ~11 ms/frame of user time at the cap,
  i.e. ~65 % of a core: it polls rather than blocks (consistent with REVIEW R3.2).

## 2. Lifted code quality (static analysis, NDK clang 19, `-mcpu=cortex-a78`) [M: instruction counts]

Method: a hot function with its chunk's preamble, compiled alone to arm64 assembly
(`F:\basara_work\eng_scratch\asm`, not in the repo: it is lifted game code).

**Guest state lives in `ppu_context` memory.** Every GPR/FPR/VR/CR/XER/LR access is a load or store on
`ctx`. Each guest memory access has an inline fast path plus a call to a slow path (`vm_read32` etc.),
and each call makes `ctx` escape, so the compiler must keep guest registers in memory around it.
- `func_00EC0FD4` (a main-thread integer function, ~400 PPC instructions): 5,686 arm64 instructions
  at -O1, 212 `bl` (almost all memory slow paths), 1,352 loads, 505 stores of which 444 go to `ctx`.
  -O2 gives 5,345: **-O2 cannot fix this**, the state is in memory by construction.
- Per call, `PPU_MM_SNAP` loads ~10 globals through the GOT (`ppu_vm_size`, `vm_base`, `vm_inline_ok`,
  `ppu_hle_inject_base`, `g_barrier_sync_watch`, ...) and spills callee-saved guest registers
  (`_cs_21.._cs_31` copies): ~40 instructions of entry overhead for every lifted function.
- Every guest store tests `g_barrier_sync_watch | g_null_sweep_hi` (two loads) and the SPU reservation
  bitmap (`g_spu_coh_bits`, a load and a bit test) besides the span check and the byte swap.

**Flags are computed eagerly.** `addc`/`addic` (the game's compiler uses them for plain address
arithmetic) update `XER.CA` in memory every time; every `cmp`/`cmpw` writes a 4-bit `CR` field in memory
and also reads `XER.SO`. `func_00EC0FD4` has 124 `ctx->xer =` and 48 `ctx->cr =` updates in ~400
instructions; almost none are read (CA is volatile across calls in the PPC64 ABI; the branch that follows
a compare reads one bit).

**VMX is lowered one op at a time, through big-endian lanes.** In the VMX thread's hottest function
`func_00ABCFB0` (1,048 instructions at -O1), one `vmaddfp` is ~35 NEON instructions instead of one
`fmla`: `rev32` of each input (VRs are stored in guest byte order), a sign-preserving denormal flush of
each input and of the result (the PPU's NJ mode), a NaN-to-default (`0x7FC00000`) fix-up, `rev32` back and
a store. Unaligned vector loads (`lvlx`/`lvrx`-style) are 16-iteration byte loops with a branch per byte
(~100 dynamic instructions each). Two facts make most of this avoidable on arm64:
- `FPCR.FZ=1` flushes denormal inputs and results to sign-preserving zero, which is what NJ mode does,
  and `FPCR.DN=1` makes every NaN result `0x7FC00000`, which is what the current code forces. With both
  set around VMX float ops, `vmaddfp` is one `fmla`. Caveat: FPCR applies to scalar FP too, so it has
  to be set only around VMX blocks (or the scalar FPU's denormal/NaN behaviour must be shown not to
  matter); `MSR FPCR` costs some cycles, so per block, not per op.
- Keeping VRs in host lane order in `ctx` removes the `rev32` pairs; the byte reversal moves into
  `lvx`/`stvx` (one `rev64`+`ext` or a `tbl`), and `vperm`/`lvsl`/`vsldoi` need an index transform.
  This is how XenonRecomp (PPC64/VMX128 static recompiler, Xbox 360) represents vectors (facts in §6).

**Atomics in the X6 binary** (REVIEW R11): *(pending: `llvm-objdump` count over the 338 MB `.text`)*.

Cost/benefit of the codegen options is in the candidate table (§9). In short: the per-op VMX lowering and
the eager flags are cheap lifter changes with a large local effect; registers in locals is the big one but
needs a spill/reload discipline around every call and slow path (XenonRecomp does it as opt-in flags).

## 3. Compile strategy

- **-O1 vs -O2 on lifted PPU code: small.** Static arm64 counts (NDK clang 19, `-mcpu=cortex-a78`):
  `func_00EC0FD4` 5,686 → 5,345 instructions (-6 %), `func_00E51D4C` 10,090 → 10,034 (-0.5 %),
  `func_00ABCFB0` 1,048 → 1,398 (+33 %, unrolled byte loops). With guest state in `ctx` memory and a
  slow-path call per memory access the optimiser has little to work with; I expect <= 5 % on the PPU
  threads from -O2 [E]. Not worth the 4-5 GB/chunk NDK compiles for the whole lift.
- **A hot set at -O2/-O3 is cheap if wanted later:** compile the ~50 hottest functions (from a profile)
  into one extra TU with their chunk's preamble, and weaken those symbols in the -O1 chunk objects
  (`llvm-objcopy --weaken-symbol`), so the linker takes the optimised copies. No chunk recompile, a few
  hundred MB of RAM. The same TU can carry PGO (`-fprofile-use`) for just those functions.
- **PGO / LTO on the whole lift: not affordable** (a lift chunk needs ~3.4 GB in clang already; LTO would
  need the whole 1.6 GB of C in one link). ThinLTO might fit on `<build-host>`'s 24 GB but buys cross-chunk
  inlining of tiny guest leaf functions at best; the codegen problems in section 2 are not inlining
  problems.
- **`-mcpu=cortex-a78`** (in the merged build): inlines LSE atomics instead of outline-atomic calls
  (REVIEW R11 answer), allows `ldapr`/dot-product; small for this workload [E].
- **The lifter changes are the compile strategy that matters**: CR/XER/CTR as locals with dead-flag
  elimination, callee-saved and non-argument GPRs as locals (XenonRecomp's opt-in flags), the VMX
  lowering of section 2, and a cheaper `PPU_MM_SNAP` (one pointer to a struct of the memory-model
  globals instead of ~10 GOT loads per call). Each needs a re-lift and a full rebuild (`<build-host>`).

## 4. SPU side

- **What runs in battle** [M, logs]: ~39 SPURS tasks per frame, all of them the MT Framework job runner
  (`spu_execute2_task`, image `spu_76bc0d5c...`, taskset 0x14989C80), plus job-chain jobs (physics) and the
  MultiStream audio programs on a raw SPU thread (`spu_3cf4c9b0...` DSP, `mstreami3dl2`, `flashatrac`).
  Every task dispatched in a verbose battle log (`recomp/runs/prof_join3.log`, 1,491 dispatches over 36
  frames) is that one job-runner image; the embedded zlib SPU programs are not dispatched as tasks in
  battle. What the runner's jobs do (physics, animation, possibly inflate jobs) is not visible at this
  level. A native inflate (host zlib/libdeflate) is therefore a loading-time candidate, not a battle one,
  unless a profile shows inflate inside the runner.
- **Scheduling/HLE overhead** is the big item and is addressed by the slots (§10.1).
- **SPU float exactness.** The lifter emits one helper per SPU float op. The exact helpers reproduce the
  SPU's truncation rounding and extended range: compiled alone for arm64 (NDK clang 19 -O2, `-mcpu=cortex-a78`)
  `spu_fa` is 50 instructions, `spu_fm` 45, `spu_fma` 86 (a double-precision Fast2Sum per half; these counts
  include the out-of-line fix-up call for lanes outside the fast path), against 1 instruction for the host op. The hottest
  MultiStream function (`..._spu_func_00005088`, an FFT butterfly) is 16 fa/fs + 6 fm + 6 fma/fms per
  iteration. `SPU_FLOAT_RZ` (host FPCR round-toward-zero) was the existing fast mode and breaks this game.
  `research/spu-xfloat` adds an approximate mode (host round-to-nearest, SPU zero rules only), RPCS3's
  default trade, opt-in per lifted program: measured on the audio programs in §10.2.
- **Lifted SPU code keeps registers in `ctx->gpr[]` too.** Every `spu_ls_write128` is a byte store into
  `ctx->ls`, which may alias `ctx->gpr` (char aliasing), so register values are reloaded after each LS
  store. Registers as locals (as for the PPU) would let a loop like the FFT above stay in NEON registers.
- **Channels/DMA**: `mfc_do_transfer`, `spu_wrch`, `mfc_submit`, `mfc_for` are 0.3-2.5 % each of the
  process on x86 after the merged fast paths; not a priority.
- **Native replacements**: the MultiStream DSP (I3DL2 reverb, mixing, ATRAC decode in `flashatrac`) is a
  well-defined workload that could be replaced by host code, but it needs its exact algorithm; approximate
  floats get most of the speed at a fraction of the cost. Physics jobs: no; game logic depends on them.

## 5. Threading on 4 big + 4 little cores

- **Thread count**: the pool runs one host thread per running task (40-45 in battle). Bounded slots
  (6, like the PS3's SPUs) remove the yield storms and scheduler churn (§10.1). On the X6 the pool threads'
  kernel time is 86 ms/frame (47 % of their CPU); the slots should remove most of it [E: not measurable
  without the phone; the PC shows the mechanism, not the X6 magnitude].
- **Placement**: the slot workers take an affinity list (`PS3RECOMP_SPU_TASK_CPUS`); on the X6 the A78s
  are cpu4-7 (`scaling_max_freq` 2.4 GHz in `thermal.txt`), the A55s cpu0-3. Proposal to measure: main
  PPU, nativeFiber and the slots on cpu4-7, the MultiStream raw SPU and the minor PPU threads on cpu0-3
  (audio is real-time-bound, not frame-bound). With RSX later, one A78 for it.
- **Spin vs futex**: slot workers spin 50 us before sleeping on their own condvar; `ts_lock`,
  `WrOutMbox` and the DMA repeat-poll still use `sched_yield` spins (`Sleep(0)`/`SwitchToThread`) and should
  become futex waits or bounded spins; with the slots the measured involuntary switches are already ~0 on
  16 vCPUs.
- **Sleep granularity**: `Sleep(1)` in the DMA poll back-off and `usleep(1000)` loops in cellSpurs cost a
  full millisecond plus timer slack (50 us default on Android); on the frame's critical path that is 3.5 %
  of a 28.6 ms frame per occurrence.
- **Barriers**: required on ARM (the X6 FIFO stress test: 189,914 stale reads per 2M rounds without them,
  0 with). The current placement (release before the label/put publish, acquire after reading put) is
  already the minimal one for that protocol; no cheaper placement found.

## 6. How other designs handle these costs (facts only; no code taken)

**RPCS3 / ARMSX3** (GPL; read for facts only; ARMSX3 is the RPCS3-derived Android build on this phone):
- SPURS is not HLE'd per task: RPCS3 runs the SPURS kernel itself on its SPU threads, so the host runs at
  most one thread per SPU of the SPURS instance ("Max SPURS Threads", default 6). A task that waits is
  switched out by the SPURS kernel on its SPU, not parked on a host thread of its own.
- Its accuracy defaults trade exactness for speed (`rpcs3/Emu/system_config.h`, master, read 2026-12-01):
  "SPU XFloat Accuracy" = approximate; "PPU Accurate Non-Java Mode" = false; "PPU Accurate Vector NaN
  Values" = false ("PPU Vector NaN Handling" = true); "PPU Set Saturation Bit" = false; "PPU Set FPCC Bits"
  = false; "Use Accurate DFMA" = true; "SPU loop detection" = false; "SPU Block Size" = safe;
  "Preferred SPU Threads" = 0. ARMSX3 reaches ~20 fps with rendering in this game on the X6 with these
  kinds of settings (§1.1), which is a working existence proof that approximate SPU floats and non-exact
  VMX NJ/NaN handling are acceptable for this title on this phone.
- PPU and SPU code are JIT-compiled by LLVM per function/block with guest registers in LLVM values inside
  a function, so the host register allocator keeps them in registers between guest calls.

**XenonRecomp** (hedge-dev, MIT; static recompiler for Xbox 360 PPC64 + VMX128, the closest relative of
ps3recomp's PPU side; README read 2026-12-01):
- Optional "optimizations" turn CTR, XER, the reservation, CR, non-argument and non-volatile registers into
  C locals "as they never leave the function scope", valid when the game does not violate the ABI; "the
  local variable optimization particularly introduces the most improvements" and cut Unleashed Recompiled's
  executable by ~20 MB. `skip_lr` drops the link register when the game does not use exceptions. The README
  recommends enabling them only after a recompilation runs correctly.
- Vector registers are kept with the whole 16-byte vector reversed ("instead of swapping individual 32-bit
  elements, the recompiler chooses to reverse the entire 16-byte vector"), so VMX ops map to host SIMD ops;
  ARM64 builds use SIMD Everywhere. It notes that VMX always flushes denormals.

**What fits ps3recomp** (a static recompiler with an exact-semantics bias):
1. A SPURS-like bounded task scheduler (prototyped, §10): the RPCS3 fact that only ~6 SPU host threads
   exist is the model.
2. XenonRecomp's register-as-local options map directly onto `ppu_lifter.py`'s per-function output: the
   function already copies callee-saved GPRs into `_cs_N` locals; CR/XER/CTR as locals plus dead-flag
   elimination are the cheapest part, non-volatile GPRs as locals the biggest.
3. Approximate SPU xfloat (host round-to-nearest with FZ, range fix-ups only) as an opt-in mode, as
   RPCS3's default. Note: the existing `SPU_FLOAT_RZ` FPCR mode breaks this game (memory note 2026-11-30),
   so any approximate mode needs its own correctness run before it counts.
4. Whole-vector-reversed VR storage + FPCR FZ/DN around VMX blocks for the PPU's VMX code.

## 9. Candidates, ranked by expected X6 effect

Gains are for the X6 battle (CPU only) relative to the pre-merge run4 profile (298.6 ms CPU/frame, 13.9
fps). **[M]** = measured here (on x86, this PC); **[E]** = estimated (reasoning in the section named).

| # | Candidate | Expected X6 gain | Cost | Risk | Evidence |
|---|---|---|---|---|---|
| 1 | **SPURS run slots** (bounded workers, LIFO hand-off, affinity, adaptive valve), `research/spu-slots` | **unknown on the X6**: pool 182 → 33 if the X6 excess (86 ms sys) goes, → ~142 if only the PC-starved effect applies | low (done, unit-tested) | medium: a polling waiter waits up to the valve (4x the mean task time); X6 tuning (N, CPUs) open | [M] PC idle cores: -19 to -21 % process CPU; PC starved: no CPU or fps change; [E] X6 (§11) |
| 2 | **PPU VMX lowering**: whole-vector-reversed VRs, FPCR FZ/DN around VMX blocks, NEON for lvlx/lvrx/vperm | nativeFiber thread -30 to -45 %, main -5 % (~8-10 ms/frame) | medium (lifter + `ppu_vmx.h`, re-lift) | medium (NJ/NaN semantics; RPCS3 defaults are approximate too) | [M] ~35 NEON instructions per `vmaddfp` now; VMX helpers > half the VMX thread's visible samples on x86; [E] gain |
| 3 | **PPU flags and registers as locals** (CR/XER/CTR + dead-flag elimination first, then callee-saved/non-argument GPRs) | main and other PPU threads -10 to -25 % (~5-10 ms/frame) | medium (flags) to high (GPRs: spill/reload around every call and slow path) | medium (ABI assumptions, as XenonRecomp warns) | [M] 124 XER and 48 CR memory updates in a 400-instruction function; [E] gain |
| 4 | **Approximate SPU xfloat** for the MultiStream audio programs (`research/spu-xfloat` v2, NaN/Inf-free) | audio real-time load 1.8-2.3 → 1.05-1.3 A78-s/s [E] | low (done, unit-tested) | low for audio: output unchanged on blocks/s, non-finite, clipping, RMS, peak; RPCS3 defaults to approximate | [M] PC: audio thread -42 %, process -8 % |
| 5 | Thread placement on the X6 (main, nativeFiber, slots on cpu4-7; audio and minor threads on cpu0-3) | unknown, possibly large: the pool's 4.4x X6/PC ratio vs 2.3x for pinned-busy threads suggests A55 placement | low | low | [E]; needs the phone |
| 6 | Cheaper `PPU_MM_SNAP` and store checks (one pointer to a struct of memory-model globals; fold the two watch words into one) | PPU -3 to -8 % | low-medium (lifter header) | low | [M] ~10 GOT loads per lifted call, 3 extra loads per store; [E] gain |
| 7 | futex waits instead of `sched_yield` spins (`ts_lock`, `WrOutMbox`, DMA repeat-poll back-off) | small once the slots are in (their yields already vanished) | low | low | [M] invol. switches 0 with slots |
| 8 | SPU registers as locals in the SPU lifter | SPU code -10 to -30 % | high | medium | [E] (LS stores alias `ctx->gpr`) |
| 9 | Approximate xfloat for the job runner/physics | unknown | low (a define per TU) | **high** (`SPU_FLOAT_RZ` broke the game; physics feeds game state) | not tested |
| 10 | Hot-set TU at -O2/-O3 (+PGO) via weakened symbols | <= 5 % PPU | low-medium | low | [M] static counts; [E] gain |
| 11 | **Cheaper audio DSP** (native I3DL2/mixing in host C, or the SPU lifter improvements on these programs) | the audio is ~1 A78 of fixed real-time load on the X6 even with approximate floats; 2x cheaper ≈ +3-5 fps | high | medium | [M] audio is real time (§10.4); [E] gain. Moved up by round 2 |
| 12 | Whole-lift -O2/-O3, LTO | <= 5 %, not affordable (RAM) | high | - | rejected |
| 13 | Native zlib inflate | 0 in battle (loading only) | low | low | [M] no zlib task in the battle log |
| 14 | A JIT (LLVM, RPCS3-style) | - | very high | - | out of scope for a static recompiler; its techniques are in #1-#3 |

## 10. Prototype A/B results (this PC, WSL, interleaved in one run)

Method: `tools/research/eng_abrun.sh` boots once into battle (st018) and then measures alternating 25-s
segments, switching the scheduler at run time through a control file (ABBA order, 4 s settle before each
segment). Base binary = the 2026-11-26 local build; variants relink its objects with only the changed
runtime TUs (`eng_variant.sh`), so the lift is byte-identical in both arms. Numbers per frame; vsync cap
60 fps. Raw data: `F:\basara_work\eng_runs\<tag>` (not in the repo: run logs).

**Scope (REVIEW R12):** every result here is x86, on the **pre-merge** base (the merged TASK patch rewrote
the same dispatch code; the slots' delta on the merged tree is unmeasured), and `taskset` inside the WSL VM
is not physical pinning (vCPUs float over the hybrid i5-13400's P and E cores and are shared with other
sessions). One-boot ABBA cancels linear drift, not random interference or warm-up: the first segments of
`ab_slots_1`/`ab_sx_1`/`ab_place_1` started at B+20 (later runs at B+60). **Large effects (CPU -20 %,
the audio thread -55 %, switches → 0) are established; the <= 5 % fps effects are not** (see each item).

### 10.1 `research/spu-slots`: N run slots instead of a thread per task (`ab_slots_1`) [M]

| segment | host CPUs | scheduler | fps | process CPU | sys | SPU pool | pool invol. switches | pool run-queue wait | main |
|---|---|---|---|---|---|---|---|---|---|
| 1 | 16 vCPU | pool | 59.7 | 69.5 | 9.7 | 37.0 | 1203 | 9.8 | 11.70 |
| 2 | 16 vCPU | 6 slots | 60.0 | 53.7 | 4.0 | 20.5 | 0 | 0.0 | 10.77 |
| 3 | 16 vCPU | 6 slots | 60.0 | 54.0 | 4.0 | 20.6 | 0 | 0.0 | 10.80 |
| 4 | 16 vCPU | pool | 59.5 | 66.4 | 8.4 | 33.4 | 684 | 9.1 | 11.27 |
| 5 | 4 vCPU (0,2,4,6), still at the cap | pool | 59.9 | 43.9 | 2.6 | 15.2 | 103 | 85.4 | 9.28 |
| 6 | 4 vCPU | 6 slots | 58.4 | 43.9 | 2.3 | 14.9 | 62 | 25.3 | 9.41 |
| 7 | 4 vCPU | 6 slots | 60.0 | 44.0 | 2.1 | 11.7 | 40 | 22.4 | 9.50 |
| 8 | 4 vCPU | pool | 59.7 | 43.7 | 2.3 | 15.1 | 92 | 84.8 | 9.21 |

SPU tasks per frame stayed at 38-39.4 in every segment (the work is the same).

- **With idle cores (16 vCPU): -21 % process CPU (68.0 → 53.9 ms/frame, medians of the ABBA pairs; -19 %
  if the warm-up segment 1 is dropped), -41 % SPU pool CPU, -55 % sys, involuntary switches 700-1200 → 0,
  main thread -6 %.** The difference
  between the pool on 16 and on 4 vCPUs (35 vs 15 ms/frame for the same tasks) is CPU that grows into idle
  cores: yield-spinning, not work.
- **4 vCPU (still at the 60 fps cap, so not core-starved): no CPU change (43.9 vs 43.9), the tasks'
  run-queue wait falls from 85 to 22-25 ms/frame** (they wait in the slot queue instead). Only the 2-vCPU
  arm (§10.2) has fps as the metric.
- So the slots remove the spin and the scheduler churn; they do not make the SPU work itself cheaper
  (~15 ms/frame of real job work on this PC).
- Scheduler counters at the end of the run (`task pool: ... slots=6 direct=43367 queued=234036
  overflow=4 blocks=0`): most tasks were taken by the worker that finished the previous one (no
  hand-off), **no job-runner task ever blocked** in a channel wait or WAIT_SIGNAL, and the stall monitor
  had to start a task past the limit only 4 times in ~4 minutes of slot segments (16 and 4 vCPU). **In
  `ab_sx_1`, whose slot segments include the 2-vCPU arm, it fired 27 times** (`overflow=27` at the end):
  the valve is time-based and fires more when tasks run longer, which is what the X6 does (REVIEW R13).
  `research/spu-slots` v2 therefore waits max(stall_ms, 4 x the mean task time) and logs the counters per
  segment (§10.4).
- Summary tables: `docs/research/data/ab_slots_1.txt`.

### 10.2 `research/spu-xfloat` on the audio programs, and the slots when core-starved (`ab_sx_1`) [M]

Same method; the variant has both changes, the MultiStream programs (`spu_3cf4c9b0...`, `flashatrac`,
`mstreami3dl2`) built with `-DSPU_XFLOAT_APPROX_SWITCH`; data: `docs/research/data/ab_sx_1.txt`.

| seg | host CPUs | scheduler | xfloat | fps | process CPU | audio thread | main | main run-queue wait | pool | pool run-queue wait |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 16 vCPU | 6 slots | exact | 59.9 | 52.7 | 11.70 | 10.55 | 0.00 | 19.9 | 0.0 |
| 2 | 16 vCPU | 6 slots | approx | 60.0 | 46.5 | 5.05 | 10.62 | 0.00 | 19.7 | 0.0 |
| 3 | 16 vCPU | 6 slots | approx | 60.0 | 47.4 | ~5.1 | 10.63 | 0.00 | 20.7 | 0.0 |
| 4 | 16 vCPU | 6 slots | exact | 60.0 | 54.6 | ~11.8 | 10.85 | 0.00 | 20.3 | 0.0 |
| 5 | **2 vCPU** (0,2) | pool | exact | **45.4** | 42.3 | 10.14 | 7.26 | **9.01** | 14.7 | 215.6 |
| 6 | 2 vCPU | 6 slots | exact | **47.3** | 40.9 | 10.94 | 7.00 | 9.69 | 10.9 | 48.8 |
| 7 | 2 vCPU | 6 slots | exact | **47.1** | 40.6 | 11.0 | 6.87 | 9.66 | 11.9 | 51.6 |
| 8 | 2 vCPU | pool | exact | **46.7** | 40.8 | 10.3 | 6.98 | 8.67 | 14.2 | 215.7 |
| 9 | 2 vCPU | 6 slots | approx | **50.4** | 36.3 | 5.71 | 7.37 | 7.37 | 12.1 | 49.4 |
| 10 | 2 vCPU | 6 slots | exact | **49.3** | 39.2 | 10.59 | 6.69 | 9.25 | 10.6 | 47.2 |

- **Approximate floats on the audio programs: the MultiStream thread -55 % (11.7-11.8 → 5.05-5.1 ms/frame),
  process -12 % (53.7 → 47.0, ABBA medians), nothing else changes** (main, pool, tasks/frame). So that
  thread does real DSP work, mostly the exact float emulation; it is not polling (it sleeps ~2-4 times a
  frame in every arm). On x86 the exact path is the SSE4.1 one; on arm64 the NEON exact helpers are
  45-86 instructions per op (§4) against ~6 for the approximate ones, so a similar or larger cut is
  expected on the X6 [E]. Audio correctness was not checked by ear (no audio device on the headless
  build); RPCS3 ships the same trade as its default.
- **When core-starved (2 vCPUs): pool 45.4/46.7, slots 47.3/47.1 (one ABBA block: pair differences
  +1.90 and +0.38 fps, t ≈ 1.5 with n = 2). Not established** (REVIEW R12): same-config 2-vCPU segments
  span 4.8-6.4 % within one run (segment 10, slots, is 49.3). `ab_v2_1` repeats it with two ABBA blocks
  and an A/A pair (§10.4). Approximate audio floats: +1.1 fps in this run's one starved pair (9 vs 10).
- **The main thread waits 7-10 ms per frame in the run queue when starved** (it runs only 7 ms/frame):
  at 47 fps (21.3 ms frame) almost half of the main thread's non-blocked time is waiting for a core
  behind the audio thread, the pool and nativeFiber.
- The main thread also burns less CPU per frame when starved (7.0 vs 10.6 ms): ~3.5 ms of its 16-vCPU
  CPU is spinning/polling that only happens when a core is free.

### 10.3 Placement: a core of its own for the main thread? (`ab_place_1`) [M]

Same sx variant (6 slots, approximate audio floats). `0/2` = the main PPU thread alone on vCPU 0, every
other thread on vCPU 2; `0,2` = all threads share both. Data: `docs/research/data/ab_place_1.txt`.

| host CPUs | placement | fps (ABBA) | main run-queue wait | pool run-queue wait | nativeFiber run-queue wait |
|---|---|---|---|---|---|
| 3 vCPU | shared 0,2,4 | 59.3, 59.8 | 2.7 | 34 | - |
| 3 vCPU | main alone on 0, rest on 2,4 | 58.6, 58.5 | 0.0 | 50-55 | - |
| 2 vCPU | shared 0,2 | **47.9, 47.3** | 6.9-7.2 | 54 | 7.6 |
| 2 vCPU | main alone on 0, rest on 2 | **34.6, 33.6** | 0.0 | 98 | 19.0 |

- **On 2 vCPUs, giving the main thread one of the two to itself costs 28 % fps**, although its run-queue
  wait drops to zero: the SPU slots, nativeFiber and the audio thread then share one core and the frame
  waits for them. What this shows is narrower than it looks (REVIEW R17): **do not starve the other
  frame-critical threads (SPU job work, nativeFiber) to give main a core.** It does not show that main
  should not have an A78 of its own on the X6, where that would leave 3 A78 + 4 A55 for the rest, not one
  core; the 3-vCPU arm is at the cap and inconclusive. The X6 test (§12) should compare main on cpu7 with
  slots and nativeFiber on cpu4-6 against all of them on cpu4-7.
- One more starved xfloat pair: exact 45.1 fps vs approximate 49.4/47.9 (+4 to +9 %). With §10.2's pair
  (+2.1 %): **the mechanism is solid (the audio thread's CPU halves), the fps magnitude when starved is
  not (+2 to +9 %, two estimates that disagree by more than either's size).**

### 10.4 Second round: slots v2, hardened approximate audio floats, audio invariants (`ab_v2_1`) [M]

Variant `v2` (pre-merge base + `research/spu-slots` v2 + `research/spu-xfloat` v2 on the MultiStream TUs +
`research/audio-stats`), 20 segments from B+60: A/A, slots ABBA and xfloat ABBA with idle cores, then two
ABBA blocks (the second BAAB) and an A/A pair on 2 vCPUs. Data: `docs/research/data/ab_v2_1.txt`.

| arm | segments | fps | process CPU | pool | audio thread | audio blocks/s with data (of 187.5) |
|---|---|---|---|---|---|---|
| 16 vCPU, pool (A/A first) | 1, 2, 4, 5 | 59.6-59.9 | 66.7, 66.0, 64.9, 66.4 | 34.2, 41.5, 32.6, 33.6 | 12.0-14.2 | 187.4 (186.7) |
| 16 vCPU, 6 slots v2 | 3, 6, 8, 9 | 58.7-60.0 | 53.4, 54.2, 53.8, 53.8 | 19.6-20.4 | 11.7-11.8 | 187.4 (183.8 in seg 3) |
| 16 vCPU, slots + approx floats | 7, 10 | 60.0 | 48.9, 49.8 | 20.2-20.7 | **6.7-6.9** | 187.4 |
| **2 vCPU, pool** | 11, 14, 16, 17, 19, 20 | 44.5-47.8 | 40.9-43.9 | 14.1-15.2 | 10.1-10.8 | **127-136** |
| **2 vCPU, 6 slots v2** | 12, 13, 15, 18 | 45.2-46.1 | 42.3-43.6 | 10.1-12.1 | 11.2-11.5 | **140-144** |

- **Slots with idle cores, reproduced:** process -19 % (66.2 → 53.8 ms/frame, medians), pool -41 %,
  sys -50 %, involuntary switches 670-1000 → 0. A/A at the start: 66.7 vs 66.0 (1 %).
- **Slots when starved: no fps effect.** A least-squares fit with a time term over the ten 2-vCPU
  segments gives **-0.30 fps (se 0.37, t -0.8)** for the slots, against a drift of +0.31 fps per segment
  (the A/A pair at the end is 47.8/47.8 vs 44.5 at the start of the arm). So the PC cannot show an fps gain
  for the slots when cores are scarce: §10.2's "+2.6 %" was drift (REVIEW R12, R15.1). What the slots do
  change when starved: the pool's run-queue wait (220 → 50 ms/frame) and the audio thread gets ~8 % more
  CPU, filling more audio blocks.
- **Approximate audio floats, hardened (NaN/Inf-free):** the audio thread -42 % (11.8 → 6.8 ms/frame; the
  unhardened v1 gave -55 %), process -8 %, and **the audio output is unchanged by every check that needs
  no ears**: 187.4 blocks/s with data, 0 non-finite and 0 clipped samples, RMS 0.0126/0.0150 against
  0.0125-0.0152 in the exact segments, peak 0.163-0.174 in both. (Shadow-mode counts: §10.5.)
- **Audio does not keep real time when cores are scarce (REVIEW R18): on 2 vCPUs only 127-144 of the
  187.5 blocks per second hold data** (the mixer clears a block after reading it, so an empty block in
  battle is one the game did not write in time), with runs of 8 empty blocks. With idle cores every
  block is filled. So the audio work is real-time work, not per-frame work, and a starved host simply
  drops part of it.
- Slot counters (v2): no task ever blocked; the valve fired 0-0.001 times per frame with idle cores and
  0.003-0.006 per frame on 2 vCPUs (29 in the whole run); the mean queue wait was 1.6 ms (idle cores) and
  5.2 ms (2 vCPU); the mean task run time 4.1 ms on 2 vCPU, so the adaptive threshold was 16 ms there.

### 10.5 Shadow mode: how exact and approximate audio floats differ in battle (`ab_sh_1`) [M]

The MultiStream TUs built with `-DSPU_XFLOAT_SHADOW` (exact results returned, both forms counted), x86;
counts from boot to the end of a 3-min battle window. Data: `docs/research/data/ab_sh_1.txt`.

| op | lanes | differ | exact result in the extended range | extended-range operand | raw approx Inf/NaN (clamped in v2) | Inf×0-shaped |
|---|---|---|---|---|---|---|
| fa | 23.7 G | 3.1 % | 0.035 % | 0.034 % | 0.035 % | 0 |
| fs | 22.3 G | 2.7 % | 0.0000 % | 0.0000 % | 0 | 0 |
| fm | 20.6 G | 5.3 % | 0.003 % | 0.005 % | 0.003 % | 1,040 |
| fma family | 38.7 G | 4.5 % | 0.006 % | 0.007 % | 0.004 % | 171,416 |

- **The audio programs do use the SPU's extended range**, rarely but steadily (~0.03 % of `fa` results,
  ~240 k lanes per 30 s across ops), plus Inf×0-shaped multiplies. Unhardened approximate floats (v1,
  §10.2) turned every one of those into Inf/NaN; **the v2 clamp is necessary, not cosmetic** (REVIEW R14).
- 3-5 % of lanes round differently (RN vs RZ, ≤ 1 ulp for fa/fs/fm; the unfused x86 fma can be far off
  under cancellation, see the unit test); the extended-range lanes differ by the clamp (exact up to
  ~6.8e38, approx 3.4e38).
- At the output level the hardened mode was indistinguishable from exact (§10.4: blocks/s, non-finite,
  clipping, RMS, peak). That and RPCS3 shipping approximate floats by default are the evidence; no
  listening test and no offline replay were done.
- Shadow mode doubles the float work, so in this run the audio thread filled only ~98 of 187.5 blocks/s even
  with idle cores: a diagnostic build, not for fps.

**Shadow v2 (`ab_sh_2`, round 3, REVIEW R22): +0/−0 and opposite signs counted apart, and where the
extended-range values come from.** Same build shape (x86, 16 vCPU, 6 slots), counters from boot to the end of
three battle segments (st018); each site is the return address of the shadow tally, named with `dladdr` (static
helpers resolved afterwards with `nm` of the same binary).
- **signed_zero (exact −0, approx +0) = 0 for every op.** opposite_sign: fm 96, fma 20,487 of 21.5 G lanes,
  i.e. x86's *unfused* fma under cancellation (same-sign `ulp_max` fma 1.02e9); the arm64 build fuses, and
  its unit test under qemu-aarch64 reports ≤ 1 ulp (reported by the test, not asserted; §10.7). Same-sign `ulp_max` of fa/fm = 2^23: one binade, the clamp of an extended-range
  value.
- Per battle segment (30 s, 59.4-59.9 fps, 38.5-39.5 tasks/frame): fa 0.013-0.027 % of lanes extended-range (94-198 k), fm 0.003 %, fma 0.005 %.

| op | extended-range results (boot → end) | where (lifted function) |
|---|---|---|
| fa | 7,504,400 (100 %) | MultiStream `spu_3cf4c9b0…_spu_func_000047F4`, 10 sites |
| fm | 362,067 | I3DL2 reverb plug-in `mstreami3dl2_spu_func_00031558`, 5 sites (361,650); flashATRAC ~80 |
| fma family | 1,454,944 (100 %) | the out-of-line `spu__sw_fma` / `spu__sw_fnms` copies: 868 k in the I3DL2 TU, 587 k in the MultiStream TU (callers not resolved) |

- **`0x47F4` is a gain ramp over a 32-sample block**: start = slope × (block index, `csflt`) + base, eight
  `fa` steps of the slope, then `selb` keeps either the new ramp or the stored gains depending on a flag
  word in LS, and eight `fm` apply the selected gains to the block in place. **96 % of its extended-range
  `fa` results already had an extended-range operand** (7.20 of 7.50 M): a ramp state beyond FLT_MAX that
  is stepped again. **None of its `fm` produced an extended-range result** (no `fm` site in the function).
  So those lanes are discarded by `selb` or multiply silence: a stale or sentinel state, not signal. [E:
  from the code shape and the counters; no value dump.] Clamping them to FLT_MAX is harmless.
- The I3DL2 reverb's 0.36 M `fm` results are the only extended values on a signal-shaped op. They do not
  reach the output: the port's mixer clamps to ±1.0 (`cellAudio.c`), and the clip counter of the audio
  statistics is 0 in battle in both modes (§10.4). Had one reached it, both modes would give the same
  full-scale sample.

### 10.6 The locked `<build-host>` run (`rn_ab1`) [M]

`<build-host>` (i7-10870H, 8C/16T, non-hybrid), under `flock -x`, the shared **pre-merge** base relinked with
slots v1 and unhardened audio xfloat v1, st021 with patch+DLC, segments from B+20 (queued before round 2).
Data: `docs/research/data/rn_ab1.txt`. During this run the host was **below the 60 fps cap even on all 16
threads** (~49 fps with the pool; earlier locked runs of the same base reached 60.4): every thread used
10-17 % more CPU per frame than in the PPU agent's locked session (main 16.4 vs 14.8 ms), so `flock -x`
kept builds out but not the laptop's thermal/turbo state; within the run it was stable (REVIEW R20).

| arm | segments | fps | process CPU | pool | audio thread |
|---|---|---|---|---|---|
| 16 threads, pool (A/A first: 49.9, 48.9) | 1, 2, 4, 6, 8 | 48.1-49.9 | 93.6-97.0 | 49.1-51.5 | 15.3-15.6 |
| 16 threads, 6 slots | 3, 5, 7 | 51.2-54.2 | 74.0-77.5 | 29.2-30.7 | 14.3-15.2 |
| 16 threads, slots, approx audio floats (v1) | 9, 11, 13 | 51.6-52.6 | 73.8-74.2 | 30.0-30.7 | 11.8-12.2 |
| 16 threads, slots, exact | 10, 12, 14 | 51.9-53.4 | 75.7-76.4 | 29.8-30.3 | 14.5-14.9 |
| 2 threads (0,2) | 15 pool, 16 slots, 17 pool | 35.1, 40.2, 23.3 | 51.0, 44.6, 65.4 | | |

- **Slots, main-thread-bound with idle hardware threads: +3.9 fps (+8 %, se 0.74, t 5.2, time term
  fitted)**, process CPU -21 %, pool -41 %, sys -37 %. The pool arm used only ~4.65 of 16 hardware
  threads and the main thread was busy 78-80 % of every frame in both arms; the frame-time effect
  (-1.50 ms) equals main's own CPU effect (-1.49 ms, **-9 % on main**). So the slots made task dispatch
  and join cheaper *on the main thread* (REVIEW R20). On today's X6 main runs only ~39 % of the frame,
  so this transfers only once the X6 is main-bound (after the pool and audio changes); §11's main
  ceiling now uses it.
- **Approximate audio floats: the audio thread -19 % only** (14.7 → 12.0 ms/frame; -42 to -55 % locally on
  st018), fps -0.1 (n.s.). The float share of the audio work depends on the scene/data (st021 with DLC
  here), so the saving is 19-55 %; §11 uses that range.
- **2 threads: the game stopped flipping** after segment 17 (pool mode at the time; the audio task kept
  running) and stayed at 0 fps for segments 18-20. **REVIEW R21 explained it: the RSX FIFO jump-park
  wedge**, not the slots. The harness ran with the default `GCM_PARK_GRACE_MS` of 50 ms, and on 2 threads
  main's run-queue wait was 15-16 ms/frame (the pool's 282), so the gap between the game's "move put" and
  "patch the park" exceeded 50 ms. One `FIFO resync`, then no flip. Since round 3 every harness exports
  `GCM_PARK_GRACE_MS=5000` and marks a segment INVALID on a resync or on 0 flips; segments 15-17 are
  unusable. The rerun on the merged tree is in §10.7.

### 10.7 Round 3 readiness: arm64 unit tests, and the merged-tree smoke on `<build-host>` (`x6smoke`) [M]

**arm64 unit tests (qemu-aarch64 on `<build-host>`, not the phone).** `tools/research/rn_arm64_tests.sh`: NDK r28c,
static bionic, `-mcpu=cortex-a78`, plus a glibc aarch64 cross build of the slots test.
- `t_slots`: poll_valve 24.3 ms, poll_chain 16.9 ms, block_frees overflow 0 (2 and 5 blocks), resize 1→4 with
  40 queued 22.0 ms, stress 20,000 tasks with max running 4 = slots 4 + overflow 0, bad 0. All passed, both libcs.
- `t_xf`: 24 M approximate results with any operands, 0 Inf/NaN (asserted). The test also *reports* the ulp
  difference from exact for ordinary operands; it does not assert it: fa/fs/fm/fma/fms/fnms max 1 ulp under
  qemu-aarch64, i.e. the arm64 build's fused fma shows none of the x86 unfused fma's cancellation (§10.5).
- qemu-user runs ARM code on the x86 host's stronger memory order, so it cannot expose a missing barrier in
  the slot hand-off. The phone runs both binaries as step 0 of the session (§12, REVIEW R28.1).

**The smoke.** `<build-host>`, `flock -x -o`, `GCM_PARK_GRACE_MS=5000`, one boot, 18 segments of 25 s
(`tools/research/rn_x6_smoke.sh`). Data: `docs/research/data/x6smoke.txt`.
- Binary: the x86 build (md5 `9853c327…`) of the same reconstructed tree and configure (`XFTUS`, exactly 3
  switched TUs) as the phone binary. That tree equals `research/x6-build` `4ddb82f` (`engine/`, `port/`) except
  for line endings (the old tree's checkout has CRLF in 1,149 files) and a `tools/__pycache__`; `diff -r
  --strip-trailing-cr` is otherwise empty (REVIEW R27).
- Scene: the route on `<build-host>`'s save reached **st016** (patch + DLC), not st021. 16 threads, and cpus 0,2 for the
  2-thread segments.

| | segments | fps | process ms/frame (schedstat) | tasks/frame | audio blocks/s with data |
|---|---|---|---|---|---|
| 16 thr, pool | 1, 2, 4, 5, 17, 18 | 48.97-53.27 | 78.7-88.6 | 38.7-40.3 | 115-124 (61-66 %) |
| 16 thr, 6 slots, exact | 3, 6, 8, 9 | 57.02-59.01 | 56.5-61.3 | 37.9-39.7 | 148-156 (79-83 %) |
| 16 thr, 6 slots, approx | 7, 10 | 54.71, 56.29 | 62.8, 59.2 | 39.8, 38.8 | 183.4, 186.2 (98-99 %) |
| 2 thr, pool | 11, 14, 15 | 39.51-41.04 | 46.7-48.5 | 39.0-39.7 | 98-105 |
| 2 thr, 6 slots | 12, 13, 16 | 42.34-46.33 | 34.3-40.9 | 37.8-39.0 | 103-113 |

- **No wedge, no crash.** 0 `FIFO resync` in the whole log, no INVALID segment, every segment flipped, including
  the six 2-thread ones at the starvation that wedged `rn_ab1` (main's run-queue wait 10.6-14.2 ms/frame, the
  pool's 264-275). That closes the R21 rerun. No fatal-signal line; the game ran until the harness stopped it.
- **Invariants.** tasks/frame 37.8-40.3. 0 non-finite and 0 clipped samples in every segment. Valve 0-0.006 per
  frame, blocking releases 0. Queue waits: mean 1.1-1.3 ms and none ≥ 8 ms on 16 threads; 3.5-3.8 ms on 2
  threads, with waits ≥ 16 ms at 0-0.054 per frame (top bucket < 64 ms).
- **Thread names** are in the snapshots: `ppu main`, `ppu <name>`, `spupool`, `spuslotN`, `rsx frame`,
  `spurs_kernel`. There is no `raw spu` thread on the merged tree: MultiStream runs as a long-lived SPURS task
  and keeps one `spupool` thread (11.5-16.6 ms/frame, against ≤ 3.3 for any other pool or slot thread).
  `x6_abreport.py` now counts that thread as audio.
- **Slots vs pool (time-term fits): 16 threads +6.78 fps (se 0.80, t 8.5), process −25.2 ms/frame (−30 %, se
  2.3, t −11.0); 2 threads +4.92 fps (se 0.66, t 7.5), process −10.0 ms/frame (se 2.1, t −4.9).** Unlike the pre-merge local starved arm (§10.4),
  the merged tree gains fps when starved too: the pool's run-queue wait is 264-275 ms/frame there, the slots'
  35-39.
- A/A spread: 51.89/48.97 at the start, 53.27/50.48 at the end (−3 fps within each pair). The pool arm is
  noisier than the slots arm.
- **CPU numbers corrected (REVIEW R34).** The harness split `/proc/*/stat` on blanks, and the new thread names
  have spaces ("ppu main", "rsx frame", "ppu nativeFiber Thread"), so every field after the name shifted: the
  first version of this section printed utime only (−22 %) and lost main's and nativeFiber's time. All CPU
  numbers here are from schedstat run time (exact totals, no user/sys split); fps, tasks/frame, the audio
  statistics and the pool/slot threads were never affected. The harnesses now parse after the last ')'.

**The audio does not keep real time in exact mode, even with idle cores** (stop-and-look, REVIEW R30.5):
- Blocks with data per second: pool 61-66 %, slots 79-83 %, approximate 98-99 %. Per second the exact
  segments sit at 126-171 with interleaved empty blocks, not in silent stretches; approximate segments are at
  187-188 most seconds. The port consumes 187.5 blocks/s and clears each one, so these are blocks the game did
  not fill in time.
- The audio thread is not saturated: 0.81-0.85 s/s exact (pool or slots), 0.67-0.69 approximate. Its CPU per
  filled block is 5.5-7.1 ms exact and 3.6-3.8 approximate; per block it is *lower* on 2 threads (4.6-5.1). So
  part of its time is waiting or spinning on a chain (the PPU producer `snddrv_ms_update_thread`, SPURS
  dispatch; the pool arm, with slower dispatch, fills fewer blocks than the slots arm). The pre-merge local
  run (`ab_v2_1`, st018) filled 187.4 with idle cores. The control below shows it is the host and the stage, not
  the merged tree.
- **Approximate floats: fps −3.01 (se 0.55, t −5.5), process +2.8 ms/frame (se 1.4, t 2.0), audio thread −14 to −18 %.** The
  sign is explained by the fill: with ~33 more blocks/s actually produced, main (+0.9-1.1 ms/frame),
  nativeFiber (+0.7-0.8), the slot threads (+0.3-0.4 each) and `snddrv_ms_update_thread` (+0.6) do the audio
  work that exact mode skipped. On `<build-host>` the frame is main-bound, so that work costs fps. This is not a
  numeric problem: 0 non-finite, 0 clip, the RMS and peak in the same range.
- **The control: it is not the merged tree** (REVIEW R33; `tools/research/rn_eng_ctl.sh`, `<build-host>` 11:57-12:23;
  data `docs/research/data/ctl_exact_audio.txt`). Two boots ran the same route from the same fresh save, and both
  reached **st019**. Exact floats only; 0 FIFO resync in either.

  | binary | pool: fps / blocks with data | 6 slots: fps / blocks with data | audio thread, ms per filled block |
  |---|---|---|---|
  | pre-merge base + slots v2 + audio-stats (`b073ae27`) | 48.6-50.8 / 52-56 % | 53.6-54.9 / 59-62 % | 6.8-8.0 (0.77-0.79 s/s) |
  | merged, x6smoke's x86 binary (`9853c327`) | 50.7-53.8 / 54-58 % | 57.0-57.5 / 63-68 % | 6.5-7.9 (0.79-0.82 s/s) |

  - Both trees fall short by the same amount at the same stage. The merged tree is slightly better (fps +2-3,
    fill +2-6 points), not worse.
  - So the exact-mode shortfall comes from the host (`<build-host>`'s per-thread speed) and the stage's audio load,
    which is heavier at st019 than at st016. It does not come from the merged tree.
  - The pre-merge local run on the i5-13400 at st018 (`ab_v2_1`) filled every block.
  - The audio thread runs at 0.77-0.82 s/s in every arm, so a serial chain (compute plus waiting on its
    producer) sets the fill, not idle cores. The slots help a little because they shorten dispatch.
- **For the X6:** the decision runs use approximate floats; an exact-mode segment in session 1 is expected to
  fill fewer blocks. If one serial chain cannot fill 187.5 blocks/s on a 16-thread x86 host in exact mode, it
  will not on the X6 either; approximate mode is the only candidate for the audio criterion there, and the
  X6 measures whether it is enough (§11).

## 11. X6 projection and the 35 fps gate (round 2: REVIEW R15, R16, R18)

**What changed since round 1.** (1) The PC cannot show the slots' X6 effect: with idle cores they remove
spin that grows into free cores, and when starved they change neither CPU nor fps (§10.4, t = -0.8); the
X6's excess (pool 182 ms/frame, 86 of it sys) is a different mechanism (A55 placement, migrations, Android
futex/yield cost, reclaim are the candidates) that only the phone can measure. (2) The audio is real-time
work (§10.4): every block filled with idle cores, 68-77 % filled when starved. Round 1 modelled it as
0.2 s/s; that was wrong.

**Inputs.** X6 run4 (pre-merge, st020, no patch/DLC, CPU only) per frame at the window clocks (big cores
1.5-1.9 GHz): pool 182.1, audio 32.0, main 28.3, nativeFiber 19.5, RSX FIFO walker 10.0, other ~24; 13.9 fps;
4.15 cores' worth of CPU for the game (run4's top snapshot showed 0.4 of 8 cores idle, run3's 2.4: whether
the A55s were saturated is not known, REVIEW R15.2). **X6/PC compute ratio** from the threads with fixed
per-frame work: main 2.6, nativeFiber 3.2 (the audio thread's 2.9 is not a compute ratio if the X6 dropped
audio blocks).

**Audio, real time (R18).** On this PC, filling all 187.5 blocks/s costs 11.8 ms/frame × 60 = **0.71 s/s
exact, 0.41 s/s with the hardened approximate floats** (st018). × 2.6-3.2 → **the X6 needs 1.8-2.3
A78-s/s exact, 1.07-1.31 approximate (v2, -42 %)** to keep real time (REVIEW R25: the -55 % of v1 and
rn_ab1's -19 % are measurements of the unhardened v1, which produced Inf/NaN). run4 gave the audio thread 0.445 s/s, so it most likely filled
only ~20-25 % of the blocks [E: no audio counter in run4; the new X6 driver records it]. This is a fixed
load of roughly one A78 even with approximate floats, independent of fps.

**x6smoke (§10.7, round 4).** On the merged tree on `<build-host>` the exact-mode audio filled only 61-83 % of the
blocks even with idle cores, approximate 98-99 %. The audio is one serial chain (one SPURS task, plus its PPU
producer), so its load is also a *per-thread* requirement: it must fit in one core, it cannot be spread. The
approximate estimate above (1.07-1.31 A78-s/s) is at or above one A78 [E], so the audio criterion of the
decision rule may fail on the X6 whatever the fps; the session measures the fill directly.

**Model.** fps = min(main ceiling, (C − R) / F) × clock factor, with C = the game's CPU capacity (core-ms/s),
R = the real-time audio load, F = frame-bound CPU per frame; validated on the starved PC (fps × CPU/frame ≈
1.92 cores in every 2-vCPU arm). Main ceiling: main 25.1 ms/frame (merged PPU patch, [E]) less the slots'
-9 % on main (§10.6) = 22.8 ms, at the PC's 89 % occupancy → ~39 fps, ~35-37 at sustained clocks. Clock factor 0.90-0.95 (the cap fell to 1.5 GHz in both
windows). C: 4150 measured (pessimistic: ~3.4 cores of other load incl. IRQ and swap) to 5000 (the APK,
less background load); one A78 for the renderer: C − 1000.

| Package (all [E] on the X6) | F (ms/frame) | R (s/s) | all cores | one A78 kept for RSX |
|---|---|---|---|---|
| merged patch only, exact audio, pool as today | 254 | 1.8-2.3 | ~7-12 | ~3-8 |
| + slots: pool 142 (only the PC-starved -22 %) | 214 | 1.8-2.3 | ~8-15 | ~5-10 |
| + slots: pool 33 (the X6 excess fully gone) | 105 | 1.8-2.3 | ~16-29 | ~7-20 |
| **measured package: + approx. audio floats**, pool 142 → 33 | 214 → 105 | 1.07-1.31 | **~12-35** | **~8-27** |
| + PPU lifter work (main -25 %, nativeFiber -40 %, other -15 %) | 196 → 90 | 1.07-1.31 | ~13-42 | ~8-31 |
| + an audio DSP 2x cheaper (native or better lifted code) | 196 → 90 | 0.4-0.95 | ~15-43 (main-capped ~45) | ~10-38 |

Bounds: low = pool 142, C = 4150, the high R, clock 0.90; high = pool 33, C = 5000, the low R, clock 0.95,
then the main ceiling (~37 now, ~45 with the lifter work). Example, the measured package, high end with a
renderer core: (4000 − 1070) / 105 × 0.95 = 26.5.

**Go/no-go (REVIEW R15 accepted, made stricter by R18).**
- **Gate as stated (≥ 35 fps CPU-only, all cores): unlikely.** The measured package's band is ~12-35 (35 only when every input is at its favourable end) and
  its top needs the X6 pool excess to vanish completely; only the PPU lifter work plus a cheaper audio DSP
  put 35 inside the band. Round 1's 30-38 was the optimistic half and left out the audio's real-time load.
- **With one A78 kept for the renderer: no-go on current evidence** (~8-27, ~10-37 only with every
  estimated change). That is below or at the PS4-base port's ~28 fps with rendering.
- **The X6 measurement decides the slots step and the audio load** (`tools/x6_abrun.sh`, §12); nothing on
  the PC can.

**Decision rule (REVIEW R16, adopted).** On the X6, merged build with slots and approximate audio floats,
**confined to cpu0-6** (3 A78 + 4 A55, one A78 left for the renderer), **median of ≥ 3 sustained 10-min
runs**, and only counting runs where the **audio keeps real time: ≥ 98 % of 187.5 blocks/s (≥ 183.7)
averaged over the sustained run, with the longest empty-block run reported** (REVIEW R23: the idle PC itself
had a 183.8 segment and occasional 6-8-block gaps, so the round-2 "≥ 185" was tighter than the reference),
and no FIFO resync:
- **≥ 30 fps → go** (lifter work, then the RSX backend);
- **24-30 → prototype the lifter work first** (VMX lowering, then flags/locals) and continue only if it
  shows **≥ +15 % on the X6**;
- **< 24 → stop the PS3 base.**
- Report all-core alongside. The GPU (Adreno 710 at 720p; ARMSX3 is ~20 fps with rendering) can cap the
  result regardless of the CPU (REVIEW R10, APK3's work).

**The audio branch (REVIEW R33, adopted).** The report prints, per segment and run, the audio thread's CPU per
filled block (audio ms/frame × fps / blocks with data per second). Real time needs **≤ ~4.3 ms per block**
(187.5 blocks/s at ≤ 80 % of one core). The audio is one serial chain, so this is a single-core limit that
more cores do not lift.
- Today's numbers (x6smoke, `<build-host>`, st016): approximate 3.6-3.8 ms per block (fills 98-99 %); exact 5.5-7.1
  (fills 61-83 %).
- **If no decision run fills ≥ 98 %, the result is a no-go for the PS3 base as it stands.** The audio DSP must
  first become about (X6 ms per block / 4.3)× cheaper: a native MultiStream DSP, or the SPU lifter keeping
  registers in locals (§9). The measured fps is then reported **only as an upper bound**, because dropped
  audio frees CPU, including main's share of the audio work (§10.7).
- Session 1 keeps its exact-mode segments. Their cost per block on the X6 calibrates the X6/PC ratio for this
  code.
- Context from APK3 (not this agent's measurement): APK 0.1.2 on the X6 at character select, with rendering,
  ran 5.3 flips/s with cpu4 at 1.19 GHz. The audio was mixed in real time with 0 underruns and ~55 % of the
  port blocks carried data. That is a menu, where silence is legitimate, so it says nothing yet about battle.

## 12. Queued measurements

**Status (2026-12-01 ~12:00, after review round 4).**

Done on `<build-host>`:
- the locked run `rn_ab1` (§10.6);
- the research changes on the merged tree (`research/x6-build`);
- the Android build;
- the arm64 unit tests under qemu-aarch64;
- the merged-tree x86 smoke `x6smoke` with the 2-thread rerun (§10.7). It ran on 2026-12-01, 11:11-11:28.
- The provenance diff (REVIEW R27). The reconstructed `~/ag/engx6/ps3recomp` and `port/` equal
  `research/x6-build` `4ddb82f` (`engine/`, `port/`) under `diff -r --strip-trailing-cr`, except for
  `ps3recomp/tools/__pycache__`. 1,149 files differ only in CRLF line endings: the old tree's checkout.
- Input tars (sha256):
  - `eng_x6src.tar` (git archive of `4ddb82f`): `849c9ffc…bd65f2`;
  - `eng_oldps3recomp.tar`: `3230b0f6…165134`;
  - `eng_x6build.tar`: `e16d2de8…c7a70f`.

Done on `<build-host>`, 2026-12-01 11:57-12:23 (REVIEW R33): the exact-audio control (`tools/research/rn_eng_ctl.sh`;
§10.7). Pre-merge and merged binaries fall short alike at the same stage (st019), so the shortfall is not the
merged tree.

Not done:
- the st020 (no patch/DLC) baseline on `<build-host>` (REVIEW R3). It is not on the readiness list, and the X6
  session measures the phone's own data set directly.

What remains is the X6 session.
- The user agreed to the session. REVIEW R35 puts it at **~2.7-3.3 h**; the coordinator tells the user.
- It starts only when the coordinator says the phone is free. APK3 has it now.
- **Nothing below has run on the phone yet.**

### The X6 session (ready, not run)

**Binary.** `F:\basara_work\eng_x6\MyGameRecomp.x6.stripped`, md5 `c18ce96d51f15be271aa9b97d0ccb5bc`, 364 MB.
Not in the repo: it is derived from the game.
- Source: built on `<build-host>` in `~/ag/engx6` with `tools/research/rn_x6_build.sh`, from the tree above.
  Reconfiguring with `4ddb82f`'s `port/` (`PORT_SPU_XFLOAT_EXPECT=3`) and rebuilding gave the same md5.
- Toolchain: NDK r28c, `-O1 -g0`, `-mcpu=cortex-a78`, android-30.
- Engine: the merged tree plus slots v2, xfloat v2, audio-stats and thread names.
- `MyGameRecomp.x6.manifest.txt` (next to the binary) holds the configure's three `xfloat` lines and the
  `llvm-nm` check. All three switched objects (MultiStream, flashATRAC, I3DL2) reference
  `g_spu_xfloat_approx`; a control object does not.
- The first build (md5 `f0aadfd1…`) lost the define (`25c5a9c`) and never left `<build-host>`.
- Also in `F:\basara_work\eng_x6`: the static arm64 unit tests `t_slots` (md5 `939de6b5…`) and `t_xf`
  (`684c1ef6…`).

**Driver.** `tools/x6_abhost.sh SERIAL gate|check|push|tests|run|clean` (Git Bash). Every adb call carries
`-s SERIAL`, and the script stops unless that device is attached. The serial is **`<phone-serial>`**; never use the
other attached phone.

**Phone rules** (the coordinator's and REVIEW R24/R28/R31):
- **The user leaves the phone awake, unlocked and on the home screen, and sets the screen timeout or
  stay-awake themselves. The agent never changes it:** no key, tap, wake, unlock or settings change, ever.
- **The phone-state gate** (`x6_abhost.sh gate`, read-only; REVIEW R31, R36) requires all of these:
  - the phone is awake (`mWakefulness=Awake`);
  - at least one real keyguard field is readable and none is true (`mKeyguardShowing`, `isKeyguardShowing`,
    `mShowingLockscreen`, `mDreamingLockscreen`), and no AOD is showing. `mAodShowing` alone does not count;
  - the focused window (`dumpsys window` `mCurrentFocus`) and the resumed activity both belong to the default
    home launcher. The focused window catches the lock screen, the notification shade and dialogs.
- **Where the gate runs.**
  - On the PC: before `push`, `tests` and `run`, on every cool-down pass, and every 30 s while a run is
    followed.
  - On the phone: `x6_abrun.sh` runs the same checks every 10 s, in the route, the warm-up and inside every
    segment. So the game also stops if adb drops or the PC sleeps.
  - When the host's follow loop runs out, it stops the game too.
- **When it fails**, or a field cannot be read, the run stops: `x6_abrun.sh` and the game, TERM then KILL.
  The coordinator then asks the user. Nothing is done to the phone to make the gate pass.
- **The phone is off limits until the coordinator says otherwise** (the user paused all phone tests on
  2026-12-01), including the read-only `gate` call. The first `gate` on the real phone, before `push`,
  must print `ok` with HyperOS's own field names. If it cannot parse them it refuses, and the field list
  is adjusted, still read-only.
- **Use only `x6_abhost.sh`.** `tools/x6_boot.sh` and `tools/x6pad.sh` (ARMSX3-era: `svc power`, `settings`,
  `input`, screencap) are never part of this session.
- The B4S, B4S-PS3 and ARMSX3 apps are not running (`pidof`, checked by `check` and before every `run`).
- MemAvailable ≥ 2 GB at the start. `x6_abrun.sh` aborts at < 500 MB or a battery above 45 °C.
- `run` waits for a cool phone: cpu4 cap ≥ 2.3 GHz, CPU zone < 45 °C, battery < 40 °C; at most 30 min.
- The same charging and screen state for every run.
- Stop at once if the user says the phone is in use.
- No screenshots.
- Afterwards, `clean` removes the binary, the tests, the script and the run outputs. `/sdcard/PS3` stays.

**0. Check, push, unit tests.**
```
cd F:/basara_work/B4S-PS3; S=<phone-serial>
bash tools/x6_abhost.sh $S gate          # read-only; must print "ok: Awake, mKeyguardShowing=false ..., focus and
                                         # front <home> = home" with HyperOS's field names before anything else
bash tools/x6_abhost.sh $S check
bash tools/x6_abhost.sh $S push          # md5 of the binary checked on the phone
bash tools/x6_abhost.sh $S tests         # t_slots, t_xf on the phone: must print "all passed"
```

**1. Session 1: in-run A/B, one boot.** About 40 min: route ~4 min, 300 s warm-up in battle, 46 segments of
30 s.
- An A/A pool pair.
- Pool vs 6 slots: 3 ABBA blocks.
- 4 vs 6 slots: 2 ABBA blocks.
- Approximate vs exact audio floats: 3 ABBA blocks.
- Confined to cpu0-6 (`7f`), slots on cpu4-6 (`:70`): one block each of pool vs slots, **4 vs 6 slots**
  (REVIEW R28.4) and approximate vs exact.
- Slot workers retire when idle, and new ones pin themselves to `PS3RECOMP_SPU_TASK_CPUS` (4-7), not to the
  segment's slot mask. So `x6_abrun.sh` re-pins them after the settle, and marks a segment INVALID if any
  `spuslot` thread is outside the slot mask at its end (REVIEW R32). A confined segment can therefore not run
  a slot worker on cpu7 unnoticed.

On all cores the slot workers run on the A78s (`SLOT_MASK=f0`).
```
SEGS="0:ff:0 0:ff:0 0:ff:0 6:ff:0 6:ff:0 0:ff:0 0:ff:0 6:ff:0 6:ff:0 0:ff:0 0:ff:0 6:ff:0 6:ff:0 0:ff:0 4:ff:0 6:ff:0 6:ff:0 4:ff:0 4:ff:0 6:ff:0 6:ff:0 4:ff:0 6:ff:1 6:ff:0 6:ff:0 6:ff:1 6:ff:1 6:ff:0 6:ff:0 6:ff:1 6:ff:1 6:ff:0 6:ff:0 6:ff:1 0:7f:0:70 6:7f:0:70 6:7f:0:70 0:7f:0:70 4:7f:0:70 6:7f:0:70 6:7f:0:70 4:7f:0:70 6:7f:1:70 6:7f:0:70 6:7f:0:70 6:7f:1:70"
PHONE_ENV="X6_BIN=/data/local/tmp/b4s/ps3/MyGameRecomp.x6 PS3RECOMP_SPU_TASK_CPUS=4-7 SLOT_MASK=f0" \
  bash tools/x6_abhost.sh $S run s1 30 "$SEGS" 300
```
- Results go to `F:/basara_work/eng_runs/x6_ab_s1`: the per-segment dumps, `x6_ab_s1.out`, thermal and
  battery dumps before and after, logcat since the start, and `report.txt`.
- Expect exact-mode segments to fill fewer audio blocks (§10.7). The report prints the audio invariant per
  CPU mask and xfloat mode.
- Pinning and bounding are confounded: slots segments pin to the A78s, the pool does not. That is the
  shipping package, which is what the go/no-go needs (REVIEW R28.5). A `:ff` slots block was left out for time.

**2. The decision runs** (§11's rule): 3 separate 10-min runs, confined to cpu0-6, with approximate floats.
- **N slots comes from session 1's confined 4-vs-6 block** (REVIEW R35). N = 4 if that block's fps fit favours
  4 with |t| ≥ 2; otherwise N = 6. Substitute N below.
- `run` cools the phone before each one.
- The result is the median fps, counting only runs with audio ≥ 98 % of 187.5 blocks/s with data and no
  resync. CHG (a moving cap) is information only in these single-config runs (REVIEW R28.3).
- Report one all-core run alongside: `6:ff:1`, `SLOT_MASK=f0`, `PS3RECOMP_SPU_TASK_CPUS=4-7`.
```
for k in 1 2 3; do
  PHONE_ENV="X6_BIN=/data/local/tmp/b4s/ps3/MyGameRecomp.x6 PS3RECOMP_SPU_TASK_CPUS=4-6 SLOT_MASK=70" \
    bash tools/x6_abhost.sh $S run d$k 600 "N:7f:1:70" 300      # N = 4 or 6, see above
done
PHONE_ENV="X6_BIN=/data/local/tmp/b4s/ps3/MyGameRecomp.x6 PS3RECOMP_SPU_TASK_CPUS=4-7 SLOT_MASK=f0" \
  bash tools/x6_abhost.sh $S run a1 600 "6:ff:1" 300
bash tools/x6_abhost.sh $S clean
```
Each run takes ~4 + 5 + 10 min plus a 10-20 min cool-down. With session 1 (~40 min plus its cool-down) that
is **~2.7-3.3 h in all** (REVIEW R35; R28.9's 2-2.5 h left out the all-core run).

**Nice to have** (REVIEW R24):
- `simpleperf record -g -t <spupool tid>` for 10 s in a pool segment, to attribute the 86 ms/frame of sys;
- main alone on cpu7 (R17), which needs a per-segment `taskset -p` on the main tid (not in the script);
- a 10-min approximate-float soak on the PC, watching the non-finite counter.

*History: before round 3, §12 listed the `<build-host>` steps and the X6 measurement list that `x6_abrun.sh` now
implements: per-thread stat, schedstat and ctxt; vmstat; per-CPU stat; the cpu4-7 clock every 5 s; the cgroup.*
