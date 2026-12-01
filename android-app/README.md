# B4S PS3 (Android app, PS3 base)

Sengoku Basara 4 Sumeragi from the PS3 disc (BLJM61248) on an Android phone: the ps3recomp port
(`recomp/port`, the lifted PPU code, the SPU images, SPURS jobs and plug-ins) built as `libmain.so`, with the
RSX drawn by ps3recomp's Vulkan backend through the bundled Turnip (libadrenotools), SDL2 for the
window, audio (AAudio/OpenSL ES) and gamepads, and on-screen DualShock 3 controls.

Package `io.github.dezer04.b4sps3`, label "B4S PS3". It installs beside the PS4-base app (`io.github.dezer04.b4s`).

## On the phone

| Path | What |
|---|---|
| `/sdcard/PS3/games/BLJM61248/` | the disc (`PS3_GAME/...`), where the adb tests already read it |
| `/sdcard/PS3/b4s/EBOOT.elf` | the decrypted executable the lift was made from |
| `/sdcard/PS3/b4s/dev_flash/` | firmware files (`sys/external/flashATRAC.pic` for the music and voices) |
| `/sdcard/PS3/b4s/hdd0/` | `/dev_hdd0`: update and DLC (`game/BLJM61248`), saves |
| `/sdcard/PS3/b4s/hdd1/` | `/dev_hdd1`: the game's cache |
| `/sdcard/PS3/b4s/logs/game.log` | the last run's log (`game-prev.log` the one before) |
| `/sdcard/PS3/b4s/env.txt` | optional `KEY=VALUE` lines for the game's environment (they win) |
| `/sdcard/PS3/b4s/driver/*.so` | optional: another Turnip build |

`tools/x6_app_stage.sh` copies the adb test's files (`/data/local/tmp/b4s/ps3`) there:

    adb push tools/x6_app_stage.sh /data/local/tmp/b4s/ps3/
    adb shell sh /data/local/tmp/b4s/ps3/x6_app_stage.sh

The app needs "All files access" (the launcher asks for it).

## Building

1. On `<build-host>` (WSL): `tools/rn_android_deps.sh` builds SDL2 2.32.10 and glslang 15.1.0 static for arm64;
   `tools/rn_build_android.sh` configures and builds the port with `-DPORT_ANDROID_APP=ON
   -DPS3RECOMP_RSX_VULKAN=ON` (the Android lift with `patch_lift_optnone.py` applied,
   `-DPORT_RECOMP_OPT=-O1;-g0`), the lifted chunks in batches sized to the free memory. Paths are
   environment variables (see the script); the defaults are the APK3 agent workspace `~/ag/apk3`.
2. Here: `bash tools/build_apk.sh all [version] [code]` strips and fetches `libmain.so` and the
   libadrenotools hooks, bundles the Turnip from B4S-Android, and runs Gradle 9.1 offline (AGP 8.13.1).
   Output: `build/apk/b4s-ps3-<version>-android-arm64.apk` (default 0.1.1, versionCode 2).

### Movies (FFmpeg, LGPL)

The movies (PAMF: MPEG-2 video + ATRAC3plus) need FFmpeg's `libavcodec.so` and `libavutil.so`, built by
`third_party/ffmpeg/fetch_and_build.sh android-arm64 <prefix>` (FFmpeg 9.1, LGPL-2.1+, two decoders; see
`third_party/ffmpeg/README.md`). They are not linked into `libmain.so`; the engine opens them at run time.

- `tools/rn_build_android.sh` turns `-DPS3RECOMP_FFMPEG_RUNTIME=ON` on when `$FFMPEG/include` exists
  (default `$WS/ffmpeg-android`; `FFMPEG=none` leaves it off). Only `ps3recomp_runtime` recompiles.
- `tools/build_apk.sh fetch` copies the two `.so` files from `FFMPEG_LIBS` (default
  `F:\basara_work\ffmpeg-android\arm64-v8a`) into `lib/arm64-v8a`; `stage` puts the LGPL text and the
  build note into `assets/licenses/ffmpeg/`.
- `GameActivity` sets `PS3RECOMP_FFMPEG_DIR` to `nativeLibraryDir`. Without the libraries the demuxer
  stays the null one and the movies are skipped, as in 0.1.x. `env.txt` can set `PS3_DMUX=null` to skip
  them anyway, `PS3RECOMP_FFMPEG=0` to not load FFmpeg at all.

## Installing

`adb install --no-streaming -r <apk>` (`tools/x6_app_test.sh setup` does it). On HyperOS (the Poco X6) a
plain `adb install` fails with INSTALL_FAILED_USER_RESTRICTED. The data goes to `/sdcard/PS3/b4s` with
`tools/x6_app_stage.sh`; the app needs "All files access" (`appops set --uid io.github.dezer04.b4sps3
MANAGE_EXTERNAL_STORAGE allow`, or the launcher's button).

## Status (2026-12-01)

- 0.1.0 on the X6: `libmain.so` loads, Turnip comes up through libadrenotools (Adreno 710, Vulkan 1.4),
  the game boots and flips, cellAudio starts, the touch controls show -- but the screen stayed black:
  the Vulkan surface could not be made (SDL2 had put an EGL surface on the window).
- 0.1.1 fixes that (engine: `SDL_HINT_VIDEO_EXTERNAL_CONTEXT`, and the failure now names its VkResult or
  SDL error). Built, not yet run on the phone.
- Not yet checked on the phone: the picture, fps, audio underruns, pause/resume, the touch controls in game.
- The intro movie stays white: there is no MPEG-2 decoder in this build (cellVdec without FFmpeg).

## The environment GameActivity sets

`PS3_VFS_ROOT`, `PS3_DEV_FLASH`, `PS3_HDD0_ROOT`, `PS3_HDD1_ROOT`, `PS3_TITLE=BLJM61248`,
`GCM_PARK_GRACE_MS=5000`, `PS3RECOMP_SPU_TASK_POOL=1`, `PS3_VERBOSE=0`, `PS3RECOMP_VK_WINDOW=1`,
`PS3RECOMP_VK_GUEST_PROGRAMS=1` (the launcher's "Game shaders" switch), `PS3RECOMP_SPIRV_CACHE` (app
storage), `PS3RECOMP_FFMPEG_DIR` (`nativeLibraryDir`: the movies' FFmpeg), `B4S_GPU_DRIVER` /
`B4S_GPU_HOOK_DIR` (Turnip), `B4S_LOG_FILE`, `B4S_WORKDIR`; then `env.txt`.
All of it is set before `libmain.so` is loaded.
