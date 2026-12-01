# B4S-PS3

Sengoku Basara 4 Sumeragi, **PS3 version** (disc BLJM61248, v1.02), as a static recompilation for
Linux x86-64 (test host) and Android arm64 (target phone: Poco X6, Snapdragon 7s Gen 2).

The engine is a fork of [sp00nznet/ps3recomp](https://github.com/sp00nznet/ps3recomp) (MIT): PPU code is
lifted from the decrypted EBOOT to C++, SPU programs, SPURS job binaries and firmware flash plug-ins are
lifted to C, and the system libraries run as HLE. This repository holds only the engine, the port glue,
the scripts and the research notes. **No game code or data is in it** (see [Legal](#legal)).

This is the sibling of the PS4-base port (`B4S-Android`). **The PS3 base is frozen and handed over**; work
continues on the PS4 base. Start with [HANDOVER.md](HANDOVER.md): status and decision, what works, the
branch map, how to build and run, open problems and the ranked optimization opportunities.
`docs/research/engine-optimal.md` has the engine research and the go/no-go numbers.

## Status (2026-12-01, frozen)

- PC (WSL x86-64, null RSX, `PS3_RSX_NULL_NODRAW=1`): boots, plays the opening movie, reaches battle;
  battle runs at the 60 fps vsync cap. Locked whole-process CPU on `<build-host>`, battle st021 with
  patch+DLC: 81.8 ms/frame base, 74.2 with the PPU patch alone (A/B). The merged build against the base
  (in-run A/B, `docs/research/data/merge_ab_fit_*.txt`): +9 % fps and -18 % process CPU with 16 vCPU; no
  significant effect with 4 vCPU (unproven there).
- Poco X6, CPU only (no RSX drawing): battle st020 (no patch/DLC) at 13.9-14.9 fps, ~295 ms CPU/frame
  (build from before the merged perf patches, lift at -O1). The 16.2 fps reported on 2026-11-30 divided
  by 60 s instead of the real 70 s window.
- RSX on Android: the Vulkan backend runs the game on lavapipe (Linux x86-64) from boot to the 3D
  pre-battle screen; the APK (`android-app/`, Turnip through libadrenotools) renders on the X6. 0.1.2 on
  `android/x6-app`: full screen with `B4S_DISPLAY_LINES=0`, the swapchain no longer remade on
  `VK_SUBOPTIMAL_KHR` alone, audio statistics.
- The X6 in-run A/B session (`docs/research/engine-optimal.md` §12) was prepared but not run.

## Research branches

- `research/spu-slots`: a bounded SPU task scheduler (`PS3RECOMP_SPU_TASK_SLOTS=N`, run-time switch
  `PS3RECOMP_SPU_TASK_SLOTS_CTL`), see `docs/research/engine-optimal.md` §10.1.
- `research/spu-xfloat`: an opt-in approximate SPU float mode for selected lifted programs
  (`-DSPU_XFLOAT_APPROX_SWITCH` per TU, `PS3RECOMP_SPU_XFLOAT_APPROX` / `PS3RECOMP_SPU_XFLOAT_CTL`),
  NaN/Inf-free; `-DSPU_XFLOAT_SHADOW` counts exact vs approximate; §10.2-10.5.
- `research/audio-stats`: per-second PCM statistics of the game's audio (`PS3_AUDIO_STATS=<file>`: blocks/s
  with data, non-finite, clipping, RMS, peak), §10.4.
- `research/thread-names`: host threads named on Linux/Android (`ppu main`, `spupool`, `spuslotN`, `raw spu`,
  `rsx frame`), so per-thread CPU can be attributed by name.
- `research/x6-build`: the merged tree plus all of the above, the source of the X6 test binary
  (`port/` option `PORT_SPU_XFLOAT_SWITCH_TUS` = a regex of the SPU sources that get the float switch).
- `tools/research/apply_spu_slots.py` and `apply_spu_xfloat.py` put the first two onto any ps3recomp tree;
  `tools/x6_abrun.sh` is the X6 in-run A/B (written and dry-run tested, not yet run on the phone; the
  session plan is §12 of `engine-optimal.md`).

## Layout

| Path | What |
|---|---|
| `engine/` | the ps3recomp fork. Imported with `git subtree add --squash` from upstream e85647a; our changes are the `engine:` commits on top. |
| `port/` | the game project: `main.cpp` (boot, env switches, fatal-signal handler), `CMakeLists.txt` (lift/SPU/job/plug-in wiring, `PORT_RECOMP_OPT`, `PORT_ANDROID_CPU`), `b4s_unlifted.cpp` (traps for unlifted call targets). |
| `tools/` | lifters for SPURS job binaries (`lift_spurs_jobs.py`) and flash plug-ins (`lift_flash_pic.py`), lift patchers (`patch_lift_optnone.py`, `patch_lift_native.py`), run/profile scripts (`wsl_*.sh`, `hook_*.sh`), `<build-host>` agent workspaces (`rn_ag_setup.sh`, `ag_sync.sh`), X6 scripts (`x6_*.sh`), RPCS3/PS4 comparison helpers (`*.ps1`). |
| `android-app/` | the PS3-base APK shell (`io.github.dezer04.b4sps3`); see its README. |
| `third_party/sdl2null/` | a null SDL2 for headless builds. Run `fetch_headers.sh` once to get the SDL2 2.32.10 headers. |
| `third_party/libadrenotools/` | libadrenotools (BSD-2-Clause) for the APK: Turnip under a second Vulkan loader. |
| `docs/research/` | research reports: P0 results, SPURS job chains, the NEON/agy report, and `engine-optimal.md`. |
| `docs/review/` | the review discussion file. |
| `docs/import-manifest.sha256` | the import point (below). |

## Import point

This repository was created on 2026-12-01 by **copying** the working tree `F:\basara_work\ps3`, which
stays the working copy until it is migrated (two agents, MERGE and APK3, resume there, and its scripts
rsync from those paths):

- `engine/` = `F:\basara_work\ps3\ps3recomp`: upstream e85647a plus its uncommitted changes on the
  local branch `android` (35 modified + 2 new files), which include the merged `ag/{arm,spu,ppu,task}.patch`.
  Not imported: `ag/ppu_neon.patch` (skipped at the merge); `ag/apk3.patch` came later, as the
  `android/apk3` commits.
- `port/` = `recomp/port`, `tools/` = `tools/*` (top level), `android-app/` = `android-app` (sources only),
  `third_party/sdl2null/` = `sdl2_null.c`, `SDL2Config.cmake`, the licence.

`docs/import-manifest.sha256` has the sha256 of every copied file, by its path in the old tree. To see what
changed there since the import:

    cd /f/basara_work/ps3 && grep -v '^#' /f/basara_work/B4S-PS3/docs/import-manifest.sha256 | sha256sum -c --quiet

then copy the changed files over (old `ps3recomp/X` -> `engine/X`, `recomp/port/X` -> `port/X`, the rest
1:1) and commit. New files in the old tree are not in the manifest: check `git -C ps3recomp status`.

## What you need that is not here

All of it comes from your own copy of the game and the official firmware, and stays outside the repo:

1. The decrypted EBOOT (`rpcs3 --decrypt` on `PS3_GAME/USRDIR/EBOOT.BIN`) -> `EBOOT.elf`.
2. The disc in disc layout (`PS3_DISC.SFB` + `PS3_GAME`), with its SDAT files decrypted in place.
3. `dev_flash` from firmware 4.93 (`PS3UPDAT.PUP` from Sony's update server, installed with RPCS3);
   the port needs `sys/external/flashATRAC.pic`.
4. Optional: the v1.02 patch and DLC (`dev_hdd0/game/BLJM61248`).
5. Generated from those, locally:
   - the PPU lift (67,705 functions, 31 chunks, ~1.6 GB of C++): `engine/tools/ppu_loader.py` then
     `engine/tools/ppu_lifter.py` (see `engine/docs/GETTING_STARTED.md`);
   - for Android, `python3 tools/patch_lift_optnone.py` on the lift copy (NDK clang 19 crashes on three
     functions) and `python3 tools/patch_lift_native.py --lift <dir> func_00FBF4A8=ppu_native_memmove`;
   - SPURS job binaries: `tools/lift_spurs_jobs.py`; MultiStream plug-ins: `tools/lift_flash_pic.py`;
   - the SPU programs embedded in the EBOOT are lifted at configure time (`PORT_SPU_INPUTS`).

## Building

### Linux x86-64 (WSL Ubuntu 24.04)

clang 18, lld, cmake >= 3.28, ninja. With the inputs above under `~/b4s`:

    bash third_party/sdl2null/fetch_headers.sh
    EXTRA=spu_76bc0d5cecb487b1f45a93f4e011062ca2e4842d495793144d36941bc22446a6=0x1D718
    cmake -S port -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
      -DPS3RECOMP_DIR=$PWD/engine -DRECOMP_DIR=~/b4s/lift-x86 -DSDL2_DIR=$PWD/third_party/sdl2null \
      -DPORT_SPU_INPUTS=~/b4s/eboot/EBOOT.elf -DPS3RECOMP_SPU_EXTRA_FUNCS=$EXTRA \
      -DPORT_SPU_JOBS_DIR=~/b4s/spujobs -DPORT_SPU_FLASH_PIC_DIR=~/b4s/flashpic \
      -DPS3RECOMP_FIBER_BACKEND=ucontext -DPORT_RECOMP_OPT=-O1
    cmake --build build-linux -j2

Each lift chunk needs ~2-5 GB of RAM in clang; size `-j` to the host. ccache with
`base_dir=$HOME` lets several workspaces share chunk objects.

### `<build-host>` (shared build/measure host)

`ssh <build-host>` (Windows; the remote shell is cmd.exe, so scp a script and run it with
`wsl.exe -d Ubuntu -- bash /mnt/c/Users/user/<script>.sh`). WSL user `<builduser>`, NDK r28c in
`~/android-ndk-r28c`, game data under `~/b4s/data`. The host's name and users are placeholders here: scripts
that reach it take its ssh alias from `BUILD_HOST` (default `build-host`) and its WSL user from `BUILD_USER`
(default `builduser`); the local WSL scripts use `$USER`.

- Each agent works in its own `~/ag/<name>` (`tools/rn_ag_setup.sh <name>`, sources pushed with
  `tools/ag_sync.sh <name>`). Never touch another agent's workspace or processes.
- Builds take `flock -s /home/<builduser>/b4s/measure.lock`; measurements take `flock -x` on the same file.

### Android arm64

NDK r28c (clang 19), `android-30`:

    cmake -S port -B build-android -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a \
      -DANDROID_PLATFORM=android-30 -DPS3RECOMP_DIR=$PWD/engine -DRECOMP_DIR=<patched lift> \
      -DSDL2_DIR=$PWD/third_party/sdl2null -DPORT_SPU_INPUTS=<EBOOT.elf> -DPS3RECOMP_SPU_EXTRA_FUNCS=$EXTRA \
      -DPORT_SPU_JOBS_DIR=<spujobs> -DPORT_SPU_FLASH_PIC_DIR=<flashpic> \
      '-DPORT_RECOMP_OPT=-O1;-g0' -DPORT_ANDROID_CPU=cortex-a78

`-g0` matters: the NDK adds `-g` to every TU, and with it a lift chunk takes ~6 GB in clang (~3.4 GB
without). The APK build is in `android-app/README.md`.

## Running

Headless on Linux: `tools/wsl_run_port.sh [seconds] [ENV=value...]` (sets `PS3_VFS_ROOT`, `PS3_DEV_FLASH`,
`PS3_HDD0_ROOT`, `PS3_HDD1_ROOT`, `PS3_TITLE`; set `ulimit -c 0`, crash dumps once filled C:).
Battle measurements: `tools/wsl_battle_profile.sh TAG PS3RECOMP_SPU_TASK_POOL=1` with
`PS3_RSX_NULL_NODRAW=1 PS3_VERBOSE=0`, window B+20..B+80 s after battle start, CPU ms/frame per thread.

Useful switches: `PS3RECOMP_SPU_TASK_POOL=1`, `PS3_RSX_NULL_NODRAW=1`, `PS3_VERBOSE=0`,
`PAD_SCRIPT="<sec>:<mask>,..."` (Circle 0x2000 confirms, START 0x0008). Never set `SPU_FLOAT_RZ=1`:
the game stalls before battle.

## Keys

No PS3 keys are in this repository, in any commit. The EDAT/SDAT code (`engine/libs/filesystem/edat.c`,
`engine/runtime/ppu/sdata_decrypt.h`) and two tools (`engine/tools/extract_jobmods.py`,
`engine/tools/pkg_extract.py`) read the platform keys from a local file that git ignores:

1. C: copy `engine/keys/ps3_keys.template.h` to `engine/keys/ps3_keys.local.h` and fill in the keys. The
   template lists every name, its format (16 bytes) and what it is for; `engine/keys/ps3_keys.h` includes
   the local file with `__has_include`.
2. Python: `engine/tools/ps3_keys.py` reads `engine/keys/ps3_keys.local.json` (format:
   `ps3_keys.template.json`), else the `.h` above; `PS3_KEYS_FILE=<path>` points it at either file elsewhere.

Without the file everything still builds and runs, but nothing is decrypted: the runtime logs
`[edat] EDAT/SDAT decryption disabled` once and opens such files as they are (the game then cannot read
its DLC `.edat` files), `extract_jobmods.py` skips encrypted SDATA, `pkg_extract.py` opens only debug
packages, and the EDAT unit test skips. The file is not in a clone or a `git archive`: copy it to a build
host along with the sources. `engine/keys/*.local.*` is in `.gitignore`; never commit it.

## Legal

- **Licences.** Our own code and material (`port/`, `tools/`, `android-app/` apart from SDL2's Java glue,
  `third_party/sdl2null/sdl2_null.c`, `docs/` and the other top-level files) are under the MIT licence in
  [`LICENSE`](LICENSE), Copyright (c) 2026 DeZer04. That licence does not override any third-party or
  upstream licence; each of these keeps its own:
  - `engine/` is a fork of ps3recomp and keeps upstream's MIT licence and copyright (`engine/LICENSE`); our
    changes to it are under the same terms. Its vendored parts keep their own licences (for example
    `engine/third_party/at3_standalone`, LGPL-2.1, and `engine/third_party/smaa`, MIT).
  - `third_party/libadrenotools/` (main and the `android/*` branches) is BSD-2-Clause (its `LICENSE` files),
    except `src/hook/kgsl.h`: a Linux kernel UAPI header under `GPL-2.0 WITH Linux-syscall-note`. The
    syscall note allows its use from userspace; it is part of libadrenotools as published.
  - `third_party/sdl2null/` uses the SDL2 headers (zlib, `SDL2-LICENSE.txt`); the SDL Java glue in
    `android-app/` (`org/libsdl/app`) is SDL2's (zlib).
  - FFmpeg (LGPL-2.1 or later), used for the movies on the `android/ffmpeg` branch, is fetched and built by
    `third_party/ffmpeg/fetch_and_build.sh`, not vendored, and loaded at run time.
- No RPCS3 code (GPL) is in this repository. RPCS3 was used only as a reference for facts (structure
  offsets, behaviour) and as an emulator for comparison.
- This repository contains no game code or data and nothing derived from the game or from Sony firmware:
  no EBOOT, no lifted PPU/SPU code, no extracted SPU images, no flash plug-in lifts, no function or
  import lists of the EBOOT, no `.rap` files, and no keys. `.gitignore` blocks them; keep it that way.
- **No keys.** Upstream ps3recomp (e85647a) ships NPDRM/EDAT/SDAT and PKG key constants in
  `engine/libs/filesystem/edat.c`, `engine/runtime/ppu/sdata_decrypt.h`, `engine/tools/extract_jobmods.py`
  and `engine/tools/pkg_extract.py`. This repository does not carry them: they are zero bytes in every
  commit of its history, and the code reads them from the local key file (see [Keys](#keys)).
- You need your own copy of the game and the firmware to build anything that runs.
