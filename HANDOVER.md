# B4S-PS3 handover

Sengoku Basara 4 Sumeragi from the PS3 disc (BLJM61248) as a static recompilation for Linux x86-64 and
Android arm64, aimed at the Poco X6 (Snapdragon 7s Gen 2: 4x Cortex-A78 + 4x A55). The PS3-base work was
frozen on 2026-12-01 and is handed over in the state described here. Active work continues on the PS4-base
port in the sibling project **B4S-Android**.

Read this with `README.md` (build, run, keys, legal), `docs/research/engine-optimal.md` (the engine research,
the projection and the X6 session plan) and `docs/review/discussion.md` (review items R1-R37). Section
numbers (§) below refer to `engine-optimal.md` unless another file is named. **[M]** = measured, **[E]** =
estimated, as in that file.

## 1. Status and decision

**The PS3 base is frozen for the Poco X6.** On current evidence it cannot reach the target of ≥ 35 fps
CPU-only in battle. With one core kept for the renderer it lands below or at the PS4-base port's ~28 fps
with rendering (§11).

| What | Number | Evidence |
|---|---|---|
| X6 battle, CPU only (no RSX drawing); old pre-merge build, st020 without patch/DLC, lift at -O1 | **13.9-14.9 fps** [M] | §1.1; review R1 |
| X6 CPU per frame (run4) | 298.6 ms; the SPURS task pool 182.1 ms (61 %), 47 % of it kernel time [M] | §1.1 |
| Projection with all measured changes (merged tree + SPU run slots + approximate audio floats) | **~12-35 fps** CPU-only on all cores; **~8-27 fps** with one A78 kept for the renderer [E] | §11 |
| Real-time load of the MultiStream audio thread on the X6 | **~1.1-2.0+ A78-seconds per second** with hardened approximate floats [E]: 1.07-1.31 on the basis of the local st018 run, roughly 1.5-2.0 on the basis of the build host's st016/st019 cost per block (after the host-speed difference); 1.8-2.3 with exact floats (st018 basis) | §11; R25, R33 |
| ARMSX3 (RPCS3 for Android) on the same phone, with rendering | ~20 fps | §1.1 |

- The ≥ 35 fps gate (CPU-only, all cores) is **unlikely**: the band reaches 35 only when every input is at
  its favourable end. With a core for the renderer it is a **no-go** on current evidence (§11 "Go/no-go").
- The audio is one serial chain (one SPURS task plus its PPU producer), so its load must fit in one core. At
  ~1.1-2.0+ A78-s/s it is above one A78, so the audio criterion may fail whatever the fps (§11, R33).
- The X6 session that would measure the slots' effect and the audio cost on the phone was **prepared but
  not run** (`tools/x6_abhost.sh`, `tools/x6_abrun.sh`, `tools/x6_abreport.py`; §12).
- The last review round (R36) asked for two phone-gate fixes. They are committed on `main` as work in
  progress and **have not been reviewed**.

## 2. What works

| What | Where | Evidence |
|---|---|---|
| PC battle on WSL x86-64 with the null RSX (`PS3_RSX_NULL_NODRAW=1`): boots, reaches battle, runs at the 60 fps vsync cap | `main`; README "Running" | README "Status" |
| The Vulkan RSX backend on lavapipe (Linux x86-64), from boot to the 3D pre-battle screen | `main` | README "Status" |
| The APK on Turnip (libadrenotools) on the X6: **0.1.2 renders the game full screen** with `B4S_DISPLAY_LINES=0` in `env.txt`. At character select it ran 5.3 flips/s with cpu4 at 1.19 GHz; the audio was mixed in real time with 0 underruns. These are single measurements [M] from the APK work's own runs, **not reviewed** | `android/x6-app` | README "Status"; §11 (APK context); branch commit messages |
| Vulkan swapchain fix: not remade on `VK_SUBOPTIMAL_KHR` alone (0.1.1 remade 1081 swapchains in 1025 flips, each with a device idle; a single unreviewed measurement [M]); every remake logs its reason | `android/x6-app` | its commit message |
| Audio statistics: the SDL device and its underruns, a 10 s summary in `game.log`; per-second PCM statistics with `PS3_AUDIO_STATS=<file>` | `android/x6-app`; `research/audio-stats` | §10.4 |
| SPURS run slots (`PS3RECOMP_SPU_TASK_SLOTS=N`): with idle PC cores −19 to −21 % process CPU, −41 % pool CPU, involuntary switches → 0; merged-tree smoke +6.78 fps (t 8.5) on 16 threads, +4.92 (t 7.5) on 2; unit tests pass on arm64 under qemu | `research/spu-slots` | §10.1, §10.4, §10.7 |
| Hardened approximate audio floats (NaN/Inf-free by construction): audio thread −42 %, output unchanged on every numeric check; 24 M arm64 results with 0 Inf/NaN | `research/spu-xfloat` | §10.4, §10.5, §10.7 |
| Merged-tree stability: 18 segments with no wedge and no FIFO resync, six of them on 2 threads | `research/x6-build` (x86 build) | §10.7 |
| X6 session tooling: a read-only phone-state gate, the in-run A/B driver, the report with time-term fits and audio invariants, offline tests | `main`: `tools/x6_ab*.{sh,py}`, `tools/research/test_x6_abhost_gate.sh`, `test_x6_abrun_dry.sh` | §12; R31-R37 |

## 3. Branch map

Every branch carries the local key file change (section 4) and the root `LICENSE`.

| Branch | What it holds | Based on / merged into | State |
|---|---|---|---|
| `main` | The merged engine (upstream ps3recomp plus our `engine:` changes, including the merged ARM, SPU, PPU and task patches), `port/`, `tools/`, the APK shell 0.1.1 in `android-app/`, `third_party/`, the research and review docs. Its last tools commit is the R36/R37 gate work and the R33 control | trunk | frozen; the R36/R37 gate commit is **WIP, unreviewed** |
| `android/apk3` | The Vulkan RSX backend on Android, the on-screen pad, libadrenotools, `PORT_ANDROID_APP`, APK 0.1.1 | merged into `main` (all of its work is in `main`) | merged |
| `android/x6-app` | APK **0.1.2** (versionCode 3) on the X6 test tree. Defaults (each switchable in `env.txt`): 6 slots on cpu4-7, approximate audio floats, audio stats. `B4S_DISPLAY_LINES`, the swapchain fix, the cellAudio logs | `main` at the APK import, with `research/x6-build` merged in; not merged into `main`. Its `tools/` are older than `main`'s | frozen |
| `android/ffmpeg` | `third_party/ffmpeg` (a script that fetches and builds FFmpeg 9.1, the LGPL text, a note) and the movie work: PAMF demux in cellDmux, ATRAC3plus in cellAdec, a TLS fix for HLE-to-guest callbacks from host threads, APK wiring | `main` at the APK import; not merged | **WIP**, unreviewed; movies not confirmed end to end on the phone |
| `research/spu-slots` | Bounded SPU task scheduler (N run slots, like N SPUs), run-time switch, v2 stall valve/monitor/unit tests, queue-wait histogram | off `main`; applied into `research/x6-build` with `tools/research/apply_spu_slots.py` | frozen research; not in `main` |
| `research/spu-xfloat` | Approximate SPU floats per lifted program (v2 NaN/Inf-free), a shadow mode, `PORT_SPU_XFLOAT_EXPECT` | off `main`; applied into `research/x6-build` with `apply_spu_xfloat.py` | frozen research; not in `main` |
| `research/audio-stats` | Per-second PCM statistics of the game's audio | off `main`; applied into `research/x6-build` | frozen research; not in `main` |
| `research/thread-names` | Host threads named on Linux/Android (`ppu main`, `spupool`, `spuslotN`, `rsx frame`, ...) | off `main`; applied into `research/x6-build` | frozen research; not in `main` |
| `research/x6-build` | The merged tree plus the four research branches: the source of the X6 test binary (§12) | off `main`; merged into `android/x6-app`. Its `tools/` are older than `main`'s: run the session from `main` | frozen |

The history was rewritten for publication: the upstream key constants are zero bytes in every commit, every
commit has one author identity, commit-message trailers were removed, and the build host's name, the WSL user
names and the phone serial are placeholders (`<build-host>`, `<builduser>`, `<wsluser>`, `<phone-serial>`) in
every commit. Every commit hash changed with it.
Hashes quoted in the docs on `main` were updated; those in older commits, on the other branches and in some
commit messages are the pre-publication ones, and `docs/commit-map.txt` on `main` maps them.

## 4. How to build and run

Nothing that runs can be built from this repository alone. You need your own copy of the game and the
firmware, and the lift generated from them.

- **Inputs:** README "What you need that is not here": the decrypted EBOOT, the disc with its SDAT files
  decrypted, `dev_flash` from firmware 4.93, optionally the v1.02 patch and DLC, then the PPU lift (67,705
  functions, 31 chunks, ~1.6 GB of C++) and the SPURS job and flash plug-in lifts.
- **Linux x86-64 (WSL Ubuntu 24.04):** README "Building → Linux x86-64". Each lift chunk needs ~2-5 GB of
  RAM in clang; size `-j` to the host.
- **Shared build host:** README "`<build-host>` (shared build/measure host)". Scripts that reach it read its
  ssh alias from `BUILD_HOST` (default `build-host`) and its WSL user from `BUILD_USER` (default
  `builduser`). One `~/ag/<name>` workspace per workstream; builds take `flock -s` on the measure lock,
  measurements `flock -x`.
- **Android arm64:** README "Android arm64": NDK r28c, `android-30`, `-DPORT_ANDROID_CPU=cortex-a78`, and
  `-g0` (with `-g` a lift chunk takes ~6 GB in clang, ~3.4 GB without). The Android lift copy needs
  `tools/patch_lift_optnone.py` and `tools/patch_lift_native.py`.
- **The APK:** `android-app/README.md` ("Building", "Installing", "On the phone"). On HyperOS install with
  `adb install --no-streaming -r`. Data goes under `/sdcard/PS3/b4s`; `env.txt` there overrides the
  environment. Build 0.1.2 from `android/x6-app`. For the movies see `third_party/ffmpeg/README.md` on
  `android/ffmpeg`.
- **Running and measuring:** README "Running" (`tools/wsl_run_port.sh`, `tools/wsl_battle_profile.sh`, the
  switches). The PC in-run A/B is `tools/research/eng_abrun.sh` with `eng_report.py --fit` (§10). Never set
  `SPU_FLOAT_RZ=1`: the game stalls before battle.
- **Not in the repository:** the X6 test binary, run logs and anything else derived from the game. The PC
  run summaries are in `docs/research/data/`.

### The key file

- No PS3 keys are in the repository. EDAT/SDAT/PKG decryption reads them from an untracked local file:
  - C: `engine/keys/ps3_keys.local.h`, included through `__has_include` by `engine/keys/ps3_keys.h`;
  - Python tools: `engine/keys/ps3_keys.local.json`, read by `engine/tools/ps3_keys.py`, which also accepts
    the `.h` (`PS3_KEYS_FILE=<path>` points it elsewhere).
- The templates `engine/keys/ps3_keys.template.h` and `ps3_keys.template.json` list the names and the format
  (16 bytes per key) with no values. `engine/keys/*.local.*` is in `.gitignore`; never commit it.
- Without the file everything builds. Decryption is off and the runtime logs it once
  (`[edat] EDAT/SDAT decryption disabled`); the game's DLC `.edat` files then stay unreadable to it.
- Remote and archived builds (`git archive`, a fresh clone) do not carry the file: copy it to the build
  host along with the sources (README "Keys").

## 5. The X6 session plan

The full plan, the exact commands and the phone rules are in §12. In short:

- **Gate first.** `tools/x6_abhost.sh SERIAL gate` is read-only and must print `ok` with HyperOS's own field
  names before anything else. It needs the phone awake, a real keyguard field readable and false (an AOD
  field alone does not count), and the focused window and the resumed activity both on the home launcher.
  It runs again before `push`, `tests` and `run`, on every cool-down pass and every 30 s while a run is
  followed; `x6_abrun.sh` repeats the checks on the phone every 10 s. A failure stops the game (TERM, then
  KILL). Nothing is ever done to the phone to make the gate pass.
- **Push and tests.** `check`, `push` (the binary's md5 is checked on the phone), then `tests`: `t_slots` and
  `t_xf` must print "all passed" on the phone, because qemu cannot show a missing barrier (§10.7).
- **Session 1, one boot, ~40 min.** Route ~4 min, 300 s warm-up, 46 segments of 30 s: an A/A pool pair;
  pool vs 6 slots (3 ABBA blocks); 4 vs 6 slots (2); approximate vs exact audio floats (3); then, confined to
  cpu0-6 with the slots on cpu4-6, one block each of pool vs slots, 4 vs 6 slots, and approximate vs exact.
  Slot workers are re-pinned after the settle, and a stray worker makes the segment INVALID (R32).
- **Decision runs.** Three separate 10-min runs confined to cpu0-6 with approximate floats. N = 4 slots if
  session 1's confined 4-vs-6 fps fit favours 4 with |t| ≥ 2, else 6. One all-core run is reported
  alongside. The phone cools before each run; about 2.7-3.3 h in all (R35). `clean` removes everything
  pushed afterwards.
- **Decision rule (§11).** The median fps of ≥ 3 sustained runs, counting only runs with audio ≥ 98 % of
  187.5 blocks/s (≥ 183.7) and no FIFO resync: **≥ 30 go**; **24-30** prototype the lifter work and continue
  only with ≥ +15 % on the X6; **< 24 stop** the PS3 base. If no run fills ≥ 98 %, the PS3 base is a no-go as
  it stands: the audio DSP must first become (X6 ms per block / 4.3)× cheaper, and the fps counts only as an
  upper bound (R33).

**Preconditions before the phone** (R36, R37 and the phone rules in §12):

1. Review the WIP commit on `main` with the R36 fixes: the gate needs a real keyguard field and
   `mCurrentFocus` on the home launcher; the same checks run inside `x6_abrun.sh`; the host stops the game
   when its follow loop runs out. The review's verdict was GO once these are in and the gate prints `ok` on
   the real phone, NO-GO without them (R37).
2. `x6_abhost.sh SERIAL gate` prints `ok` on the real phone. If it cannot parse HyperOS's fields it refuses;
   then adjust the field list, still read-only.
3. **Phone rules.** Never wake, unlock, tap, send keys to or change settings on the phone, and take no
   screenshots. The phone's owner leaves it awake, unlocked and on the home screen, sets stay-awake
   themselves and agrees to the ~3 h. Use only `x6_abhost.sh` with the serial passed explicitly; never
   `tools/x6_boot.sh` or `tools/x6pad.sh`. Stop at once if the owner says the phone is in use. The B4S,
   B4S-PS3 and ARMSX3 apps must not be running; MemAvailable ≥ 2 GB at the start.
4. Rebuild the test binary (it is not in the repository) with `tools/research/rn_x6_build.sh` from
   `research/x6-build`: NDK r28c, `-O1 -g0`, `-mcpu=cortex-a78`, android-30, `PORT_SPU_XFLOAT_EXPECT=3`. The
   manifest's `llvm-nm` check must show the three switched objects (MultiStream, flashATRAC, I3DL2)
   referencing `g_spu_xfloat_approx` (§12 "Binary").

## 6. Open problems

- **The slots' effect on the X6 is unknown.** The X6 pool spends 86 ms/frame in the kernel. The candidates
  (A55 placement, migrations, Android futex/yield cost, reclaim) can only be told apart on the phone; there
  is no per-thread core residency data (§1.1 fact 3, §9 #1, §11).
- **The audio may not keep real time on the X6 at all.** Real time on the X6 needs ≤ ~4.3 ms per block
  (≤ 80 % of one A78). Approximate floats cost 3.6-3.8 ms per block on the fast x86 build host; projected to
  the X6 that is roughly 9-12 ms per block [E], 2-3× over the limit (§11, R33).
  In RPCS3, sibling titles report audio cutting out and then stage events stopping, so audio that falls
  behind may stall the game, not only crackle [E] (B4S-Android
  `docs/research/android-heavy-games-techniques.md` §3.1, §4).
- **The phone-gate fixes are unreviewed** (the WIP commit on `main`; R36). HyperOS field names are untested.
- **Exact-mode audio falls short on the build host** (61-83 % of blocks at st016, 52-68 % at st019). The
  control shows it is the host and the stage, not the merged tree. Informative, not blocking (§10.7, R33).
- **RSX FIFO jump-park wedge.** It is worked around with `GCM_PARK_GRACE_MS=5000`. The walker should wait on
  a self-JUMP park as the RSX does; a 5 s grace can still fire under reclaim stalls on the phone (R21).
- **The APK's picture is unchecked.** 0.1.2 draws the game's 3D scenes on Turnip, but the image has not been
  compared with a reference (RPCS3 or a console capture); a capture from the 0.1.2 run looked overexposed.
- **Renderer speed.** Menus run at 5-9 fps in the APK on the X6. The backend submits and waits per draw
  unless `VK_DRAW_BATCH=1`, opens a render pass per draw and has no `VkPipelineCache`. This is from reading
  the code, not from timings (techniques doc Summary #6, §5.2 #2, §6).
- **Movies.** Without FFmpeg the intro movie stays white: there is no MPEG-2 decoder (`android-app/README.md`
  "Status"). `android/ffmpeg` is unreviewed, not confirmed end to end on the phone, and still contains a
  local debug dump (`B4S_NC_DUMP`) (its last commit message).
- **Memory pressure on the X6.** 3.4 GB of swap was in use during run4; direct reclaim lands in the
  process's own sys time (§1.1 fact 5, R3).
- **The APK README lags 0.1.2.** `android-app/README.md` (on every branch, `android/x6-app` included) still
  describes 0.1.1 as not yet run on the phone and builds 0.1.1 by default. The 0.1.2 facts are in README
  "Status", the `android/x6-app` commit messages and §11.
- **Not measured:** the st020 baseline on the build host (R3; §12 "Not done"), the atomics count of the X6
  binary (§2, R11), a simpleperf profile of a pool thread on the X6 (§12 "Nice to have").

## 7. Optimization opportunities, ranked

Ranked by expected X6 effect and the strength of the evidence. "Techniques doc" means B4S-Android
`docs/research/android-heavy-games-techniques.md`.

1. **Measure the SPU run slots on ARM and place the threads** (the X6 session).
   - Done and unit-tested; APK 0.1.2 already defaults to 6 slots on cpu4-7.
   - PC [M]: idle cores −19 to −21 % process CPU and −41 % pool (§10.1, §10.4); the locked main-bound run
     +8 % fps, t 5.2 (§10.6); the merged-tree smoke +6.78 fps on 16 threads, +4.92 on 2 (§10.7).
   - X6 [E]: the pool goes from 182 to ~142 ms/frame if only the PC-starved effect applies, to 33 if the X6
     excess goes (§9 #1). This spread is most of the ~12-35 band (§11).
   - Placement: give the audio chain an A78 of its own (its load is ≥ 1 A78), with main, nativeFiber and
     the slots on the other A78s (techniques doc §5.2 #3; §5 had proposed the A55s for audio). ARMSX3
     measured +22 % with its audio SPU thread isolated, on a Snapdragon 8 Gen 2.
2. **Shorten and cheapen the audio chain.**
   - Step 0: a per-plug-in profile on the PC (the MultiStream core `spu_3cf4c9b0…`, `flashatrac_*`,
     `mstreami3dl2_*`) plus the X6 cost per block from the session. The share of each part is unknown.
   - Step 1: a reverb bypass A/B, through MultiStream's own bypass (`cellMSCoreBypassDSP` /
     `cellMSCoreSetBypass`) or a pass-through I3DL2 entry. It loses the room reverb.
   - Step 2: ATRAC decoding off the serial chain, decoded ahead on another core into the buffers the
     plug-in reads, as RPCS3 does for its ATRAC decoder. FFmpeg's decoders are LGPL. The engine already
     carries FFmpeg's ATRAC3/3+ decoders (`engine/third_party/at3_standalone`, used by `cellAtrac`), and
     `android/ffmpeg` loads FFmpeg's `atrac3p` at run time.
   - Step 3: voice limits through MultiStream's priority bank; in the end a native HLE of the MultiStream DSP.
     RPCS3 has none, and it needs the exact algorithm (§4).
   - Effect [E]: a DSP 2x cheaper gives ~15-43 fps on all cores (main-capped ~45) and ~10-38 with a renderer
     core (§11), about +3-5 fps (§9 #11). It is what the audio rule needs (R33). Techniques doc §4, §5.2 #1.
3. **Renderer submit model.**
   - First a 5-min A/B of `VK_DRAW_BATCH=1` at character select through `env.txt`. Without it every guest
     draw is submitted and waited for; with it the backend still waits at every 512-draw flush.
   - Then one render pass per run of same-target draws (today Begin/EndRenderPass with LOAD/STORE per draw),
     two frames in flight, a persistent `VkPipelineCache` (today `VK_NULL_HANDLE`), and an audit of
     zero-timeout fence polls (ARMSX3 measured +26 % from such a fix on Turnip/KGSL).
   - Effect [E]: the 5-9 fps menus several times faster on the CPU side of the renderer
     (`engine/libs/video/rsx_vulkan_backend.c`; techniques doc §5.2 #2, §7).
4. **Clocks: ADPF, Game Mode, sustained performance.**
   - HyperOS capped the big cores at 1.9 of 2.4 GHz by power policy in several runs and at 1.5 GHz when
     warm, while the cool run4 started at 2.4 GHz (`scaling_max_freq` in its thermal log); the APK menu test
     saw cpu4 at 1.19 GHz [M] (techniques doc §2.3).
   - A/B Game Turbo, Game Mode Performance and an ADPF hint session over main, nativeFiber, the slot workers
     and the audio thread. Log at start the thermal headroom, sustained-performance support,
     `getExclusiveCores()`, ADPF availability, the Game Mode and the refresh rate (techniques doc §5.2 #4,
     §5.3). The APK uses none of ADPF, the thermal API, `setFrameRate` or Swappy yet.
   - Effect [E]: the port is CPU-bound, so fps follows the clock; 1.5 → 2.4 GHz is up to +60 % on paper.
     Whether HyperOS implements ADPF is unknown.
5. **VMX lowering in the PPU lifter.**
   - One `vmaddfp` is ~35 NEON instructions today (`rev32` of each input, a sign-preserving denormal flush,
     a NaN fix-up, `rev32` back) [M]. With `FPCR.FZ=1` and `DN=1` set around VMX blocks it is one `fmla`.
     Keep vector registers whole-vector-reversed (XenonRecomp's representation) and use NEON for
     `lvlx`/`lvrx` (16-iteration byte loops today) and `vperm`.
   - Effect [E]: nativeFiber −30 to −45 %, main −5 %, ~8-10 ms/frame (§2, §9 #2). Needs a re-lift and a full
     rebuild; the NJ/NaN semantics are the risk.
6. **Guest registers and flags in host registers (lazy CR/XER).**
   - First CR/XER/CTR as locals with dead-flag elimination: one ~400-instruction function has 124 `ctx->xer`
     and 48 `ctx->cr` memory updates, almost none read [M]. Then callee-saved and non-argument GPRs as
     locals, as XenonRecomp's opt-in flags do.
   - Effect [E]: main and the other PPU threads −10 to −25 %, ~5-10 ms/frame (§2, §9 #3). Together with #5,
     §11's "+ PPU lifter work" row gives ~13-42 / ~8-31 fps.
   - Related: a cheaper `PPU_MM_SNAP` (~10 GOT loads per lifted call today), PPU −3 to −8 % (§9 #6); SPU
     registers as locals, SPU code −10 to −30 %, which also speeds the audio FFT loops (§9 #8).
7. **Compositor scaling instead of a full-size swapchain.**
   - The launcher's display resolution (720, 540 or 1080 lines, or the screen's own; default 720) sizes the
     surface with `setFixedSize`, and the compositor stretches it for free. The RSX draws at 720p either way
     (`GameActivity.applyDisplayResolution`). `B4S_DISPLAY_LINES=0` gives a full-size swapchain.
   - A/B 720 lines against 0 on the X6. No PS3 number exists; on the PS4 port the presenter costs 4.3 ms a
     frame and the same move is estimated at +1-2.5 fps there (techniques doc §5.1 #1).
8. **Game speed: check for a frame-step clamp.**
   - The PS4 build clamps MT Framework's frame step to 2 frames, so below 30 fps the game runs in slow motion
     (14 fps → 47 % speed). Check the PS3 build's clamp, raise it as `B4S_DELTA_LIMIT` does on the PS4
     port, and aim at the game's own 30 fps mode, paced with `setFrameRate` and present timestamps
     (techniques doc §5.2 #5). No fps gain: real-time game speed. Unverified for the PS3 build.
9. **Movies via FFmpeg** (`android/ffmpeg`, WIP). FFmpeg 9.1 with only `mpeg2video` and `atrac3p`, opened
   with `dlopen`; PAMF demux in cellDmux; ATRAC3plus in cellAdec. Correctness, not speed. Review it, remove
   the debug dump, confirm it on the phone, then merge.

**Smaller items** (§9, techniques doc §5.2): futex waits instead of `sched_yield` spins in `ts_lock`,
`WrOutMbox` and the DMA poll (small once the slots are in); a hot-set TU at -O2/-O3 with PGO (≤ 5 % PPU);
elastic audio output (hides occasional misses, not a sustained deficit). **Rejected or doubtful:**
whole-lift -O2/-O3 or LTO (RAM), native zlib inflate (0 in battle), a JIT (out of scope for a static
recompiler), approximate floats for the job runner and physics (high risk: `SPU_FLOAT_RZ` broke the game),
render resolution below 720p (the game DMA-copies its framebuffer), mixing at 24/32 kHz (high risk).

## 8. Known measurement pitfalls

- **The fixed 60 s window** (R1, §1.1). `x6_battle.sh` divided the flips by a hard-coded 60 s, while its own
  snapshots stretched the window to 70 s (run4) and 68 s (run3). The reported 16.2/16.9 fps are really
  **13.9/14.9**. Take fps as Δflips/Δt, both from `/proc/uptime` at the same instants.
- **The main thread after a tid wrap** (R2). X6 thread ids wrapped past `pid_max`. Main is the thread whose
  tid equals the pid, not the lowest tid.
- **Thread names** (R34, R29). Only `research/thread-names` (and `research/x6-build`, `android/x6-app`)
  name the host threads; on `main` threads are identified by elimination. The names contain spaces
  ("ppu main", "rsx frame", "ppu nativeFiber Thread"), so a `/proc/*/stat` parser must cut after the last
  `)`. A split on blanks shifted every field and corrupted the smoke's first CPU columns. Naming the main
  thread also breaks `pgrep -x MyGameRecomp`; the debug scripts use `pgrep -f`.
- **WSL stops when no client is attached.** On the build host, WSL stops the distro, background processes
  included, once no client is left. The merge A/B lost two starved pairs when the instance restarted, and
  ran the rest from an attached ssh session (the merge workspace's run script, not in this repository).
  On the local PC WSL also restarted twice under other sessions (§0).
- **The measure lock hazard** (README; R21; `tools/research/rn_eng_measure.sh`). Builds take `flock -s` on
  the shared measure lock, measurements `flock -x`. A game that outlives its driver can keep the lock (a
  background job of a non-interactive shell ignores SIGINT): stop it with TERM then KILL, and take the lock
  with `flock -o` so the game never inherits it. The lock keeps builds out, not thermal or turbo drift: the
  locked `rn_ab1` used 10-17 % more CPU per frame than an earlier locked session (§10.6, R20).
- **The FIFO park grace** (R21). With the default `GCM_PARK_GRACE_MS` of 50 ms a starved run wedged. Every
  harness exports 5000 and marks a segment INVALID on a `FIFO resync` or zero flips.
- **Audio fill depends on the host and the stage** (R33 control, §10.7). Exact-mode audio filled every block
  on the local i5-13400 at st018, 61-83 % on the build host at st016 and 52-68 % at st019, for the merged
  and pre-merge trees alike. Compare fills only on one host and stage. Read fps together with the fill: on
  the main-bound build host approximate floats cost −3.01 fps because the audio work exact mode had skipped
  got done. With a fill below 98 % the fps is only an upper bound (§11).
- **The merge's effect is unproven on 4 vCPU.** Merged tree vs the pre-merge base on the build host,
  in-run A/B with time-term fits: on 16 vCPU fps +3.60 (se 0.60) on a base median of 38.98, **≈ +9 %**, and
  process CPU −22.00 ms/frame (se 3.41) on 122.22, **≈ −18 %**. On 4 vCPU (cpus 0,2,4,6): fps +0.37
  (se 0.72), process −1.92 (se 2.03), pairwise fps +5.1 %, −0.8 %, −0.9 %: not distinguishable from zero
  (`docs/research/data/merge_ab_fit_16vcpu.txt`, `merge_ab_fit_4vcpu.txt`). Do not carry the 16 vCPU gain
  over to a phone with 4 big cores.
- **In-run ABBA** (R12, §10 "Scope"). One boot cancels linear drift, not random interference or warm-up.
  Large effects are established; ≤ 5 % fps effects are not. Fit with a time term: the slots' "+2.6 % fps
  when starved" was drift (§10.4). A "4 vCPU" arm still at the 60 fps cap is not core-starved, and
  `taskset` inside WSL is not physical pinning.
- **Hosts and stages differ** (R3). The X6 data is st020 without patch/DLC; the PC data spans st016-st021,
  some with patch and DLC. Compare per-thread CPU ratios and the ~39 tasks/frame invariant, not absolute
  numbers.
- **Phone specifics** (R3, §1.1, §11). A process started from `adb shell` is not in the `top-app` cgroup
  the APK gets. `top` is system-wide (run4 suggests ~3 cores of other load). Reclaim lands in the process's
  sys time. The big-core cap fell to 1.5 GHz in both run windows. Record clocks, cgroup, vmstat and thermal
  with every run (the X6 scripts do).
- **Diagnostic builds are not for fps.** Shadow-mode xfloat builds do the float work twice (§10.5); qemu-user
  cannot expose a missing memory barrier, so the arm64 tests must also run on the phone (§10.7).

## 9. Legal

- **No game material.** The repository holds no game code or data and nothing derived from the game or from
  Sony firmware: no EBOOT, no lifted PPU/SPU code, no extracted SPU images, no flash plug-in lifts, no
  function or import lists, no `.rap` files. `.gitignore` blocks them; keep it that way.
- **No keys.** The key constants that upstream ps3recomp ships were removed from every commit of the
  history and replaced by the local key file (section 4).
- **No RPCS3 code** (GPL). RPCS3 was used only as a reference for facts and as an emulator for comparison.
- **Licences.** The root `LICENSE` (MIT, Copyright (c) 2026 DeZer04) covers our own code and material:
  `port/`, `tools/`, `android-app/` (apart from SDL2's Java glue), `third_party/sdl2null/sdl2_null.c`,
  `docs/` and our other top-level files. **It does not override any third-party or upstream licence:**
  - `engine/` keeps upstream ps3recomp's MIT licence and copyright (`engine/LICENSE`); our engine changes are
    under the same MIT terms. Its vendored parts keep their own licences (for example
    `engine/third_party/at3_standalone`, LGPL-2.1 or later, and `engine/third_party/smaa`, MIT);
  - `third_party/libadrenotools/` is BSD-2-Clause, except `src/hook/kgsl.h`, a Linux kernel UAPI header under
    `GPL-2.0 WITH Linux-syscall-note` (the syscall note allows its use from userspace);
  - `third_party/sdl2null/` uses the SDL2 headers (zlib), and the SDL Java glue in `android-app/`
    (`org/libsdl/app`) is SDL2's (zlib);
  - FFmpeg (LGPL-2.1 or later) is fetched and built by a script on the `android/ffmpeg` branch, not vendored,
    and loaded at run time. An APK built from that branch carries the two unmodified libraries, the LGPL
    text and the build note (`third_party/ffmpeg/README.md` "LGPL notes").
- **You need your own copy of the game and the firmware** to build anything that runs.
