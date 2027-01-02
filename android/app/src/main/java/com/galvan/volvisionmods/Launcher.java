package com.galvan.volvisionmods;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.util.TypedValue;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebSettings;
import android.webkit.WebView;
import org.json.JSONObject;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Start screen (WebView launcher) for GALVAN Android: locates or imports PC game data
 * (including removable SD cards via getExternalFilesDirs), manages Vulkan drivers
 * (Auto / Bundled Turnip / System / Custom .zip/.so), saves, presets, and launches the game.
 */
public class Launcher extends Activity {
    private static final int PICK_FOLDER = 1, PICK_PACK = 2, PICK_DRIVER = 3, EXPORT_LOG = 4, EXPORT_TEXTS = 5, REPORT_PICTURE = 6;
    /** "Report a problem" goes to the developer's mail, with the log and a picture, from the player's own mail app. */
    static final String REPORT_TO = "xaviersmith1087@gmail.com";
    static final String PREFS = "wdrecomp";
    static final String PREF_RES = "res_mode";     // 540 | 720 | 900 | native
    static final String PREF_PRESET = "gfx_preset"; // low | balanced | high
    static final String PREF_FPS = "fps_cap";      // 30 | 60 | FPS_STEADY
    static final int FPS_STEADY = 45;
    static final String PREF_TOUCH = "touch_mode"; // auto | on | off
    static final String PREF_FPSMETER = "fps_meter"; // boolean
    static final String PREF_WEAK = "weak_phone";     // boolean: the switch "Low-end phone", over preset, resolution and frame rate
    static final String PREF_MEMORY = "memory_rules"; // 3 | 2 | 1, the translator's memory order (SE64_JIT_TSO): only in the test app
    static boolean weak(Activity a) {
        return a.getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean(PREF_WEAK, Gpu.mali(Gpu.name(a)) == Gpu.WEAK);
    }

    private TextView status, helpView;
    private WebView web;
    private Updater updater;
    private ProgressBar bar;
    private Button play, importBtn, packBtn, cancelBtn;
    private Button presetBtn, resBtn, fpsBtn, touchBtn, drvBtn, importDrvBtn, removeDrvBtn, clearJitBtn, copyLogBtn, exportLogBtn;
    private android.os.ParcelFileDescriptor packFd;
    private GameImporter importer;
    private final Handler ui = new Handler(Looper.getMainLooper());

    /** All mounted app-specific game directories (internal + removable SD cards). */
    static List<File> allImportDirs(Activity a) {
        List<File> out = new ArrayList<>();
        File[] ext = a.getExternalFilesDirs(null);
        if (ext != null) {
            for (File f : ext) {
                if (f != null && Environment.MEDIA_MOUNTED.equals(Environment.getExternalStorageState(f))) {
                    out.add(new File(f, "game"));
                }
            }
        }
        if (out.isEmpty()) {
            File def = a.getExternalFilesDir(null);
            if (def != null) out.add(new File(def, "game"));
        }
        return out;
    }

    /** All mounted OBB directories (internal + removable SD cards). */
    static List<File> allObbDirs(Activity a) {
        List<File> out = new ArrayList<>();
        File[] obbs = a.getObbDirs();
        if (obbs != null) {
            for (File f : obbs) {
                if (f != null && Environment.MEDIA_MOUNTED.equals(Environment.getExternalStorageState(f))) {
                    out.add(f);
                }
            }
        }
        return out;
    }

    /** The game's home that players see: Download/Galvan (the same folder as Download/GALVAN, Android does not tell the cases apart). */
    static File downloadHome() { return new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "Galvan"); }
    static boolean allFiles(Activity a) {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return a.checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE) == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }
    static boolean inAppData(File f) { return f != null && f.getAbsolutePath().contains("/Android/data/"); }
    /** The game in Download/Galvan, by its exe: there, or one folder down (Download/Galvan/<any>/Galvan-Win64-Shipping.exe). */
    static File atHome() {
        File h = downloadHome();
        if (GameImporter.installed(h)) return h;
        File[] in = h.listFiles();
        if (in != null) for (File f : in) if (f.isDirectory() && GameImporter.installed(f)) return f;
        return null;
    }
    /** Preferred import destination: Download/Galvan when the app may write there, else the mounted volume with the most free space. */
    static File bestImportDir(Activity a) {
        if (allFiles(a)) { File h = downloadHome(); h.mkdirs(); if (h.isDirectory()) return h; }
        List<File> dirs = allImportDirs(a);
        File best = dirs.get(0);
        long bestFree = GameImporter.freeBytes(best);
        for (int i = 1; i < dirs.size(); i++) {
            File cand = dirs.get(i);
            long free = GameImporter.freeBytes(cand);
            if (free > bestFree) { best = cand; bestFree = free; }
        }
        return best;
    }

    static boolean isSdCard(Activity a, File dir) {
        File[] ext = a.getExternalFilesDirs(null);
        if (ext != null && ext.length > 1) {
            String p = dir.getAbsolutePath();
            for (int i = 1; i < ext.length; i++) {
                if (ext[i] != null && p.startsWith(ext[i].getAbsolutePath())) return true;
            }
        }
        return false;
    }

    /** Locates installed game data across internal storage, removable SD card, and OBB dirs. */
    static File gameDir(Activity a) {
        /* Download/Galvan first (the player's own folder), then one found elsewhere, then the app's own folders (Android/data) */
        String own0 = a.getSharedPreferences(PREFS, MODE_PRIVATE).getString(PREF_FOUND, null);
        if (own0 != null && !inAppData(new File(own0)) && GameImporter.installed(new File(own0))) return new File(own0);
        File home = atHome();
        if (home != null) return home;
        for (File d : allImportDirs(a)) {
            if (GameImporter.installed(d)) return d;
        }
        for (File o : allObbDirs(a)) {
            if (GameImporter.installed(o)) return o;
        }
        String own = a.getSharedPreferences(PREFS, MODE_PRIVATE).getString(PREF_FOUND, null);
        if (own != null && GameImporter.installed(new File(own))) return new File(own);
        return bestImportDir(a);
    }

    /* ---------------- the game found by itself (GameFinder) ---------------- */
    static final String PREF_FOUND = "found_dir", PREF_TOLD = "found_told";
    private boolean finding, wantsAccess, looked;

    /** May this app look through the phone's storage? */
    private boolean access() {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return checkSelfPermission(android.Manifest.permission.READ_EXTERNAL_STORAGE) == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }
    private void askAccess() {
        wantsAccess = true;
        if (Build.VERSION.SDK_INT < 30) { requestPermissions(new String[] { android.Manifest.permission.READ_EXTERNAL_STORAGE, android.Manifest.permission.WRITE_EXTERNAL_STORAGE }, 7); return; }
        try {
            startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {
            try { startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); }
            catch (Exception none) { wantsAccess = false; pickFolder(); }
        }
    }
    @Override public void onRequestPermissionsResult(int code, String[] what, int[] got) {
        super.onRequestPermissionsResult(code, what, got);
        if (code == 7) { wantsAccess = false; if (access()) find(); }
    }
    private List<File> storageRoots() {
        List<File> out = new ArrayList<>();
        out.add(Environment.getExternalStorageDirectory());
        File[] ext = getExternalFilesDirs(null);
        if (ext != null) for (File f : ext) {
            int i = f == null ? -1 : f.getAbsolutePath().indexOf("/Android/");
            File r = i > 0 ? new File(f.getAbsolutePath().substring(0, i)) : null;
            if (r != null && !out.contains(r)) out.add(r);
        }
        return out;
    }
    /** The folder behind Android's own address for it ("primary:Download/GALVAN"). */
    private static File pathOf(Uri tree) {
        try {
            String id = android.provider.DocumentsContract.getTreeDocumentId(tree);
            int i = id.indexOf(':');
            if (i < 0 || !"com.android.externalstorage.documents".equals(tree.getAuthority())) return null;
            File base = "primary".equals(id.substring(0, i)) ? Environment.getExternalStorageDirectory() : new File("/storage", id.substring(0, i));
            File f = i + 1 < id.length() ? new File(base, id.substring(i + 1)) : base;
            return f.isDirectory() ? f : null;
        } catch (Exception e) { return null; }
    }
    /** The pop-up: a small line, a big one, a title, lines, buttons { words, what it does }. */
    private void card(String small, String big, String foot, String title, String[] lines, String[][] buttons, boolean wait) {
        try {
            JSONObject o = new JSONObject();
            o.put("mode", "card"); o.put("small", small); o.put("big", big); o.put("foot", foot); o.put("title", title); o.put("wait", wait);
            org.json.JSONArray l = new org.json.JSONArray(), b = new org.json.JSONArray();
            for (String s : lines) l.put(s);
            for (String[] x : buttons) b.put(new org.json.JSONArray().put(x[0]).put(x[1]));
            o.put("lines", l); o.put("buttons", b);
            js("onCard(" + o + ")");
        } catch (org.json.JSONException ignored) { }
    }
    /** Once, when the start screen is ready. */
    private void firstLook() {
        if (looked || importer != null) return;
        looked = true;
        File g = gameDir(this);
        SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
        if (!GameImporter.installed(g)) find();
        else if (!g.getAbsolutePath().equals(p.getString(PREF_TOLD, ""))) find();       // the first start with it: say so, once
        else if (inAppData(g) && (access() || !p.getBoolean(PREF_HOME_LATER, false))) find();   // in Android/data: the Shipping exe looked for everywhere else first
    }
    private void find() {
        if (finding || importer != null) return;
        final File have = gameDir(this);
        final boolean here = GameImporter.installed(have);
        if (!here && !access()) {
            card(Words.t("FIRST START"), Words.t("GAME FILES"), "GALVAN", Words.t("AUTO DETECT GAME FILES"),
                new String[] { Words.t("The app finds your GALVAN folder by itself."), Words.t("Android asks you once: allow access to all files, then come back.") },
                new String[][] { { Words.t("ALLOW"), "allow" }, { Words.t("CHOOSE FOLDER"), "folder" }, { Words.t("LATER"), "" } }, false);
            return;
        }
        finding = true;
        card(Words.t("AUTO DETECT"), "GALVAN", "", Words.t("FINDING GALVAN GAME FILES"), new String[] { Words.t("Please wait…") }, new String[0][], true);
        new Thread(() -> {
            final long t0 = System.currentTimeMillis();
            GameFinder.Found f;
            if (here && !(inAppData(have) && access())) { f = new GameFinder.Found(); f.game = have; }
            else {
                f = GameFinder.look(storageRoots(), n -> js("onLooking(" + n + ")"));       // by the Shipping exe
                if (here && (f.game == null || inAppData(f.game))) { f = new GameFinder.Found(); f.game = have; }
            }
            long size = 0;
            File[] paks = f.game == null ? null : new File(f.game, "Galvan/Content/Paks").listFiles();
            if (paks != null) for (File x : paks) size += x.length();
            final long left = 1600 - (System.currentTimeMillis() - t0), bytes = size;          // (long enough to be read)
            if (left > 0) try { Thread.sleep(left); } catch (InterruptedException ignored) { }
            Log.i("WDRecomp", "find: " + f.folders + " folders in " + f.millis + " ms, game " + f.game + ", pack " + f.pack + ", archive " + f.archive + ", part " + f.part);
            final GameFinder.Found got = f;
            ui.post(() -> { finding = false; if (!isFinishing() && !isDestroyed()) found(got, bytes); });
        }, "find").start();
    }
    private void found(GameFinder.Found f, long bytes) {
        SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
        if (f.game != null && inAppData(f.game) && p.getBoolean(PREF_HOME_LATER, false)) { refresh(); return; }   // (no other copy; the player said later)
        if (f.game != null && inAppData(f.game)) {          // in Android/data, and no copy of the game anywhere else: Download/Galvan is offered
            p.edit().putString(PREF_TOLD, f.game.getAbsolutePath()).apply();
            refresh();
            if (!allFiles(this)) {
                card(Words.t("GAME FILES"), Words.t("DOWNLOAD/GALVAN"), "GALVAN", Words.t("KEEP THE GAME IN DOWNLOAD/GALVAN?"),
                    new String[] { Words.t("The game is in the app's own folder (Android/data)."), Words.t("Android asks you once: allow access to all files, then come back.") },
                    new String[][] { { Words.t("ALLOW"), "allow" }, { Words.t("PLAY"), "play" }, { Words.t("LATER"), "homelater" } }, false);
                return;
            }
            card(Words.t("GAME FILES"), Words.t("DOWNLOAD/GALVAN"), bytes > 0 ? String.format(Locale.ROOT, "%.1f GB", bytes / 1e9) : "GALVAN", Words.t("MOVE THE GAME TO DOWNLOAD/GALVAN?"),
                new String[] { Words.t("The game is in the app's own folder (Android/data)."), Words.t("It goes to %s. Nothing else is touched.", downloadHome().getAbsolutePath()) },
                new String[][] { { Words.t("MOVE IT"), "movehome" }, { Words.t("PLAY"), "play" }, { Words.t("LATER"), "homelater" } }, false);
            return;
        }
        if (f.game != null) {
            String at = f.game.getAbsolutePath();
            SharedPreferences.Editor e = p.edit().putString(PREF_TOLD, at);
            if (!at.contains("/Android/")) e.putString(PREF_FOUND, at);
            e.apply();
            refresh();
            card(Words.t("AUTO DETECTED ✓"), Words.t("FILES FOUND"), bytes > 0 ? String.format(Locale.ROOT, "%.1f GB", bytes / 1e9) : "GALVAN", Words.t("YOU CAN PLAY NOW"),
                new String[] { at }, new String[][] { { Words.t("PLAY"), "play" }, { Words.t("OK"), "" } }, false);
            return;
        }
        List<String> lines = new ArrayList<>();
        List<String[]> buttons = new ArrayList<>();
        if (f.pack != null) {
            packFound = f.pack;
            lines.add(Words.t("A game pack is here: %s", f.pack.getName()));
            buttons.add(new String[] { Words.t("UNPACK IT"), "unpack" });
        } else {
            lines.add(Words.t("Please check your game folder."));
            if (f.part != null) {
                lines.add(Words.t("Files are missing in %s:", f.part.getName()));
                for (String m : f.missing) lines.add(m.startsWith("Engine/") ? Words.t("the Engine folder") : m.substring(m.lastIndexOf('/') + 1));
            } else if (f.archive != null) lines.add(Words.t("Unpack this file first: %s", f.archive.getName()));
            else lines.add(Words.t("It has the folders Engine and Galvan in it. Put it into Download, then try again."));
            buttons.add(new String[] { Words.t("TRY AGAIN"), "find" });
        }
        buttons.add(new String[] { Words.t("CHOOSE FOLDER"), "folder" });
        buttons.add(new String[] { Words.t("LATER"), "" });
        status.setText(Words.t("Game not found. Please check your game folder"));
        card(Words.t("AUTO DETECT"), Words.t(f.pack != null ? "PACK FOUND" : "GAME NOT FOUND"), "GALVAN", Words.t(f.pack != null ? "UNPACK THE GAME?" : "GAME NOT FOUND"),
            lines.toArray(new String[0]), buttons.toArray(new String[0][]), false);
    }
    private File packFound;

    /* The game loose in a shared folder (Download, Documents, the storage itself): there it closes by itself at start, after the
     * graphics start (0.3.27 and 0.3.29 logs; moved into a folder of its own, the same phone played). */
    static boolean loose(File root) {
        if (root == null) return false;
        String n = root.getName().toLowerCase(Locale.ROOT);
        File up = root.getParentFile();
        return n.equals("download") || n.equals("downloads") || n.equals("documents") || n.equals("0")
            || (up != null && up.getName().equals("emulated"));
    }
    /** When the game is loose, the card that moves it. True when the card is shown (the game does not start now). */
    private boolean askMove() {
        /* off since the 0.3.29 test: the Samsung's game still closed after the move (its packed files were the reason), so players
         * are not asked to move folders. The game is found by its exe wherever it is. */
        if (!ASK_MOVE) return false;
        File g = gameDir(this);
        if (!loose(g)) return false;
        card(Words.t("GAME FILES"), Words.t("MOVE THE GAME"), "GALVAN", Words.t("MOVE THE GAME INTO ITS OWN FOLDER?"),
            new String[] { Words.t("The game is loose in %s. It closes by itself there.", g.getName()),
                           Words.t("The Engine and Galvan folders go into %s. Nothing else is touched.", g.getName() + "/" + MOVE_TO) },
            new String[][] { { Words.t("MOVE IT"), "move" }, { Words.t("PLAY ANYWAY"), "playanyway" }, { Words.t("LATER"), "" } }, false);
        return true;
    }
    static final String MOVE_TO = "GALVAN Game";
    static final boolean ASK_MOVE = false;
    /* Both folders renamed on the same storage: instant, nothing copied. */
    private void moveGame() {
        File g = gameDir(this);
        if (!loose(g)) return;
        File to = new File(g, MOVE_TO);
        File engine = null, galvan = null;
        File[] list = g.listFiles();
        if (list != null) for (File f : list) {
            if (f.isDirectory() && f.getName().equalsIgnoreCase("Engine")) engine = f;
            if (f.isDirectory() && f.getName().equalsIgnoreCase("Galvan")) galvan = f;
        }
        boolean ok = galvan != null && (to.isDirectory() || to.mkdirs());
        if (ok && engine != null) ok = engine.renameTo(new File(to, engine.getName()));
        if (ok) ok = galvan.renameTo(new File(to, galvan.getName()));
        Log.i("WDRecomp", "move game " + g + " -> " + to + ": " + ok);
        if (ok && GameImporter.installed(to)) {
            getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(PREF_FOUND, to.getAbsolutePath()).putString(PREF_TOLD, to.getAbsolutePath()).apply();
            refresh();
            card(Words.t("GAME FILES"), Words.t("MOVED ✓"), "GALVAN", Words.t("YOU CAN PLAY NOW"), new String[] { to.getAbsolutePath() },
                new String[][] { { Words.t("PLAY"), "play" }, { Words.t("OK"), "" } }, false);
        } else {
            card(Words.t("GAME FILES"), Words.t("NOT MOVED"), "GALVAN", Words.t("PLEASE MOVE IT YOURSELF"),
                new String[] { Words.t("Make a folder called %s in %s, and move Engine and Galvan into it.", MOVE_TO, g.getName()) },
                new String[][] { { Words.t("TRY AGAIN"), "find" }, { Words.t("OK"), "" } }, false);
        }
    }

    static final String PREF_HOME_LATER = "home_later";
    private volatile boolean movingHome;
    /* The game from Android/data to Download/Galvan: each folder renamed where Android lets it (instant), else file by file, each file
     * copied and then deleted, so that no more room is needed than the biggest file. */
    private void moveHome() {
        final File from = gameDir(this), to = downloadHome();
        if (movingHome || !inAppData(from) || !GameImporter.installed(from) || !allFiles(this)) return;
        movingHome = true;
        card(Words.t("GAME FILES"), Words.t("MOVING"), "GALVAN", Words.t("MOVING THE GAME TO DOWNLOAD/GALVAN"), new String[] { Words.t("Please wait…") }, new String[0][], true);
        new Thread(() -> {
            String why = null;
            long[] all = { 0, 0 }; long[] biggest = { 0 };
            sizeOf(from, all, biggest);
            final boolean sd = isSdCard(this, from);
            to.mkdirs();
            long free = GameImporter.freeBytes(to);
            if (!to.isDirectory()) why = "no folder";
            else if (free < (sd ? all[0] : biggest[0]) + 200_000_000L)
                why = Words.t("%.1f GB more free space is needed.", ((sd ? all[0] : biggest[0]) + 200_000_000L - free) / 1e9);
            final long total = all[0];
            final long[] done = { 0 }; final int[] shown = { -1 };
            if (why == null) {
                File[] list = from.listFiles();
                if (list != null) for (File c : list) {
                    if (!move(c, new File(to, c.getName()), done, total, shown)) { why = Words.t("%s could not be moved.", c.getName()); break; }
                }
            }
            final String err = why;
            Log.i("WDRecomp", "move home " + from + " -> " + to + ": " + (err == null ? "ok" : err));
            ui.post(() -> {
                movingHome = false;
                if (isFinishing() || isDestroyed()) return;
                File got = atHome();
                if (err == null && got != null) {
                    from.delete();
                    getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(PREF_FOUND, got.getAbsolutePath()).putString(PREF_TOLD, got.getAbsolutePath()).apply();
                    refresh();
                    card(Words.t("GAME FILES"), Words.t("MOVED ✓"), "GALVAN", Words.t("YOU CAN PLAY NOW"), new String[] { got.getAbsolutePath() },
                        new String[][] { { Words.t("PLAY"), "play" }, { Words.t("OK"), "" } }, false);
                } else {
                    refresh();
                    card(Words.t("GAME FILES"), Words.t("NOT MOVED"), "GALVAN", Words.t("THE GAME STAYS WHERE IT IS"),
                        new String[] { err == null ? Words.t("Please check your game folder.") : err, Words.t("The files that moved already are in %s.", to.getAbsolutePath()) },
                        new String[][] { { Words.t("TRY AGAIN"), "movehome" }, { Words.t("OK"), "" } }, false);
                }
            });
        }, "move-home").start();
    }
    private static void sizeOf(File f, long[] all, long[] biggest) {
        File[] in = f.listFiles();
        if (in == null) { all[0] += f.length(); biggest[0] = Math.max(biggest[0], f.length()); return; }
        for (File c : in) sizeOf(c, all, biggest);
    }
    private boolean move(File from, File to, long[] done, long total, int[] shown) {
        if (from.isDirectory()) {
            if (!to.exists() && from.renameTo(to)) { long[] a = { 0, 0 }, b = { 0 }; sizeOf(to, a, b); done[0] += a[0]; tell(done, total, shown); return true; }
            if (!to.isDirectory() && !to.mkdirs()) return false;
            File[] in = from.listFiles();
            if (in != null) for (File c : in) if (!move(c, new File(to, c.getName()), done, total, shown)) return false;
            from.delete();
            return true;
        }
        final long n = from.length();
        if (to.exists() && to.length() == n) { from.delete(); done[0] += n; tell(done, total, shown); return true; }     // (moved before)
        if (from.renameTo(to)) { done[0] += n; tell(done, total, shown); return true; }
        File part = new File(to.getParentFile(), to.getName() + ".part");
        try (java.nio.channels.FileChannel in = new FileInputStream(from).getChannel(); java.nio.channels.FileChannel out = new FileOutputStream(part).getChannel()) {
            long at = 0;
            while (at < n) { long k = in.transferTo(at, Math.min(64L << 20, n - at), out); if (k <= 0) break; at += k; done[0] += k; tell(done, total, shown); }
            if (at != n) return false;
        } catch (java.io.IOException e) { Log.w("WDRecomp", "move " + from + ": " + e); part.delete(); return false; }
        if (!part.renameTo(to)) { part.delete(); return false; }
        return from.delete() || true;
    }
    private void tell(long[] done, long total, int[] shown) {
        final int pc = total > 0 ? (int) (done[0] * 100 / total) : 0;
        if (pc == shown[0]) return;
        shown[0] = pc;
        ui.post(() -> card(Words.t("GAME FILES"), pc + "%", "GALVAN", Words.t("MOVING THE GAME TO DOWNLOAD/GALVAN"),
            new String[] { String.format(Locale.ROOT, "%.1f / %.1f GB", done[0] / 1e9, total / 1e9) }, new String[0][], true));
    }

    /** Accessible save directory in Android/media/<pkg>/saves with .nomedia (falls back to userDir/steam_saves). */
    @SuppressWarnings("deprecation")
    static File saveDir(Activity a) {
        File[] media = a.getExternalMediaDirs();
        if (media != null && media.length > 0 && media[0] != null
                && Environment.MEDIA_MOUNTED.equals(Environment.getExternalStorageState(media[0]))) {
            File s = new File(media[0], "saves");
            s.mkdirs();
            try { new File(media[0], ".nomedia").createNewFile(); } catch (Exception ignored) { }
            return s;
        }
        File fallback = new File(userDir(a), "steam_saves");
        fallback.mkdirs();
        return fallback;
    }

    static File userDir(Activity a) { return new File(a.getExternalFilesDir(null), "user"); }
    static File jitCacheDir(Activity a) { return new File(userDir(a), "jit_cache"); }

    private int dp(int v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }

    private static long dirSize(File f) {
        if (f == null || !f.exists()) return 0L;
        if (f.isFile()) return f.length();
        File[] list = f.listFiles();
        if (list == null) return 0L;
        long s = 0L;
        for (File c : list) s += dirSize(c);
        return s;
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        File[] list = f.listFiles();
        if (list != null) for (File c : list) deleteRecursive(c);
        f.delete();
    }

    private String driverLabel(SharedPreferences p) {
        String mode = p.getString(VulkanDriverManager.PREF_DRIVER_MODE, "auto");
        if ("turnip".equals(mode)) return getString(R.string.drv_turnip);
        if ("system".equals(mode)) return getString(R.string.drv_system);
        VulkanDriverManager.CustomDriver cd = VulkanDriverManager.findSelected(this, p);
        if (cd != null) return getString(R.string.drv_custom, cd.name);
        return getString(R.string.drv_auto);
    }

    private boolean isLowRamDevice() {
        android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
        if (am == null) return false;
        android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        return mi.totalMem > 0L && mi.totalMem <= (9L << 30);
    }

    /** The start settings fit the phone: fewer than 4 fast cores, little memory or a small Mali: 540p and the low preset. */
    private static int strong = -1;
    private boolean isStrong() {
        if (strong >= 0) return strong == 1;
        long lo = Long.MAX_VALUE;
        List<Long> f = new ArrayList<>();
        for (int i = 0; i < 16; i++) {
            try { f.add(Long.parseLong(readSmallFile(new File("/sys/devices/system/cpu/cpu" + i + "/cpufreq/cpuinfo_max_freq")))); } catch (NumberFormatException e) { break; }
            lo = Math.min(lo, f.get(i));
        }
        int fast = 0;
        for (long v : f) if (v > lo) fast++;
        android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
        ((android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE)).getMemoryInfo(mi);
        strong = (f.isEmpty() || fast >= 4) && mi.totalMem > (65L << 30) / 10 && Gpu.mali(Gpu.name(this)) < Gpu.MID ? 1 : 0;
        return strong == 1;
    }
    private String defaultPreset() { return isStrong() ? "balanced" : "low"; }
    private int defaultFps() { return FPS_STEADY; }
    private String defaultRes() { return isStrong() ? "720" : "540"; }

    private void updateSettingButtons() {
        SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);

        String preset = p.getString(PREF_PRESET, defaultPreset());
        int pStr = R.string.preset_low;
        if ("balanced".equals(preset)) pStr = R.string.preset_balanced;
        else if ("high".equals(preset)) pStr = R.string.preset_high;
        presetBtn.setText(getString(R.string.setting_preset, getString(pStr)));

        String res = p.getString(PREF_RES, defaultRes());
        int resStr = R.string.res_720p;
        if ("540".equals(res)) resStr = R.string.res_540p;
        else if ("900".equals(res)) resStr = R.string.res_900p;
        else if ("1080".equals(res)) resStr = R.string.res_1080p;
        else if ("native".equals(res)) resStr = R.string.res_native;
        resBtn.setText(getString(R.string.setting_res, getString(resStr)));

        int fps = p.getInt(PREF_FPS, defaultFps());
        fpsBtn.setText(getString(R.string.setting_fps, getString(fps == 30 ? R.string.fps_30 : fps == FPS_STEADY ? R.string.fps_steady : R.string.fps_60)));

        String touch = p.getString(PREF_TOUCH, "auto");
        int tStr = R.string.touch_auto;
        if ("on".equals(touch)) tStr = R.string.touch_on;
        else if ("off".equals(touch)) tStr = R.string.touch_off;
        touchBtn.setText(getString(R.string.setting_touch, getString(tStr)));

        drvBtn.setText(getString(R.string.setting_driver, driverLabel(p)));
        VulkanDriverManager.CustomDriver selCustom = VulkanDriverManager.findSelected(this, p);
        removeDrvBtn.setVisibility(selCustom != null ? View.VISIBLE : View.GONE);
        pushState();
    }

    private void cycleDriver() {
        SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
        List<String> modes = new ArrayList<>();
        modes.add("auto");
        modes.add("turnip");
        modes.add("system");
        for (VulkanDriverManager.CustomDriver d : VulkanDriverManager.list(this)) {
            modes.add("custom:" + d.id);
        }
        String cur = p.getString(VulkanDriverManager.PREF_DRIVER_MODE, "auto");
        int idx = modes.indexOf(cur);
        String next = modes.get((idx + 1) % modes.size());
        p.edit().putString(VulkanDriverManager.PREF_DRIVER_MODE, next).apply();
        updateSettingButtons();
    }

    private void updateJitCacheButton() {
        if (clearJitBtn == null) return;
        File u = userDir(this);
        long bytes = dirSize(jitCacheDir(this))
                + dirSize(new File(u, "dxvk_cache"))
                + dirSize(new File(u, "mesa_cache"))
                + dirSize(new File(getCacheDir(), "mesa_cache"))
                + dirSize(new File(u, "app_process64.dxvk-cache"))
                + dirSize(new File(u, "vk_pipeline.cache")) + dirSize(new File(u, "vk_pipeline_nep.cache"));
        String sz = bytes <= 0L
                ? getString(R.string.status_jit_cache_empty)
                : String.format(Locale.ROOT, "%.1f MB", bytes / (1024.0 * 1024.0));
        clearJitBtn.setText(getString(R.string.btn_clear_jit_cache, sz));
        clearJitBtn.setEnabled(bytes > 0L);
        pushState();
    }

    private String readSmallFile(File f) {
        if (!f.isFile()) return "";
        try (FileInputStream fis = new FileInputStream(f)) {
            byte[] b = new byte[(int) Math.min(f.length(), 4096)];
            int n = fis.read(b);
            return n > 0 ? new String(b, 0, n, StandardCharsets.UTF_8).trim() : "";
        } catch (Exception e) {
            return "";
        }
    }

    private void appendDiagnosticHeader(StringBuilder sb) {
        SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
        sb.append("=== GALVAN Android Diagnostic Header ===\n");
        boolean hasAot = WdActivity.hasBundledAot(this);
        sb.append("App: v").append(BuildConfig.VERSION_NAME)
          .append(" (code ").append(BuildConfig.VERSION_CODE)
          .append(hasAot ? ", ARM64 AOT + Lazy JIT wdjit-v2" : (BuildConfig.LAZY_JIT ? ", Lazy JIT wdjit-v2" : ", AOT")).append(")\n");
        sb.append("Device: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL)
          .append(" (Android ").append(Build.VERSION.RELEASE).append(" / API ").append(Build.VERSION.SDK_INT);
        if (Build.VERSION.SDK_INT >= 31 && Build.SOC_MODEL != null && !Build.SOC_MODEL.isEmpty()) {
            sb.append(" / SoC ").append(Build.SOC_MODEL);
        }
        sb.append(")\n");
        sb.append("Launcher Settings: res=").append(p.getString(PREF_RES, defaultRes()))
          .append(" preset=").append(p.getString(PREF_PRESET, defaultPreset()))
          .append(" fps=").append(p.getInt(PREF_FPS, defaultFps()) == FPS_STEADY ? "steady" : String.valueOf(p.getInt(PREF_FPS, defaultFps())))
          .append(" framegen=").append(FrameGen.label(this))
          .append(" driver=").append(p.getString(VulkanDriverManager.PREF_DRIVER_MODE, "auto"))
          .append(" weak=").append(weak(this))
          .append(" touch=").append(p.getString(PREF_TOUCH, "auto")).append('\n');
        VulkanDriverManager.CustomDriver cd = VulkanDriverManager.findSelected(this, p);
        if (cd != null) {
            sb.append("Custom Vulkan Driver: ").append(cd.name).append(" (").append(cd.dirPath).append('/').append(cd.libName).append(")\n");
        }
        String lastDiag = readSmallFile(new File(userDir(this), "last_diag.txt"));
        if (!lastDiag.isEmpty()) {
            sb.append(lastDiag).append('\n');
        } else {
            String gpuModel = readSmallFile(new File("/sys/class/kgsl/kgsl-3d0/gpu_model"));
            if (!gpuModel.isEmpty()) sb.append("GPU: ").append(gpuModel).append('\n');
        }
        sb.append("GameDir: ").append(gameDir(this).getAbsolutePath()).append('\n');
        sb.append("=================================================\n");
    }

    private void appendTailFiltered(StringBuilder sb, File f, long maxBytes, String tag) {
        if (!f.isFile()) { sb.append("(not present)\n"); return; }
        long len = f.length();
        if (len <= 0L) { sb.append("(empty)\n"); return; }
        try (java.io.RandomAccessFile raf = new java.io.RandomAccessFile(f, "r")) {
            int cap = (int) Math.min(len, maxBytes);
            if (len > cap) {
                raf.seek(len - cap);
                sb.append("[").append(tag).append("] truncated first ").append((len - cap) / 1024L).append(" KB of ").append(f.getName()).append('\n');
            }
            byte[] buf = new byte[cap];
            raf.readFully(buf);
            String text = new String(buf, StandardCharsets.UTF_8);
            String[] lines = text.split("\n");
            int start = len > cap && lines.length > 1 ? 1 : 0;
            int suppressed = 0;
            for (int i = start; i < lines.length; i++) {
                String line = lines[i];
                /* Collapse repetitive teardown/DXGI query spam so real errors stay visible */
                if (!line.startsWith("[wd-start] ") && (line.contains("Unknown interface query") || line.contains("DeleteCriticalSection")
                        || line.contains("VirtualFree") || line.startsWith("warn:  hp: fence sync"))) {
                    suppressed++;
                    continue;
                }
                sb.append(line).append('\n');
            }
            if (suppressed > 0) sb.append("[").append(tag).append("] filtered ").append(suppressed).append(" noisy lines\n");
        } catch (Exception e) {
            sb.append("[").append(tag).append("] read error (").append(f.getName()).append("): ").append(e.getMessage()).append('\n');
        }
    }

    private void copyRuntimeLog() {
        StringBuilder sb = new StringBuilder();
        appendDiagnosticHeader(sb);
        LastExits.append(sb, this);
        File logFile = new File(userDir(this), "runtime.log");
        boolean hasLog = logFile.isFile() && logFile.length() > 0L;
        if (hasLog) {
            appendTailFiltered(sb, logFile, 256L * 1024L, "copy-log");
        }
        File skinLog = new File(userDir(this), "skin.log");           // what the Ben's model mod put in place (Mods.skinPacks)
        if (skinLog.isFile() && skinLog.length() > 0L) sb.append("\n--- Ben's model ---\n").append(readSmallFile(skinLog)).append('\n');
        File errFile = new File(userDir(this), "stderr.log");
        if (errFile.isFile() && errFile.length() > 0L) {
            String errTail = readSmallFile(errFile);
            if (!errTail.isEmpty()) {
                sb.append("\n--- stderr / JIT ---\n").append(errTail).append('\n');
            }
        }
        String out = sb.toString();
        ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("wd-runtime.log", out));
            if (hasLog) status.setText(getString(R.string.status_log_copied, Math.max(1, out.length() / 1024)));
            else status.setText(R.string.status_log_empty);
        }
    }

    private String buildExportLog() {
        StringBuilder sb = new StringBuilder(65536);
        appendDiagnosticHeader(sb);
        LastExits.append(sb, this);
        File u = userDir(this);
        sb.append("\n=== runtime.log ===\n");
        appendTailFiltered(sb, new File(u, "runtime.log"), 2L * 1024L * 1024L, "export-log");

        File errFile = new File(u, "stderr.log");
        if (errFile.isFile() && errFile.length() > 0L) {
            sb.append("\n=== stderr.log ===\n");
            appendTailFiltered(sb, errFile, 512L * 1024L, "export-log");
        }

        File[] extras = u.listFiles((dir, name) -> {
            String lo = name.toLowerCase(Locale.US);
            return lo.startsWith("crash") || lo.startsWith("stopdump") || lo.startsWith("port-last-trap")
                    || lo.endsWith("_d3d11.log") || lo.endsWith(".dmp.txt");
        });
        if (extras != null && extras.length > 0) {
            java.util.Arrays.sort(extras, (a, b) -> Long.compare(b.lastModified(), a.lastModified()));
            int count = Math.min(extras.length, 4);
            for (int i = 0; i < count; i++) {
                if (!extras[i].isFile() || extras[i].length() <= 0L) continue;
                sb.append("\n=== ").append(extras[i].getName()).append(" ===\n");
                appendTailFiltered(sb, extras[i], 256L * 1024L, "export-log");
            }
        }

        /* The game's own Unreal log, when it writes one: it says why the game chose to quit (a TerminateProcess with no message
         * box, 0.3.24's log on an Adreno 840). */
        File ue = new File(u, "C/Users/Player/AppData/Local/Galvan/Saved/Logs");
        File[] ueLogs = ue.listFiles((dir, name) -> name.toLowerCase(Locale.US).endsWith(".log"));
        if (ueLogs != null && ueLogs.length > 0) {
            java.util.Arrays.sort(ueLogs, (a, b) -> Long.compare(b.lastModified(), a.lastModified()));
            if (ueLogs[0].isFile() && ueLogs[0].length() > 0L) {
                sb.append("\n=== the game's own log: ").append(ueLogs[0].getName()).append(" ===\n");
                appendTailFiltered(sb, ueLogs[0], 256L * 1024L, "export-log");
            }
        }

        sb.append("\n=== logcat (recent process lines) ===\n");
        try {
            Process proc = new ProcessBuilder("logcat", "-d", "-t", "200", "--pid=" + android.os.Process.myPid())
                    .redirectErrorStream(true).start();
            try (BufferedReader br = new BufferedReader(new InputStreamReader(proc.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                int totalChars = 0;
                while ((line = br.readLine()) != null && totalChars < 65536) {
                    sb.append(line).append('\n');
                    totalChars += line.length() + 1;
                }
            }
            proc.destroy();
        } catch (Exception e) {
            sb.append("(logcat unavailable: ").append(e.getMessage()).append(")\n");
        }
        return sb.toString();
    }

    /** What runtime/src/game_text.c and game_look.c wrote while the game ran, as one file: for translating the game. */
    private void exportTexts() {
        if (!new File(saveDir(this), "game_texts.txt").exists()) { status.setText(Words.t("Play the game for some minutes first, then try again")); return; }
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("text/plain");
        i.putExtra(Intent.EXTRA_TITLE, "galvan-texts.txt");
        try { startActivityForResult(i, EXPORT_TEXTS); }
        catch (Exception e) { status.setText(getString(R.string.status_log_export_failed, String.valueOf(e.getMessage()))); }
    }
    private void writeTexts(Uri uri) {
        new Thread(() -> {
            try (java.io.OutputStream o = getContentResolver().openOutputStream(uri, "wt")) {
                if (o == null) throw new java.io.IOException("no file");
                long all = 0;
                for (String n : new String[] { "game_texts.txt", "game_look.txt" }) {
                    File f = new File(saveDir(this), n);
                    if (!f.exists()) continue;
                    o.write(("==== " + n + "\n").getBytes(StandardCharsets.UTF_8));
                    byte[] b = new byte[1 << 16];
                    try (java.io.InputStream in = new java.io.FileInputStream(f)) { for (int k; (k = in.read(b)) > 0; all += k) o.write(b, 0, k); }
                }
                final int kb = (int) Math.max(1, all >> 10);
                ui.post(() -> status.setText(getString(R.string.status_log_exported, kb)));
            } catch (Exception e) {
                ui.post(() -> status.setText(getString(R.string.status_log_export_failed, String.valueOf(e.getMessage()))));
            }
        }, "texts").start();
    }

    private void exportRuntimeLog() {
        String ts = new java.text.SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new java.util.Date());
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("text/plain");
        i.putExtra(Intent.EXTRA_TITLE, "wd-log-" + ts + ".txt");
        try {
            startActivityForResult(i, EXPORT_LOG);
        } catch (Exception e) {
            status.setText(getString(R.string.status_log_export_failed, String.valueOf(e.getMessage())));
        }
    }

    @Override protected void attachBaseContext(android.content.Context c) { super.attachBaseContext(Words.wrap(c)); Words.load(c); }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        if (!isTaskRoot() && Intent.ACTION_MAIN.equals(getIntent().getAction())
                && getIntent().hasCategory(Intent.CATEGORY_LAUNCHER)) {
            finish();
            return;
        }
        for (File d : allImportDirs(this)) d.mkdirs();
        userDir(this).mkdirs();
        saveDir(this);
        SharedPreferences sp = getSharedPreferences(PREFS, MODE_PRIVATE);
        if (!sp.getBoolean("steady_offered", false)) {      /* once, since 0.1.9: the even rate is the usual setting */
            SharedPreferences.Editor e = sp.edit().putBoolean("steady_offered", true);
            if (sp.getInt(PREF_FPS, FPS_STEADY) == 60) e.putInt(PREF_FPS, FPS_STEADY);
            e.apply();
        }

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(28), dp(22), dp(28), dp(22));
        col.setBackgroundColor(Color.rgb(12, 16, 22));

        TextView title = new TextView(this);
        title.setText(R.string.app_name);
        title.setTextColor(Color.rgb(0, 200, 232));
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 32);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        col.addView(title);

        TextView sub = new TextView(this);
        sub.setText(getString((!BuildConfig.LAZY_JIT || WdActivity.hasBundledAot(this)) ? R.string.subtitle_aot : R.string.subtitle_lazy, BuildConfig.VERSION_NAME));
        sub.setTextColor(Color.rgb(164, 180, 192));
        sub.setPadding(0, 0, 0, dp(14));
        col.addView(sub);

        status = new TextView(this) {
            @Override public void setText(CharSequence t, BufferType bt) {
                super.setText(t, bt);
                pushStatus(t == null ? "" : t.toString());
            }
        };
        status.setTextColor(Color.rgb(236, 232, 228));
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        status.setPadding(0, 0, 0, dp(8));
        col.addView(status);

        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal) {
            @Override public synchronized void setProgress(int p) { super.setProgress(p); js("onProgress(" + p + ")"); }
            @Override public void setVisibility(int v) { super.setVisibility(v); js("onBusy(" + (v == View.VISIBLE) + ")"); }
        };
        bar.setMax(1000);
        bar.setVisibility(View.GONE);
        col.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(14)));

        LinearLayout.LayoutParams wp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(0, dp(8), 0, 0);
        play = new Button(this);
        play.setText(R.string.btn_play);
        play.setOnClickListener(v -> startGame());
        importBtn = new Button(this);
        importBtn.setText(R.string.btn_import_folder);
        importBtn.setOnClickListener(v -> pickFolder());
        packBtn = new Button(this);
        packBtn.setText(R.string.btn_import_pack);
        packBtn.setOnClickListener(v -> pickPack());
        cancelBtn = new Button(this);
        cancelBtn.setText(R.string.btn_cancel);
        cancelBtn.setVisibility(View.GONE);
        cancelBtn.setOnClickListener(v -> { if (importer != null) importer.cancel(); });
        row.addView(play, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.8f));
        row.addView(importBtn, wp);
        row.addView(packBtn, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.2f));
        row.addView(cancelBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT));
        col.addView(row);

        LinearLayout settingsRow1 = new LinearLayout(this);
        settingsRow1.setOrientation(LinearLayout.HORIZONTAL);
        settingsRow1.setPadding(0, dp(8), 0, 0);
        presetBtn = new Button(this);
        presetBtn.setOnClickListener(v -> {
            SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
            String cur = p.getString(PREF_PRESET, defaultPreset());
            String next = "low".equals(cur) ? "balanced" : "balanced".equals(cur) ? "high" : "low";
            p.edit().putString(PREF_PRESET, next).apply();
            updateSettingButtons();
        });
        resBtn = new Button(this);
        resBtn.setOnClickListener(v -> {
            SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
            String cur = p.getString(PREF_RES, defaultRes());
            String next = "720".equals(cur) ? "900" : "900".equals(cur) ? "1080" : "1080".equals(cur) ? "native" : "native".equals(cur) ? "540" : "720";
            p.edit().putString(PREF_RES, next).apply();
            updateSettingButtons();
        });
        fpsBtn = new Button(this);
        fpsBtn.setOnClickListener(v -> {
            SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
            int now = p.getInt(PREF_FPS, defaultFps()), next = now == 60 ? FPS_STEADY : now == FPS_STEADY ? 30 : 60;
            p.edit().putInt(PREF_FPS, next).apply();
            updateSettingButtons();
        });
        settingsRow1.addView(presetBtn, wp);
        settingsRow1.addView(resBtn, wp);
        settingsRow1.addView(fpsBtn, wp);
        col.addView(settingsRow1);

        LinearLayout settingsRow2 = new LinearLayout(this);
        settingsRow2.setOrientation(LinearLayout.HORIZONTAL);
        settingsRow2.setPadding(0, dp(6), 0, 0);
        drvBtn = new Button(this);
        drvBtn.setOnClickListener(v -> cycleDriver());
        importDrvBtn = new Button(this);
        importDrvBtn.setText(R.string.btn_import_driver);
        importDrvBtn.setOnClickListener(v -> pickDriver());
        removeDrvBtn = new Button(this);
        removeDrvBtn.setText(R.string.btn_remove_driver);
        removeDrvBtn.setOnClickListener(v -> {
            SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
            VulkanDriverManager.CustomDriver cd = VulkanDriverManager.findSelected(this, p);
            if (cd != null) {
                VulkanDriverManager.remove(this, cd.id);
                p.edit().putString(VulkanDriverManager.PREF_DRIVER_MODE, "auto").apply();
                updateSettingButtons();
                status.setText(R.string.drv_removed);
            }
        });
        touchBtn = new Button(this);
        touchBtn.setOnClickListener(v -> {
            SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
            String cur = p.getString(PREF_TOUCH, "auto");
            String next = "auto".equals(cur) ? "on" : "on".equals(cur) ? "off" : "auto";
            p.edit().putString(PREF_TOUCH, next).apply();
            updateSettingButtons();
        });
        settingsRow2.addView(drvBtn, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.3f));
        settingsRow2.addView(importDrvBtn, wp);
        settingsRow2.addView(removeDrvBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT));
        settingsRow2.addView(touchBtn, wp);
        col.addView(settingsRow2);
        updateSettingButtons();

        LinearLayout toolsRow = new LinearLayout(this);
        toolsRow.setOrientation(LinearLayout.HORIZONTAL);
        toolsRow.setPadding(0, dp(6), 0, 0);
        if (BuildConfig.LAZY_JIT) {
            clearJitBtn = new Button(this);
            clearJitBtn.setOnClickListener(v -> {
                File u = userDir(this);
                deleteRecursive(jitCacheDir(this));
                deleteRecursive(new File(u, "dxvk_cache"));
                deleteRecursive(new File(u, "mesa_cache"));
                deleteRecursive(new File(getCacheDir(), "mesa_cache"));
                new File(u, "app_process64.dxvk-cache").delete();
                new File(u, "vk_pipeline.cache").delete();
                new File(u, "vk_pipeline_nep.cache").delete();
                updateJitCacheButton();
                status.setText(R.string.status_jit_cache_cleared);
            });
            toolsRow.addView(clearJitBtn, wp);
            updateJitCacheButton();
        }
        copyLogBtn = new Button(this);
        copyLogBtn.setText(R.string.btn_copy_log);
        copyLogBtn.setOnClickListener(v -> copyRuntimeLog());
        toolsRow.addView(copyLogBtn, wp);
        exportLogBtn = new Button(this);
        exportLogBtn.setText(R.string.btn_export_log);
        exportLogBtn.setOnClickListener(v -> exportRuntimeLog());
        toolsRow.addView(exportLogBtn, wp);
        col.addView(toolsRow);

        helpView = new TextView(this);
        helpView.setTextColor(Color.rgb(148, 164, 176));
        helpView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        helpView.setPadding(0, dp(14), 0, 0);
        col.addView(helpView);

        ScrollView sv = new ScrollView(this);
        sv.setFillViewport(true);
        sv.setBackgroundColor(Color.rgb(12, 16, 22));
        sv.addView(col);
        setupWeb();
        refresh();
        if (getIntent().getBooleanExtra("autostart", false) && GameImporter.installed(gameDir(this))) {
            startGame();
        }
    }

    /* ---------------- WebView launcher ---------------- */
    private void js(String code) {
        final WebView w = web;
        if (w == null) return;
        w.post(() -> w.evaluateJavascript(code, null));
    }

    private void pushStatus(String t) { js("onStatus(" + JSONObject.quote(t) + ")"); }

    private void pushState() { if (web != null) js("setState(" + stateJson() + ")"); }

    private String cacheSizeLabel() {
        File u = userDir(this);
        long bytes = dirSize(jitCacheDir(this)) + dirSize(new File(u, "dxvk_cache")) + dirSize(new File(u, "mesa_cache"))
                + dirSize(new File(getCacheDir(), "mesa_cache")) + dirSize(new File(u, "app_process64.dxvk-cache"))
                + dirSize(new File(u, "vk_pipeline.cache")) + dirSize(new File(u, "vk_pipeline_nep.cache"));
        return bytes <= 0L ? "EMPTY" : String.format(Locale.ROOT, "%.1f MB", bytes / (1024.0 * 1024.0));
    }

    private String stateJson() {
        try {
            SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
            JSONObject o = new JSONObject();
            File g = gameDir(this);
            o.put("found", GameImporter.installed(g));
            o.put("path", g.getAbsolutePath());
            String res = p.getString(PREF_RES, defaultRes());
            o.put("res", "native".equals(res) ? "Native" : res + "p");
            String pre = p.getString(PREF_PRESET, defaultPreset());
            o.put("preset", pre.substring(0, 1).toUpperCase(Locale.ROOT) + pre.substring(1));
            o.put("fg", FrameGen.on(this) ? "On · " + FrameGen.label(this) : "Off");
            if (FrameGen.on(this)) o.put("fps", FrameGen.label(this)); else o.put("fps", p.getInt(PREF_FPS, defaultFps()) == FPS_STEADY ? "STEADY" : p.getInt(PREF_FPS, defaultFps()) + " FPS");
            String t = p.getString(PREF_TOUCH, "auto");
            o.put("touch", t.substring(0, 1).toUpperCase(Locale.ROOT) + t.substring(1));
            o.put("driver", driverLabel(p));
            o.put("weak", weak(this) ? "On" : "Off");
            if (weak(this)) { o.put("res", "540p"); o.put("preset", "Low"); if (!FrameGen.on(this)) o.put("fps", "30 FPS"); }
            int mem = p.getInt(PREF_MEMORY, 2);
            o.put("memory", mem == 3 ? "Safe" : mem == 2 ? "Fast" : "Fastest");
            o.put("meter", p.getBoolean(PREF_FPSMETER, false) ? "On" : "Off");
            o.put("ver", BuildConfig.VERSION_NAME);
            o.put("lang", Words.chosen(this)); o.put("speak", Words.language(this));
            o.put("cache", cacheSizeLabel());
            o.put("mods", Mods.json(this));
            return o.toString();
        } catch (Exception e) {
            return "{}";
        }
    }

    private void uiSync(Runnable r) {
        if (Looper.myLooper() == Looper.getMainLooper()) { r.run(); return; }
        final java.util.concurrent.CountDownLatch l = new java.util.concurrent.CountDownLatch(1);
        ui.post(() -> { try { r.run(); } finally { l.countDown(); } });
        try { l.await(2, java.util.concurrent.TimeUnit.SECONDS); } catch (InterruptedException ignored) { }
    }

    private final class Bridge {
        @JavascriptInterface public String getState() { return stateJson(); }
        @JavascriptInterface public String words() { return Words.json(Launcher.this); }
        @JavascriptInterface public void language(String l) {
            ui.post(() -> { if (importer != null) { js("onStatus(t('Please wait…'))"); return; } Words.choose(Launcher.this, l); recreate(); });
        }
        @JavascriptInterface public void play() { ui.post(() -> { if (GameImporter.installed(gameDir(Launcher.this)) && !askMove()) startGame(); }); }
        @JavascriptInterface public void findGame() { ui.post(() -> { getSharedPreferences(PREFS, MODE_PRIVATE).edit().remove(PREF_TOLD).apply(); find(); }); }
        @JavascriptInterface public void card(String does) {
            ui.post(() -> {
                switch (does) {
                    case "allow": askAccess(); break;
                    case "find": find(); break;
                    case "folder": pickFolder(); break;
                    case "play": if (GameImporter.installed(gameDir(Launcher.this)) && !askMove()) startGame(); break;
                    case "move": moveGame(); break;
                    case "movehome": moveHome(); break;
                    case "homelater": getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean(PREF_HOME_LATER, true).apply(); break;
                    case "playanyway": if (GameImporter.installed(gameDir(Launcher.this))) startGame(); break;
                    case "unpack": if (packFound != null && importer == null) unpack(packFound, null); break;
                    default: break;
                }
            });
        }
        @JavascriptInterface public void chooseFolder() { ui.post(Launcher.this::pickFolder); }
        @JavascriptInterface public void importPack() { ui.post(Launcher.this::pickPack); }
        @JavascriptInterface public void importDriver() { ui.post(Launcher.this::pickDriver); }
        @JavascriptInterface public void copyLog() { ui.post(Launcher.this::copyRuntimeLog); }
        @JavascriptInterface public void exportLog() { ui.post(Launcher.this::exportRuntimeLog); }
        @JavascriptInterface public void exportTexts() { ui.post(Launcher.this::exportTexts); }
        @JavascriptInterface public void clearCache() { ui.post(() -> { if (clearJitBtn != null) clearJitBtn.performClick(); pushState(); }); }
        @JavascriptInterface public void cancelImport() { ui.post(() -> { if (importer != null) importer.cancel(); }); }
        @JavascriptInterface public String reportInfo() {
            try {
                File log = new File(userDir(Launcher.this), "runtime.log");
                return new JSONObject().put("cpu", processor()).put("logKb", log.isFile() && log.length() > 0 ? Math.max(1, log.length() / 1024) : 0).toString();
            } catch (Exception e) { return "{}"; }
        }
        @JavascriptInterface public void reportPicture() { ui.post(Launcher.this::pickReportPicture); }
        @JavascriptInterface public void reportSend(String cpu, String issue) { new Thread(() -> sendReport(cpu, issue), "report").start(); }
        @JavascriptInterface public void quit() { ui.post(Launcher.this::finish); }
        @JavascriptInterface public void ready() { ui.post(() -> { firstLook(); updater.start(); }); }
        @JavascriptInterface public void checkUpdate() { updater.check(true); }
        @JavascriptInterface public void updateNow() { ui.post(() -> updater.install()); }
        @JavascriptInterface public void updateLater() { updater.later(); }
        @JavascriptInterface public void openUrl(String url) {
            ui.post(() -> { try { startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url))); } catch (Exception ignored) { } });
        }
        /** the mod menu: "on" switches it, "quick" 0 to 2, or one of its choices one further (1) or back (-1) */
        @JavascriptInterface public String modPress(String what) {
            String say = Mods.press(Launcher.this, what);
            return say == null ? "" : say;
        }
        @JavascriptInterface public String mod(String key, int n) {
            if ("on".equals(key)) Mods.turn(Launcher.this); else if ("quick".equals(key)) Mods.quick(Launcher.this, n); else Mods.step(Launcher.this, key, n);
            return stateJson();
        }
        @JavascriptInterface public String cycle(String key) {
            uiSync(() -> {
                if (weak(Launcher.this) && ("res".equals(key) || "preset".equals(key) || ("fps".equals(key) && !FrameGen.on(Launcher.this)))) {
                    js("onStatus(" + JSONObject.quote(Words.t("Low-end phone is on: it sets this by itself")) + ")");
                    return;
                }
                if ("weak".equals(key)) {
                    getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean(PREF_WEAK, !weak(Launcher.this)).apply();
                    pushState();
                }
                else if ("memory".equals(key)) {
                    SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
                    int m = p.getInt(PREF_MEMORY, 2);
                    p.edit().putInt(PREF_MEMORY, m == 1 ? 3 : m - 1).apply();
                    js("onStatus(" + JSONObject.quote(Words.t("The next start takes a few minutes longer: the game's code is translated again")) + ")");
                    pushState();
                }
                else if ("res".equals(key)) resBtn.performClick();
                else if ("preset".equals(key)) presetBtn.performClick();
                else if ("fps".equals(key)) {
                    if (FrameGen.on(Launcher.this)) js("onStatus(" + JSONObject.quote(getString(R.string.fg_fixed, FrameGen.label(Launcher.this))) + ")");
                    else fpsBtn.performClick();
                }
                else if ("touch".equals(key)) touchBtn.performClick();
                else if ("fg".equals(key)) FrameGen.toggle(Launcher.this, (text, over) -> {
                    js("onStatus(" + JSONObject.quote(text) + ")");
                    if (over) pushState();
                });
                else if ("meter".equals(key)) {
                    SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
                    p.edit().putBoolean(PREF_FPSMETER, !p.getBoolean(PREF_FPSMETER, false)).apply();
                    pushState();
                }
                else if ("driver".equals(key)) cycleDriver();
            });
            return stateJson();
        }
    }

    @android.annotation.SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    private void setupWeb() {
        hideBars();
        updater = new Updater(this, new Updater.Page() {
            @Override public void update(String json) { js("onUpdate(" + json + ")"); }
            @Override public void progress(int percent, String text) { js("onUpdateProgress(" + percent + "," + JSONObject.quote(text) + ")"); }
        });
        web = new WebView(this);
        web.setBackgroundColor(Color.BLACK);
        WebSettings ws = web.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        ws.setAllowFileAccess(true);
        ws.setMediaPlaybackRequiresUserGesture(false);
        ws.setUseWideViewPort(false);
        ws.setLoadWithOverviewMode(false);
        ws.setTextZoom(100);
        ws.setSupportZoom(false);
        ws.setBuiltInZoomControls(false);
        ws.setDisplayZoomControls(false);
        web.setOverScrollMode(View.OVER_SCROLL_NEVER);
        web.setVerticalScrollBarEnabled(false);
        web.setHorizontalScrollBarEnabled(false);
        web.addJavascriptInterface(new Bridge(), "Android");
        web.setFocusable(true);
        web.setFocusableInTouchMode(true);
        setContentView(web, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        web.loadUrl("file:///android_asset/launcher/index.html");
        web.requestFocus();
    }

    @SuppressWarnings("deprecation")
    private void hideBars() {
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= 28) {
            getWindow().getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && web != null) { hideBars(); js("refit()"); }
    }

    @Override public boolean onKeyDown(int code, KeyEvent e) {
        String k = null;
        switch (code) {
            case KeyEvent.KEYCODE_DPAD_LEFT: k = "left"; break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: k = "right"; break;
            case KeyEvent.KEYCODE_DPAD_UP: k = "up"; break;
            case KeyEvent.KEYCODE_DPAD_DOWN: k = "down"; break;
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_DPAD_CENTER: case KeyEvent.KEYCODE_ENTER: k = "enter"; break;
            case KeyEvent.KEYCODE_BUTTON_B: k = "back"; break;
            default: break;
        }
        if (k != null && web != null) { js("nav('" + k + "')"); return true; }
        return super.onKeyDown(code, e);
    }

    @Override public void onBackPressed() {
        if (web == null) { super.onBackPressed(); return; }
        web.evaluateJavascript("onBack()", v -> { if ("true".equals(v)) finish(); });
    }

    @Override protected void onDestroy() {
        if (updater != null) updater.close();
        super.onDestroy();
    }

    @Override protected void onResume() {
        super.onResume();
        if (updater != null) updater.again();
        updateJitCacheButton();
        updateSettingButtons();
        if (play != null && importer == null) refresh();
        if (wantsAccess && Build.VERSION.SDK_INT >= 30) { wantsAccess = false; if (access()) find(); }
        /* 0.2.7 has a newer Turnip of its own: who had an imported one that stopped gets it, once. The other stays in the list. */
        SharedPreferences sp = getSharedPreferences(PREFS, MODE_PRIVATE);
        if (!sp.getBoolean("own_turnip", false)) {
            SharedPreferences.Editor ed = sp.edit().putBoolean("own_turnip", true);
            if (sp.getString(VulkanDriverManager.PREF_DRIVER_MODE, "auto").startsWith("custom:") && new File(userDir(this), "turnip_way.txt").exists()) {
                ed.putString(VulkanDriverManager.PREF_DRIVER_MODE, "turnip");
                android.widget.Toast.makeText(this, R.string.own_turnip, android.widget.Toast.LENGTH_LONG).show();
            }
            ed.commit();
            updateSettingButtons();
        }
        File stopped = new File(userDir(this), "gpu_stopped.txt");
        boolean dead = stopped.exists() && stopped.delete();
        if (dead && VulkanDriverManager.findSelected(this, sp) != null) otherDriver(sp);
        else if (dead) {
            new android.app.AlertDialog.Builder(this).setTitle(R.string.gpu_stopped_title).setMessage(R.string.gpu_stopped)
                .setPositiveButton(android.R.string.ok, null).show();
        }
    }

    @Override protected void onPostResume() {
        super.onPostResume();
        ui.removeCallbacks(lookForCrash);
        ui.postDelayed(lookForCrash, 1500);                      // (Android needs a moment to write down why the game ended)
    }
    @Override protected void onPause() { ui.removeCallbacks(lookForCrash); super.onPause(); }
    private static final String PREF_DRIVER_TRY = "vk_driver_try";     // when the game was last started with an imported driver
    private final Runnable lookForCrash = () -> {
        SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
        long t = p.getLong(PREF_DRIVER_TRY, 0);
        if (t > 0 && !isFinishing() && VulkanDriverManager.findSelected(this, p) != null && LastExits.gameCrashedSince(this, t)) otherDriver(p);
    };
    /** The game crashed, or the driver stopped, with an imported driver: offer the others. It stays in the list. (The idea: Ultimate_Spider_Man_Android.) */
    private void otherDriver(SharedPreferences p) {
        VulkanDriverManager.CustomDriver cd = VulkanDriverManager.findSelected(this, p);
        p.edit().remove(PREF_DRIVER_TRY).apply();
        new android.app.AlertDialog.Builder(this).setTitle(R.string.drv_crash_title).setMessage(getString(R.string.drv_crash, cd != null ? cd.name : "?"))
            .setPositiveButton(R.string.drv_crash_turnip, (d, w) -> useDriver("turnip"))
            .setNeutralButton(R.string.drv_crash_system, (d, w) -> useDriver("system"))
            .setNegativeButton(R.string.drv_crash_keep, null).show();
    }
    private void useDriver(String mode) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(VulkanDriverManager.PREF_DRIVER_MODE, mode).apply();
        updateSettingButtons();
    }

    private void refresh() {
        File target = bestImportDir(this);
        String targetKind = getString(isSdCard(this, target) ? R.string.status_source_sdcard : R.string.status_source_internal);
        File obb = getObbDir();
        helpView.setText(getString(R.string.help_text,
                targetKind,
                GameImporter.freeBytes(target) / 1e9,
                target.getAbsolutePath(),
                obb != null ? obb.getAbsolutePath() : "Android/obb/com.galvan.volvisionmods",
                saveDir(this).getAbsolutePath(),
                userDir(this).getAbsolutePath()));

        File found = gameDir(this);
        boolean ok = GameImporter.installed(found);
        List<File> packSearch = new ArrayList<>(allObbDirs(this));
        packSearch.add(GameImporter.HUB_FALLBACK);
        File pack = ok ? null : GameImporter.findPack(packSearch);
        if (pack != null && importer == null) { unpack(pack, pack.getParentFile() != null && pack.getParentFile().equals(GameImporter.HUB_FALLBACK) ? null : pack::delete); return; }
        play.setEnabled(ok);
        if (ok) {
            String src;
            if (isSdCard(this, found)) src = getString(R.string.status_source_sdcard);
            else if (obb != null && found.getAbsolutePath().startsWith(obb.getAbsolutePath())) src = getString(R.string.status_source_hub);
            else src = getString(R.string.status_source_internal);
            status.setText(getString(R.string.status_data_found, src, found.getAbsolutePath()));
        } else {
            status.setText(R.string.status_no_data);
        }
    }

    private void setBusy(boolean busy) {
        play.setEnabled(!busy && GameImporter.installed(gameDir(this)));
        importBtn.setEnabled(!busy);
        packBtn.setEnabled(!busy);
        cancelBtn.setVisibility(busy ? View.VISIBLE : View.GONE);
        bar.setVisibility(busy ? View.VISIBLE : View.GONE);
        pushState();
    }

    private void unpack(File pack, Runnable afterwards) {
        setBusy(true);
        File dest = bestImportDir(this);
        importer = new GameImporter(this, dest, (file, done, total, bps) -> ui.post(() -> {
            bar.setProgress(total > 0 ? (int) (done * 1000 / total) : 0);
            String rate = bps > 0 ? String.format(Locale.ROOT, " (%.0f MB/s)", bps / 1e6) : "";
            status.setText(getString(R.string.progress_extracting, file, done / 1e9, total / 1e9, rate));
        }));
        final GameImporter imp = importer;
        final android.os.ParcelFileDescriptor pfd = packFd;
        new Thread(() -> {
            GameImporter.Result r;
            if (pfd != null) {
                try (java.io.FileInputStream fis = new java.io.FileInputStream(pfd.getFileDescriptor())) {
                    r = imp.extractPack(fis.getChannel(), afterwards);
                } catch (Exception e) {
                    r = new GameImporter.Result(false, getString(R.string.imp_extract_failed, String.valueOf(e.getMessage())));
                }
            } else {
                r = imp.extractPack(pack, afterwards);
            }
            final GameImporter.Result res = r;
            ui.post(() -> {
                importer = null;
                if (packFd != null) { try { packFd.close(); } catch (Exception ignored) { } packFd = null; }
                setBusy(false);
                refresh();
                boolean ok = GameImporter.installed(gameDir(this));
                play.setEnabled(ok);
                status.setText(ok ? getString(R.string.status_ready_to_play, res.message) : res.message);
            });
        }, "unpack").start();
    }

    private void startGame() {
        SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
        /* The game writes its settings and saves, and the translator keeps its work, on this storage: a nearly full phone can make
         * the game close by itself at start. */
        long freeMb = GameImporter.freeBytes(userDir(this)) >> 20;
        if (freeMb > 0 && freeMb < 1500)
            android.widget.Toast.makeText(this, Words.t("Your phone has only %s MB free. Please free at least 2 GB so the game can start.", String.valueOf(freeMb)),
                android.widget.Toast.LENGTH_LONG).show();
        Intent i = new Intent(this, WdActivity.class);
        i.putExtra("game_dir", gameDir(this).getAbsolutePath());
        File engine = GameImporter.engineFor(gameDir(this));
        if (engine != null) i.putExtra("engine_dir", engine.getAbsolutePath());
        i.putExtra("user_dir", userDir(this).getAbsolutePath());
        i.putExtra("save_dir", saveDir(this).getAbsolutePath());
        final boolean weak = weak(this);
        i.putExtra("weak", weak);
        i.putExtra("res_mode", weak ? "540" : p.getString(PREF_RES, defaultRes()));
        GameText.install(this, gameDir(this), userDir(this), Words.language(this));
        String skin = Mods.skinPacks(this, gameDir(this));
        try (java.io.FileWriter w = new java.io.FileWriter(new File(userDir(this), "skin.log"))) { w.write(skin == null ? "" : skin + "\n"); } catch (java.io.IOException e) { /* only the log */ }
        if (skin != null && skin.contains("no pack"))
            android.widget.Toast.makeText(this, Words.t("Put the Ben model pack in Download/Galvan/Mods first."), android.widget.Toast.LENGTH_LONG).show();
        i.putExtra("gfx_preset", weak ? "low" : p.getString(PREF_PRESET, defaultPreset()));
        i.putExtra("fps_cap", weak ? 30 : p.getInt(PREF_FPS, defaultFps()));
        if (FrameGen.on(this)) {
            i.putExtra("fg_model", FrameGen.model(this).getAbsolutePath());
            i.putExtra("fg_twice", !weak && FrameGen.twice(this));
            if (FrameGen.dll(this).isFile()) i.putExtra("fg_dll", FrameGen.dll(this).getAbsolutePath());
        }
        i.putExtra("touch_mode", p.getString(PREF_TOUCH, "auto"));
        i.putExtra("fps_meter", p.getBoolean(PREF_FPSMETER, false));
        VulkanDriverManager.CustomDriver cd = VulkanDriverManager.findSelected(this, p);
        if (cd != null) {
            i.putExtra("vk_driver", "custom");
            i.putExtra("vk_dir", cd.dirPath);
            i.putExtra("vk_lib", cd.libName);
            i.putExtra("vk_name", cd.name);
            p.edit().putLong(PREF_DRIVER_TRY, System.currentTimeMillis()).commit();
        } else {
            p.edit().remove(PREF_DRIVER_TRY).apply();
            i.putExtra("vk_driver", p.getString(VulkanDriverManager.PREF_DRIVER_MODE, "auto"));
        }
        startActivity(i);
    }

    private void pickPack() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] { "application/zip", "application/x-zip-compressed", "application/octet-stream" });
        startActivityForResult(i, PICK_PACK);
    }

    private void pickDriver() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, PICK_DRIVER);
    }

    private void pickFolder() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        startActivityForResult(i, PICK_FOLDER);
    }

    /** The processor, as Android names it (on Android 12 and newer the chip's maker and model), and the graphics chip. */
    private String processor() {
        String soc = "";
        if (Build.VERSION.SDK_INT >= 31) {
            String m = Build.SOC_MANUFACTURER, n = Build.SOC_MODEL;
            if (n != null && !n.isEmpty() && !"unknown".equalsIgnoreCase(n)) soc = (m != null && !m.isEmpty() && !"unknown".equalsIgnoreCase(m) ? m + " " : "") + n;
        }
        if (soc.isEmpty()) {
            try (java.io.BufferedReader b = new java.io.BufferedReader(new java.io.FileReader("/proc/cpuinfo"))) {
                for (String l; (l = b.readLine()) != null; ) if (l.startsWith("Hardware")) { soc = l.substring(l.indexOf(':') + 1).trim(); break; }
            } catch (Exception ignored) { }
        }
        if (soc.isEmpty() && Build.HARDWARE != null) soc = Build.HARDWARE;
        String gpu = "";
        try { gpu = Gpu.name(this); } catch (Throwable ignored) { }
        return (soc + (gpu.isEmpty() ? "" : " · " + gpu)).trim();
    }

    private void pickReportPicture() {
        Intent i = new Intent(Intent.ACTION_GET_CONTENT).setType("image/*").addCategory(Intent.CATEGORY_OPENABLE);
        try { startActivityForResult(i, REPORT_PICTURE); } catch (Exception e) { js("onReportError(" + JSONObject.quote(Words.t("No app found to choose a picture")) + ")"); }
    }

    /** the chosen picture, copied into the report folder (at most 20 MB), so that the mail app can read it later */
    private void keepReportPicture(Uri uri) {
        new Thread(() -> {
            try {
                File d = ReportFiles.dir(this);
                d.mkdirs();
                for (File f : d.listFiles()) if (f.getName().startsWith("picture")) f.delete();
                String type = getContentResolver().getType(uri), ext = type != null && type.endsWith("png") ? ".png" : type != null && type.endsWith("webp") ? ".webp" : ".jpg";
                String name = null;
                try (android.database.Cursor c = getContentResolver().query(uri, new String[] { android.provider.OpenableColumns.DISPLAY_NAME }, null, null, null)) {
                    if (c != null && c.moveToFirst()) name = c.getString(0);
                } catch (Exception ignored) { }
                File out = new File(d, "picture" + ext);
                long n = 0;
                try (InputStream is = getContentResolver().openInputStream(uri); FileOutputStream os = new FileOutputStream(out)) {
                    if (is == null) throw new java.io.IOException("no picture");
                    byte[] buf = new byte[65536];
                    for (int k; (k = is.read(buf)) > 0; ) { n += k; if (n > 20L << 20) throw new java.io.IOException("too large"); os.write(buf, 0, k); }
                }
                String shown = name != null && !name.isEmpty() ? name : out.getName();
                js("onReportPicture(" + JSONObject.quote(shown) + ")");
            } catch (Exception e) {
                js("onReportError(" + JSONObject.quote(Words.t("This picture could not be used. Please choose another one.")) + ")");
            }
        }, "report-picture").start();
    }

    /** The player's mail app, with everything in it: they only press send. */
    private void sendReport(String cpu, String issue) {
        try {
            File d = ReportFiles.dir(this);
            File pic = null;
            File[] all = d.listFiles();
            if (all != null) for (File f : all) if (f.getName().startsWith("picture") && f.length() > 0) pic = f;
            File runtime = new File(userDir(this), "runtime.log");
            if (pic == null || !runtime.isFile() || runtime.length() == 0 || cpu == null || cpu.trim().isEmpty()) {
                js("onReportError(" + JSONObject.quote(Words.t("The report is not complete.")) + ")");
                return;
            }
            File log = new File(d, "galvan-log-" + BuildConfig.VERSION_NAME + ".txt");
            try (FileOutputStream os = new FileOutputStream(log)) { os.write(buildExportLog().getBytes(StandardCharsets.UTF_8)); }
            String c = cpu.trim(), text = issue == null ? "" : issue.trim();
            String body = "Processor: " + c + "\nPhone: " + Build.MANUFACTURER + " " + Build.MODEL + " (Android " + Build.VERSION.RELEASE + ")\n"
                    + "GALVAN Android: v" + BuildConfig.VERSION_NAME + "\n\nThe problem:\n" + (text.isEmpty() ? "(not written)" : text) + "\n\n"
                    + "The log and the picture are attached.\n";
            java.util.ArrayList<Uri> files = new java.util.ArrayList<>();
            files.add(ReportFiles.uri(log));
            files.add(ReportFiles.uri(pic));
            Intent send = new Intent(Intent.ACTION_SEND_MULTIPLE);
            send.setType("message/rfc822");
            send.putExtra(Intent.EXTRA_EMAIL, new String[] { REPORT_TO });
            send.putExtra(Intent.EXTRA_SUBJECT, "[GALVAN report] v" + BuildConfig.VERSION_NAME + " · " + c);
            send.putExtra(Intent.EXTRA_TEXT, body);
            send.putParcelableArrayListExtra(Intent.EXTRA_STREAM, files);
            ClipData clip = ClipData.newRawUri("log", files.get(0));
            clip.addItem(new ClipData.Item(files.get(1)));
            send.setClipData(clip);
            send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            send.setSelector(new Intent(Intent.ACTION_SENDTO, Uri.parse("mailto:")));
            ui.post(() -> {
                try {
                    startActivity(send);
                    js("onReportSent()");
                } catch (Exception e) {
                    js("onReportError(" + JSONObject.quote(Words.t("No mail app found. Please add an email account to your phone first.")) + ")");
                }
            });
        } catch (Exception e) {
            js("onReportError(" + JSONObject.quote(Words.t("The report could not be made: %s", String.valueOf(e.getMessage()))) + ")");
        }
    }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req == REPORT_PICTURE) { if (res == RESULT_OK && data != null && data.getData() != null) keepReportPicture(data.getData()); return; }
        if (req == EXPORT_TEXTS && res == RESULT_OK && data != null && data.getData() != null) { writeTexts(data.getData()); return; }
        if (req == EXPORT_LOG && res == RESULT_OK && data != null && data.getData() != null) {
            Uri uri = data.getData();
            new Thread(() -> {
                try {
                    byte[] payload = buildExportLog().getBytes(StandardCharsets.UTF_8);
                    try (java.io.OutputStream os = getContentResolver().openOutputStream(uri, "wt")) {
                        if (os == null) throw new java.io.IOException("openOutputStream returned null");
                        os.write(payload);
                        os.flush();
                    }
                    int kb = Math.max(1, (payload.length + 1023) / 1024);
                    ui.post(() -> status.setText(getString(R.string.status_log_exported, kb)));
                } catch (Exception e) {
                    ui.post(() -> status.setText(getString(R.string.status_log_export_failed, String.valueOf(e.getMessage()))));
                }
            }, "log-export").start();
            return;
        }
        if (req == PICK_DRIVER && res == RESULT_OK && data != null && data.getData() != null) {
            Uri uri = data.getData();
            new Thread(() -> {
                try {
                    VulkanDriverManager.CustomDriver drv = VulkanDriverManager.importUri(this, uri);
                    getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                            .putString(VulkanDriverManager.PREF_DRIVER_MODE, "custom:" + drv.id).apply();
                    ui.post(() -> {
                        updateSettingButtons();
                        status.setText(getString(R.string.drv_imported, drv.name));
                    });
                } catch (Exception e) {
                    ui.post(() -> status.setText(getString(R.string.drv_import_failed, String.valueOf(e.getMessage()))));
                }
            }, "drv-import").start();
            return;
        }
        if (req == PICK_PACK && res == RESULT_OK && data != null && data.getData() != null) {
            Uri doc = data.getData();
            try {
                packFd = getContentResolver().openFileDescriptor(doc, "r");
                if (packFd == null) { status.setText(R.string.status_pack_unreadable); return; }
                unpack(null, () -> {
                    try { android.provider.DocumentsContract.deleteDocument(getContentResolver(), doc); } catch (Exception ignored) { }
                });
            } catch (Exception e) {
                status.setText(getString(R.string.status_pack_unreadable_err, String.valueOf(e.getMessage())));
            }
            return;
        }
        if (req != PICK_FOLDER || res != RESULT_OK || data == null || data.getData() == null) return;
        Uri tree = data.getData();
        File there = access() ? pathOf(tree) : null;                    // readable as it is: played from there, no copy
        GameFinder.Found f = there == null ? null : GameFinder.look(java.util.Collections.singletonList(there), n -> { });
        if (f != null && f.game != null) { found(f, 0); return; }
        setBusy(true);
        File dest = bestImportDir(this);
        importer = new GameImporter(this, dest, (file, done, total, bps) -> ui.post(() -> {
            bar.setProgress(total > 0 ? (int) (done * 1000 / total) : 0);
            String rate = bps > 0 ? String.format(Locale.ROOT, " (%.0f MB/s)", bps / 1e6) : "";
            status.setText(getString(R.string.progress_copying, file, done / 1e9, total / 1e9, rate));
        }));
        new Thread(() -> {
            GameImporter.Result r = importer.importTree(tree);
            ui.post(() -> {
                importer = null;
                setBusy(false);
                refresh();
                if (!r.ok || !GameImporter.installed(gameDir(this))) status.setText(r.message);
                else status.setText(getString(R.string.status_ready_to_play, r.message));
            });
        }, "import").start();
    }
}
