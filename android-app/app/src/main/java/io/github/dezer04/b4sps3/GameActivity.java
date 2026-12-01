package io.github.dezer04.b4sps3;

import android.app.AlertDialog;
import android.content.pm.ActivityInfo;
import android.os.Bundle;
import android.os.Process;
import android.system.Os;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.util.Map;

/**
 * The game: SDL2's activity running libmain.so (the ps3recomp port as SDL_main, port/android_app.c), with the
 * on-screen controls on top.
 *
 * Before SDL loads the library, this sets the environment the port reads (the PS3 folders, the Vulkan RSX
 * switches, the GPU driver for libadrenotools): every path is in place before any native code runs. The
 * port's one argument is the decrypted EBOOT.elf. It runs in its own process (":game"), which ends with the game.
 */
public final class GameActivity extends SDLActivity implements TouchControlsView.Listener {
    private static final String TAG = "B4S-PS3";

    /** The on-screen controls (port/android_app.c -> cellPad port 0): CELL_PAD_CTRL_* bits, sticks 0..255 or -1. */
    static native void nativeSetTouchState(int buttons, int lx, int ly, int rx, int ry);

    private TouchControlsView touch;
    private boolean nativeReady;
    private boolean leaving;

    @Override
    protected String[] getLibraries() {
        // SDL2 is linked into libmain.so (port/CMakeLists.txt PORT_ANDROID_APP).
        return new String[] {"main"};
    }

    /** main()'s arguments after argv[0]: the decrypted game executable. */
    @Override
    protected String[] getArguments() {
        return new String[] {AppFiles.eboot().getPath()};
    }

    /** Always landscape, either way up. */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    private static void setenv(String key, String value) {
        try {
            Os.setenv(key, value, true);
        } catch (Exception e) {
            Log.w(TAG, "setenv " + key, e);
        }
    }

    private static void mkdirs(File dir) {
        if (!dir.isDirectory() && !dir.mkdirs()) Log.w(TAG, "cannot create " + dir);
    }

    /** The game's environment, read by the native side as it starts. env.txt comes last and wins. */
    private void prepareEnvironment() {
        mkdirs(AppFiles.logDir());
        mkdirs(AppFiles.hdd0());
        mkdirs(AppFiles.hdd1());
        AppFiles.rotateLog();
        setenv("B4S_LOG_FILE", AppFiles.gameLog().getPath());
        setenv("B4S_WORKDIR", AppFiles.dataDir().getPath());
        // The PS3's devices (tools/x6_run_port.sh sets the same for the adb test binary).
        setenv("PS3_VFS_ROOT", AppFiles.discDir().getPath());
        setenv("PS3_DEV_FLASH", AppFiles.devFlash().getPath());
        setenv("PS3_HDD0_ROOT", AppFiles.hdd0().getPath());
        setenv("PS3_HDD1_ROOT", AppFiles.hdd1().getPath());
        setenv("PS3_TITLE", AppFiles.TITLE_ID);
        // As the phone tests ran: the jump-park grace that keeps the FIFO from wedging, the SPU task pool, quiet.
        setenv("GCM_PARK_GRACE_MS", "5000");
        setenv("PS3RECOMP_SPU_TASK_POOL", "1");
        setenv("PS3_VERBOSE", "0");
        // The X6 test tree's switches (research/x6-build, docs/research/engine-optimal.md section 12), at the
        // defaults that section favours: at most 6 async SPU tasks at once on reused workers pinned to the A78
        // cores (cpu4-7; they override the pool above), and approximate floats in the audio SPU programs
        // (MultiStream, flashATRAC, I3DL2), which cut their real-time load from ~2 to ~1.2 A78 seconds per
        // second. env.txt switches each off: PS3RECOMP_SPU_TASK_SLOTS=0, PS3RECOMP_SPU_XFLOAT_APPROX=0.
        setenv("PS3RECOMP_SPU_TASK_SLOTS", "6");
        setenv("PS3RECOMP_SPU_TASK_CPUS", "4-7");
        setenv("PS3RECOMP_SPU_XFLOAT_APPROX", "1");
        // Audio statistics, one line a second (blocks with data, underruns) and a summary every 10 s in
        // game.log. env.txt PS3_AUDIO_STATS= (empty) turns them off.
        setenv("PS3_AUDIO_STATS", new File(AppFiles.logDir(), "audio_stats.log").getPath());
        new File(AppFiles.logDir(), "audio_stats.log").delete();
        // The Vulkan RSX in SDL's window; the game's own programs translated to SPIR-V, cached in private storage.
        setenv("PS3RECOMP_VK_WINDOW", "1");
        setenv("PS3RECOMP_VK_GUEST_PROGRAMS", AppFiles.guestPrograms(this) ? "1" : "0");
        final File spirv = new File(getFilesDir(), "spirv");
        mkdirs(spirv);
        setenv("PS3RECOMP_SPIRV_CACHE", spirv.getPath());
        // The GPU driver: the bundled Turnip (or the player's) through libadrenotools, whose hooks are in
        // nativeLibraryDir; without one, the phone's own driver.
        try {
            final File driver = AppFiles.stageDriver(this);
            if (driver != null) {
                setenv("B4S_GPU_DRIVER", driver.getPath());
                setenv("B4S_GPU_HOOK_DIR", getApplicationInfo().nativeLibraryDir);
            }
        } catch (Exception e) {
            Log.e(TAG, "could not prepare the GPU driver", e);
            Toast.makeText(this, "GPU driver: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
        for (Map.Entry<String, String> e : AppFiles.readEnvFile().entrySet()) {
            Log.i(TAG, "env.txt: " + e.getKey() + "=" + e.getValue());
            setenv(e.getKey(), e.getValue());
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        prepareEnvironment();
        super.onCreate(savedInstanceState);
        nativeReady = !SDLActivity.mBrokenLibraries;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        applyDisplayResolution();
        if (mLayout != null && AppFiles.touchControls(this)) {
            touch = new TouchControlsView(this, this);
            touch.setSwapConfirm(AppFiles.swapConfirm(this));
            mLayout.addView(touch, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT));
        }
    }

    /**
     * Display Resolution: the surface gets that many lines and the compositor stretches it to the screen for
     * free, so the swapchain blit costs less (the RSX draws at the game's own 720p either way).
     */
    private void applyDisplayResolution() {
        if (mSurface == null) return;
        int lines = AppFiles.DISPLAY_LINES[AppFiles.displayChoice(this)];
        // env.txt B4S_DISPLAY_LINES=<n> (0: the screen's own) overrides the launcher's choice, for tests.
        final String forced = AppFiles.readEnvFile().get("B4S_DISPLAY_LINES");
        if (forced != null) {
            try {
                lines = Integer.parseInt(forced);
            } catch (NumberFormatException e) {
                Log.w(TAG, "B4S_DISPLAY_LINES=" + forced + " is not a number");
            }
        }
        final android.util.DisplayMetrics m = new android.util.DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(m);
        final int longSide = Math.max(m.widthPixels, m.heightPixels), shortSide = Math.min(m.widthPixels, m.heightPixels);
        if (lines <= 0 || shortSide <= 0 || lines >= shortSide * 0.95f) return;
        final int width = Math.round(longSide * (float) lines / shortSide) & ~1;
        mSurface.getHolder().setFixedSize(width, lines);
        Log.i(TAG, "display resolution " + width + "x" + lines + " on a " + longSide + "x" + shortSide + " screen");
    }

    @Override
    public void onTouchState(int buttons, int lx, int ly, int rx, int ry) {
        if (!nativeReady) return;
        try {
            nativeSetTouchState(buttons, lx, ly, rx, ry);
        } catch (UnsatisfiedLinkError e) {
            nativeReady = false;
            Log.e(TAG, "nativeSetTouchState missing from libmain.so", e);
        }
    }

    private static boolean fromGamepad(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    /** A gamepad in use hides the on-screen controls; touching the screen brings them back. */
    private void gamepadUsed() {
        if (touch != null && touch.getVisibility() == View.VISIBLE) {
            touch.releaseAll();
            touch.setVisibility(View.INVISIBLE);
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (fromGamepad(event.getSource()) && event.getKeyCode() != KeyEvent.KEYCODE_BACK) gamepadUsed();
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && !fromGamepad(event.getSource())) {
            if (event.getAction() == KeyEvent.ACTION_UP) confirmLeave();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (fromGamepad(event.getSource())) gamepadUsed();
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (touch != null && touch.getVisibility() != View.VISIBLE && event.getActionMasked() == MotionEvent.ACTION_DOWN) {
            touch.setVisibility(View.VISIBLE);
        }
        return super.dispatchTouchEvent(event);
    }

    @Override
    public void onBackPressed() {
        confirmLeave();
    }

    private void confirmLeave() {
        if (leaving) return;
        new AlertDialog.Builder(this)
                .setTitle("Leave the game?")
                .setMessage("Progress since the last save is lost.")
                .setPositiveButton("Leave", (d, w) -> {
                    leaving = true;
                    finish();
                })
                .setNegativeButton("Keep playing", null)
                .show();
    }

    @Override
    protected void onDestroy() {
        // SDL sends the game SDL_QUIT and waits for SDL_main: the port then asks the game to exit as the console's
        // Quit Game does, lets a save in flight finish, and ends the process (cellSysutil ps3_host_quit).
        super.onDestroy();
        // The runtime starts once per process; the next game start gets a fresh one.
        if (isFinishing()) Process.killProcess(Process.myPid());
    }
}
