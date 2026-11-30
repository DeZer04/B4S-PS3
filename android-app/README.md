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

1. On `<build-host>` (WSL): SDL2 2.32.10 and glslang 15.1.0 static for arm64 in `~/ag/apk3/android-deps`, then the
   port with `-DPORT_ANDROID_APP=ON -DPS3RECOMP_RSX_VULKAN=ON` (the Android lift with
   `patch_lift_optnone.py` applied, `-DPORT_RECOMP_OPT=-O1;-g0`) in `~/ag/apk3/build-android-app`.
2. Here: `bash tools/build_apk.sh all [version] [code]` strips and fetches `libmain.so` and the
   libadrenotools hooks, bundles the Turnip from B4S-Android, and runs Gradle 9.1 offline (AGP 8.13.1).
   Output: `build/apk/b4s-ps3-<version>-android-arm64.apk`.

## The environment GameActivity sets

`PS3_VFS_ROOT`, `PS3_DEV_FLASH`, `PS3_HDD0_ROOT`, `PS3_HDD1_ROOT`, `PS3_TITLE=BLJM61248`,
`GCM_PARK_GRACE_MS=5000`, `PS3RECOMP_SPU_TASK_POOL=1`, `PS3_VERBOSE=0`, `PS3RECOMP_VK_WINDOW=1`,
`PS3RECOMP_VK_GUEST_PROGRAMS=1` (the launcher's "Game shaders" switch), `PS3RECOMP_SPIRV_CACHE` (app
storage), `B4S_GPU_DRIVER` / `B4S_GPU_HOOK_DIR` (Turnip), `B4S_LOG_FILE`, `B4S_WORKDIR`; then `env.txt`.
All of it is set before `libmain.so` is loaded.
