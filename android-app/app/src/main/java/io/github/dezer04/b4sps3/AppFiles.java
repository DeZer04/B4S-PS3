package io.github.dezer04.b4sps3;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Environment;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Where the game's files are, the launcher's settings, and the GPU driver.
 *
 * Layout on the phone (the disc where the adb tests read it, tools/x6_run_port.sh; the rest in the app's own
 * folder, which android-app/tools/x6_app_stage.sh fills from the adb test's files):
 * <pre>
 *   /sdcard/PS3/games/BLJM61248/      the disc (PS3_GAME/PARAM.SFO, PS3_GAME/USRDIR, ...)
 *   /sdcard/PS3/b4s/EBOOT.elf         the decrypted game executable (the lift was made from it)
 *   /sdcard/PS3/b4s/dev_flash/        firmware files the game loads (sys/external/flashATRAC.pic, ...)
 *   /sdcard/PS3/b4s/hdd0/             /dev_hdd0: the update and DLC (game/BLJM61248), saves (home/)
 *   /sdcard/PS3/b4s/hdd1/             /dev_hdd1: the game's cache (made by the game)
 *   /sdcard/PS3/b4s/logs/game.log     the last run's log (game-prev.log the one before)
 *   /sdcard/PS3/b4s/driver/*.so       optional: another Turnip build instead of the bundled one
 *   /sdcard/PS3/b4s/env.txt           optional: KEY=VALUE lines added to the game's environment
 * </pre>
 */
final class AppFiles {
    private static final String TAG = "B4S-PS3";

    static final String TITLE_ID = "BLJM61248";
    static final String PREFS = "b4sps3";

    /** The surface's height (the compositor scales it to the screen for free); 0 = the screen's own. */
    static final String[] DISPLAY_NAMES = {"720p", "540p", "1080p", "Screen's own"};
    static final int[] DISPLAY_LINES = {720, 540, 1080, 0};

    static final String DRIVER_BUNDLED = "bundled";
    static final String DRIVER_SYSTEM = "system";

    private AppFiles() {
    }

    static File ps3Dir() {
        return new File(Environment.getExternalStorageDirectory(), "PS3");
    }

    static File discDir() {
        return new File(ps3Dir(), "games/" + TITLE_ID);
    }

    static File dataDir() {
        return new File(ps3Dir(), "b4s");
    }

    static File eboot() {
        return new File(dataDir(), "EBOOT.elf");
    }

    static File devFlash() {
        return new File(dataDir(), "dev_flash");
    }

    static File hdd0() {
        return new File(dataDir(), "hdd0");
    }

    static File hdd1() {
        return new File(dataDir(), "hdd1");
    }

    static File logDir() {
        return new File(dataDir(), "logs");
    }

    static File gameLog() {
        return new File(logDir(), "game.log");
    }

    static File envFile() {
        return new File(dataDir(), "env.txt");
    }

    static File customDriverDir() {
        return new File(dataDir(), "driver");
    }

    static boolean hasFileAccess() {
        return Environment.isExternalStorageManager();
    }

    static SharedPreferences prefs(Context context) {
        // Read by the game's own process too (it starts fresh each time, so it sees the last write).
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static int displayChoice(Context c) {
        final int v = prefs(c).getInt("display", 0);
        return v < 0 || v >= DISPLAY_LINES.length ? 0 : v;
    }

    static boolean touchControls(Context c) {
        return prefs(c).getBoolean("touch", true);
    }

    /** Western confirm: the on-screen Cross sends Circle and the other way round (the game confirms with Circle). */
    static boolean swapConfirm(Context c) {
        return prefs(c).getBoolean("swap_confirm", false);
    }

    /** The game's own vertex and fragment programs, translated to SPIR-V (off: the backend's fixed function). */
    static boolean guestPrograms(Context c) {
        return prefs(c).getBoolean("guest_programs", true);
    }

    static String driverChoice(Context c) {
        return prefs(c).getString("driver", DRIVER_BUNDLED);
    }

    /** TITLE_ID from the disc's PARAM.SFO, or null when it can't be read. */
    static String readDiscTitle() {
        final File sfo = new File(discDir(), "PS3_GAME/PARAM.SFO");
        try (RandomAccessFile f = new RandomAccessFile(sfo, "r")) {
            final int length = (int) Math.min(f.length(), 65536);
            final byte[] d = new byte[length];
            f.readFully(d);
            if (length < 20 || d[0] != 0 || d[1] != 'P' || d[2] != 'S' || d[3] != 'F') return null;
            final int keys = le32(d, 8), values = le32(d, 12), count = le32(d, 16);
            for (int i = 0; i < count && 20 + i * 16 + 16 <= length; ++i) {
                final int e = 20 + i * 16;
                final int keyOffset = (d[e] & 0xff) | (d[e + 1] & 0xff) << 8;
                final int len = le32(d, e + 4), off = le32(d, e + 12);
                if (values + off + len > length) continue;
                if (cString(d, keys + keyOffset).equals("TITLE_ID")) return cString(d, values + off);
            }
            return null;
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    /** "" when EBOOT.elf is a plain ELF; otherwise what is wrong with it. */
    static String checkEboot() {
        final File f = eboot();
        if (!f.isFile()) return "missing";
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            final byte[] m = new byte[4];
            r.readFully(m);
            if (m[0] == 0x7f && m[1] == 'E' && m[2] == 'L' && m[3] == 'F') return "";
            if (m[0] == 'S' && m[1] == 'C' && m[2] == 'E') return "still encrypted (a SELF): the decrypted EBOOT.elf is needed";
            return "not an ELF file";
        } catch (IOException e) {
            return "unreadable: " + e.getMessage();
        }
    }

    private static int le32(byte[] d, int at) {
        return (d[at] & 0xff) | (d[at + 1] & 0xff) << 8 | (d[at + 2] & 0xff) << 16 | (d[at + 3] & 0xff) << 24;
    }

    private static String cString(byte[] d, int at) {
        int end = at;
        while (end < d.length && d[end] != 0) ++end;
        return new String(d, at, end - at, StandardCharsets.UTF_8);
    }

    /** Custom drivers the player put in /sdcard/PS3/b4s/driver. */
    static List<File> customDrivers() {
        final List<File> out = new ArrayList<>();
        final File[] files = customDriverDir().listFiles();
        if (files != null) {
            for (File f : files) {
                if (f.isFile() && f.getName().endsWith(".so")) out.add(f);
            }
        }
        return out;
    }

    /** The bundled driver's file name in the APK's assets (gpu_driver/), or null. */
    static String bundledDriverName(Context c) {
        try {
            final String[] names = c.getAssets().list("gpu_driver");
            if (names != null) {
                for (String n : names) {
                    if (n.endsWith(".so")) return n;
                }
            }
        } catch (IOException ignored) {
        }
        return null;
    }

    /**
     * The driver for this start, copied into the app's private files (libadrenotools can only dlopen from
     * there): the bundled Turnip, or a .so from /sdcard/PS3/b4s/driver by name. Null: the phone's own.
     */
    static File stageDriver(Context c) throws IOException {
        final String choice = driverChoice(c);
        if (DRIVER_SYSTEM.equals(choice)) return null;
        final File dir = new File(c.getFilesDir(), "gpu_driver");
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        if (DRIVER_BUNDLED.equals(choice)) {
            final String name = bundledDriverName(c);
            if (name == null) return null;
            final File out = new File(dir, name);
            // Copied again after each install of the APK (it may carry another build).
            long stamp = 0;
            try {
                stamp = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).lastUpdateTime;
            } catch (android.content.pm.PackageManager.NameNotFoundException ignored) {
            }
            final File mark = new File(dir, name + ".stamp");
            if (!out.isFile() || !String.valueOf(stamp).equals(readText(mark))) {
                try (InputStream in = c.getAssets().open("gpu_driver/" + name)) {
                    copy(in, out);
                }
                writeText(mark, String.valueOf(stamp));
            }
            return out;
        }
        final File src = new File(customDriverDir(), choice);
        if (!src.isFile()) return null;
        final File out = new File(dir, "custom_" + src.getName());
        if (out.length() != src.length() || out.lastModified() < src.lastModified()) {
            try (InputStream in = new FileInputStream(src)) {
                copy(in, out);
            }
        }
        return out;
    }

    /** KEY=VALUE lines of /sdcard/PS3/b4s/env.txt ('#' starts a comment). */
    static Map<String, String> readEnvFile() {
        final Map<String, String> env = new LinkedHashMap<>();
        final String text = readText(envFile());
        if (text == null) return env;
        for (String line : text.split("\n")) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            final int eq = line.indexOf('=');
            if (eq <= 0) continue;
            env.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
        }
        return env;
    }

    /** The last lines of the last run's log, for the launcher. */
    static String logTail(int lines) {
        final File log = gameLog();
        if (!log.isFile()) return null;
        try (RandomAccessFile f = new RandomAccessFile(log, "r")) {
            final long size = f.length();
            final int chunk = (int) Math.min(size, 16384);
            final byte[] d = new byte[chunk];
            f.seek(size - chunk);
            f.readFully(d);
            final String[] all = new String(d, StandardCharsets.UTF_8).split("\n");
            final StringBuilder sb = new StringBuilder();
            for (int i = Math.max(1, all.length - lines); i < all.length; ++i) sb.append(all[i]).append('\n');
            return sb.toString();
        } catch (IOException e) {
            return null;
        }
    }

    /** game.log becomes game-prev.log, so a crash's log survives the next start. */
    static void rotateLog() {
        final File log = gameLog();
        if (log.isFile()) {
            final File prev = new File(logDir(), "game-prev.log");
            if (prev.exists() && !prev.delete()) Log.w(TAG, "cannot delete " + prev);
            if (!log.renameTo(prev)) Log.w(TAG, "cannot rename " + log);
        }
    }

    static String readText(File f) {
        try (InputStream in = new FileInputStream(f)) {
            final byte[] d = new byte[(int) Math.min(f.length(), 1 << 20)];
            int n = 0;
            while (n < d.length) {
                final int r = in.read(d, n, d.length - n);
                if (r < 0) break;
                n += r;
            }
            return new String(d, 0, n, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return null;
        }
    }

    static void writeText(File f, String text) throws IOException {
        try (OutputStream out = new FileOutputStream(f)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
    }

    private static void copy(InputStream in, File out) throws IOException {
        final File tmp = new File(out.getPath() + ".tmp");
        try (OutputStream o = new FileOutputStream(tmp)) {
            final byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
        }
        if (!tmp.renameTo(out)) throw new IOException("cannot rename " + tmp + " to " + out);
    }
}
