package com.galvan.volvisionmods;

import java.io.File;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/**
 * Finds the player's GALVAN folder by itself: it looks through the phone's storage and the SD card, folder by folder, the likely ones
 * (Download, names with "galvan") first. The game is then played from where it is; nothing is copied and nothing is written there.
 */
final class GameFinder {
    static final class Found {
        File game;                                       // the folder with Engine and Galvan in it, complete
        File pack;                                       // a .zip that may hold the game
        File archive;                                    // a .rar or .7z: has to be unpacked first
        File part;                                       // the folder of a copy with files missing
        final List<String> missing = new ArrayList<>();
        int folders;
        long millis;
    }
    interface Step { void at(int folders); }

    private static final int DEEP = 8, MOST = 40000;
    private static final long LONGEST = 45000;

    private static boolean skip(String name, int depth) {
        String n = name.toLowerCase(Locale.ROOT);
        return n.startsWith(".") || n.equals("android") && depth <= 1 || n.equals("dcim") || n.equals("lost+found") || n.equals("node_modules")
            || n.equals("engine") || n.equals("movies") && depth <= 1 || n.equals("music") && depth <= 1 || n.equals("pictures") && depth <= 1;
    }
    private static int rank(File f) {
        String n = f.getName().toLowerCase(Locale.ROOT);
        return n.contains("galvan") ? 0 : n.contains("ben 10") || n.contains("ben10") ? 1 : n.startsWith("download") ? 2 : n.contains("game") ? 3 : 4;
    }
    private static final class At {
        final File dir; final int depth;
        At(File d, int n) { dir = d; depth = n; }
    }

    static Found look(List<File> roots, Step step) {
        final Found r = new Found();
        int zipsOpened = 0;
        File exeRoot = null;
        final long t0 = System.nanoTime();
        ArrayDeque<At> todo = new ArrayDeque<>();
        for (File f : roots) if (f != null) todo.add(new At(f, 0));
        while (!todo.isEmpty() && r.folders < MOST && (System.nanoTime() - t0) / 1000000 < LONGEST) {
            At a = todo.poll();
            File[] list = a.dir.listFiles();
            if (list == null) continue;
            if (++r.folders % 200 == 0) step.at(r.folders);
            List<File> dirs = new ArrayList<>();
            boolean galvan = false;
            for (File f : list) {
                String n = f.getName().toLowerCase(Locale.ROOT);
                if (f.isDirectory()) {
                    if (n.equals("galvan")) galvan = true;
                    if (!skip(n, a.depth)) dirs.add(f);
                } else if (n.equals("galvan-win64-shipping.exe") && r.game == null) {
                    /* the game's exe, wherever it is: its game folder is three up (<game>/Galvan/Binaries/Win64) */
                    File root = f.getParentFile() == null || f.getParentFile().getParentFile() == null ? null
                        : f.getParentFile().getParentFile().getParentFile();
                    if (root != null && root.getParentFile() != null && GameImporter.missing(root.getParentFile()).isEmpty()) exeRoot = root.getParentFile();
                } else if (f.length() > 300L << 20) {
                    /* a .zip is looked into when its name does not say GALVAN: the game in it is unpacked by the app (UNPACK IT) */
                    if (n.endsWith(".zip") && r.pack == null && (n.contains("galvan") || zipsOpened++ < 30 && GameImporter.zipHasGame(f))) r.pack = f;
                    else if (n.contains("galvan") && (n.endsWith(".rar") || n.endsWith(".7z")) && r.archive == null) r.archive = f;
                }
            }
            if (exeRoot != null) { r.game = exeRoot; break; }
            if (galvan) {
                List<String> no = GameImporter.missing(a.dir);
                if (no.isEmpty()) { r.game = a.dir; break; }
                if (no.size() < GameImporter.NEEDED.length && (r.part == null || no.size() < r.missing.size())) {
                    r.part = a.dir; r.missing.clear(); r.missing.addAll(no);
                }
            }
            if (a.depth >= DEEP) continue;
            Collections.sort(dirs, (x, y) -> Integer.compare(rank(x), rank(y)));
            /* a folder with a likely name is looked into at once, the others after everything on this level */
            for (int i = dirs.size() - 1; i >= 0; i--) if (rank(dirs.get(i)) < 3) todo.addFirst(new At(dirs.get(i), a.depth + 1));
            for (File d : dirs) if (rank(d) >= 3) todo.addLast(new At(d, a.depth + 1));
        }
        r.millis = (System.nanoTime() - t0) / 1000000;
        return r;
    }
}
