package io.github.dezer04.b4sps3;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * The start screen: whether everything the game needs is in place (file access, the disc, the decrypted
 * EBOOT.elf, dev_flash, the GPU driver), the few settings that matter on a phone, Start, and the end of the
 * last run's log (the game runs in its own process; a crash shows up here).
 */
public final class LauncherActivity extends Activity {
    private static final int ACCENT = 0xFF3B82F6, TEXT = 0xFFF5F5F5, DIM = 0xFF9CA3AF, OK = 0xFF4ADE80, BAD = 0xFFF87171,
            WARN = 0xFFFBBF24;

    private LinearLayout status;
    private TextView log;
    private Button start;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final ScrollView scroll = new ScrollView(this);
        final LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        final int pad = dp(20);
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);
        setContentView(scroll);

        final TextView title = text("Sengoku Basara 4 Sumeragi", 24, TEXT);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);
        root.addView(text("B4S PS3 " + BuildConfig.VERSION_NAME + "  ·  PS3 " + AppFiles.TITLE_ID
                + " recompiled with ps3recomp, RSX on Vulkan through Turnip  ·  early build", 13, DIM));

        root.addView(header("Status"));
        status = new LinearLayout(this);
        status.setOrientation(LinearLayout.VERTICAL);
        root.addView(status);

        start = new Button(this);
        start.setText("Start");
        start.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        start.setOnClickListener(v -> startActivity(new Intent(this, GameActivity.class)));
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(56));
        lp.topMargin = dp(12);
        root.addView(start, lp);

        root.addView(header("Settings"));
        root.addView(choice("Display resolution", AppFiles.DISPLAY_NAMES, "display", AppFiles.displayChoice(this)));
        root.addView(driverChoice());
        root.addView(toggle("On-screen controls (hidden while a gamepad is used)", "touch", AppFiles.touchControls(this)));
        root.addView(toggle("Confirm with × on screen (swaps ○ and ×)", "swap_confirm", AppFiles.swapConfirm(this)));
        root.addView(toggle("Game shaders (off: fixed-function drawing, for comparing)", "guest_programs",
                AppFiles.guestPrograms(this)));

        root.addView(header("Last run"));
        root.addView(text("Log: " + AppFiles.gameLog().getPath() + " (game-prev.log: the run before). "
                + "Extra environment: " + AppFiles.envFile().getPath() + " (KEY=VALUE lines).", 12, DIM));
        log = text("", 11, DIM);
        log.setTypeface(Typeface.MONOSPACE);
        log.setTextIsSelectable(true);
        root.addView(log);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
        // Scripted phone tests: `am start ... --ez autostart true` starts the game at once when everything is in
        // place (GameActivity is not exported to the shell).
        if (getIntent().getBooleanExtra("autostart", false)) {
            getIntent().removeExtra("autostart");
            if (start.isEnabled()) startActivity(new Intent(this, GameActivity.class));
        }
    }

    private void refresh() {
        if (status == null || start == null || log == null) return; // a spinner's first callback during onCreate
        status.removeAllViews();
        boolean ready = true;
        final boolean access = AppFiles.hasFileAccess();
        if (access) {
            status.addView(line(OK, "All files access", "granted"));
        } else {
            ready = false;
            status.addView(line(BAD, "All files access", "needed to read the game from " + AppFiles.ps3Dir()));
            final Button grant = new Button(this);
            grant.setText("Grant all files access");
            grant.setOnClickListener(v -> {
                try {
                    startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                            Uri.parse("package:" + getPackageName())));
                } catch (Exception e) {
                    startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                }
            });
            status.addView(grant);
        }
        if (access) {
            final String disc = AppFiles.readDiscTitle();
            if (disc == null) {
                ready = false;
                status.addView(line(BAD, "Disc", "no " + new File(AppFiles.discDir(), "PS3_GAME/PARAM.SFO")));
            } else {
                final boolean right = AppFiles.TITLE_ID.equals(disc);
                if (!right) ready = false;
                status.addView(line(right ? OK : BAD, "Disc", disc + (right ? " in " + AppFiles.discDir()
                        : " (expected " + AppFiles.TITLE_ID + ")")));
            }
            final String eboot = AppFiles.checkEboot();
            if (!eboot.isEmpty()) ready = false;
            status.addView(line(eboot.isEmpty() ? OK : BAD, "EBOOT.elf",
                    eboot.isEmpty() ? String.format("%.1f MB", AppFiles.eboot().length() / 1048576.0)
                            : eboot + " (" + AppFiles.eboot() + ")"));
            final File pic = new File(AppFiles.devFlash(), "sys/external/flashATRAC.pic");
            status.addView(line(pic.isFile() ? OK : WARN, "dev_flash", pic.isFile() ? AppFiles.devFlash().getPath()
                    : "no " + pic + " (the game's music and voice need it)"));
            final File update = new File(AppFiles.hdd0(), "game/" + AppFiles.TITLE_ID);
            status.addView(line(update.isDirectory() ? OK : WARN, "Update and DLC (hdd0)", update.isDirectory()
                    ? update.getPath() : "none in " + update + " (the disc version runs without them)"));
        }
        final String driver = AppFiles.driverChoice(this);
        final String bundled = AppFiles.bundledDriverName(this);
        if (AppFiles.DRIVER_SYSTEM.equals(driver)) {
            status.addView(line(WARN, "GPU driver", "the phone's own"));
        } else if (AppFiles.DRIVER_BUNDLED.equals(driver)) {
            status.addView(line(bundled != null ? OK : BAD, "GPU driver", bundled != null ? "bundled Turnip (" + bundled + ")" : "no driver in this APK"));
        } else {
            final boolean there = new File(AppFiles.customDriverDir(), driver).isFile();
            status.addView(line(there ? OK : BAD, "GPU driver", (there ? "" : "missing: ") + new File(AppFiles.customDriverDir(), driver)));
        }
        start.setEnabled(ready);
        final String tail = access ? AppFiles.logTail(14) : null;
        log.setText(tail != null ? tail : "(no log yet)");
    }

    private View line(int color, String what, String detail) {
        final TextView t = text((color == OK ? "✓  " : color == WARN ? "!  " : "✗  ") + what + ": " + detail, 14, color);
        t.setPadding(0, dp(3), 0, dp(3));
        return t;
    }

    private TextView text(String s, int sp, int color) {
        final TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private TextView header(String s) {
        final TextView t = text(s, 16, ACCENT);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(18), 0, dp(6));
        return t;
    }

    private View choice(String label, String[] names, String key, int selected) {
        final LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        final TextView t = text(label, 14, TEXT);
        row.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final Spinner spinner = new Spinner(this);
        final ArrayAdapter<String> adapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, names);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spinner.setAdapter(adapter);
        spinner.setSelection(selected);
        spinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                AppFiles.prefs(LauncherActivity.this).edit().putInt(key, position).apply();
                refresh();
            }

            @Override
            public void onNothingSelected(AdapterView<?> parent) {
            }
        });
        row.addView(spinner);
        return row;
    }

    private View driverChoice() {
        final List<String> values = new ArrayList<>();
        final List<String> names = new ArrayList<>();
        values.add(AppFiles.DRIVER_BUNDLED);
        names.add("Bundled Turnip");
        if (AppFiles.hasFileAccess()) {
            for (File f : AppFiles.customDrivers()) {
                values.add(f.getName());
                names.add("driver/" + f.getName());
            }
        }
        values.add(AppFiles.DRIVER_SYSTEM);
        names.add("Phone's own");
        final String current = AppFiles.driverChoice(this);
        final int at = Math.max(0, values.indexOf(current));
        final LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.addView(text("GPU driver", 14, TEXT), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final Spinner spinner = new Spinner(this);
        final ArrayAdapter<String> adapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, names);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        spinner.setAdapter(adapter);
        spinner.setSelection(at);
        spinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                AppFiles.prefs(LauncherActivity.this).edit().putString("driver", values.get(position)).apply();
                refresh();
            }

            @Override
            public void onNothingSelected(AdapterView<?> parent) {
            }
        });
        row.addView(spinner);
        return row;
    }

    private View toggle(String label, String key, boolean on) {
        final Switch s = new Switch(this);
        s.setText(label);
        s.setTextColor(TEXT);
        s.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        s.setChecked(on);
        s.setPadding(0, dp(6), 0, dp(6));
        s.setOnCheckedChangeListener((b, checked) -> AppFiles.prefs(this).edit().putBoolean(key, checked).apply());
        return s;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
