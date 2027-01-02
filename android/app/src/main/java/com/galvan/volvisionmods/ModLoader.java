package com.galvan.volvisionmods;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * UE4SS (github.com/UE4SS-RE/RE-UE4SS, MIT) from the player's own storage: UE4SS.dll as a file, or in a .zip under "ue4ss/". It is copied
 * to the app's folder whose files go before the game's (game_overlay); the game's own folder is not touched.
 * With it goes one small Lua mod of ours that writes into the log what works.
 */
final class ModLoader {
    private static final String DLL = "UE4SS.dll", INI = "UE4SS-settings.ini", AT = "game_overlay/Galvan/Binaries/Win64/ue4ss";
    private static final int DEEP = 7, MOST = 20000;
    private static final long LONGEST = 15000;

    /** Puts UE4SS in its place. Returns what was found, for the log; `ready` says whether it can be used. */
    static String prepare(File user, List<File> roots) {
        File to = new File(user, AT), dll = new File(to, DLL);
        String from;
        try {
            from = find(roots, to);
        } catch (IOException e) {
            from = "could not be read: " + e;
        }
        if (dll.length() < 1 << 20) return from == null ? "UE4SS.dll was not found on the phone" : from;
        String tables = tables(to);
        try {
            File mods = new File(to, "Mods"), own = new File(mods, "PortTest/Scripts");
            if (!own.isDirectory() && !own.mkdirs()) throw new IOException("no folder " + own);
            write(new File(mods, "mods.txt"), "PortTest : 1\n");
            write(new File(own, "main.lua"), TEST);
        } catch (IOException e) {
            return "the test mod could not be written: " + e;
        }
        return (from == null ? "the copy from before" : from) + tables;
    }

    /**
     * UE4SS tries the game's own object tables once at its start. If the game ended in the middle of that the last time, UE4SS is told
     * to use its slower list from now on (its own setting for games where the tables do not work).
     */
    private static String tables(File to) {
        File mark = new File(to, "no-object-tables"), ini = new File(to, INI);
        try {
            if (!mark.exists()) {
                String log = read(new File(to, "UE4SS.log"));
                int began = Math.max(log.lastIndexOf("testing engine-version default"), log.lastIndexOf("Detected pointer hash"));
                if (began < 0) return "";
                String after = log.substring(began);
                if (after.contains("Self test") || after.contains("Faulted while") || after.contains("fall back to GUObjectArray") || after.contains("Starting Lua mod")) return "";
                write(mark, "");
            }
            String s = read(ini), key = "bForceGUObjectArrayForIteration";
            s = s.contains(key) ? s.replaceAll("(?m)^" + key + "\\s*=.*$", key + " = true") : s + "\n[General]\n" + key + " = true\n";
            write(ini, s);
            return "; the object tables stopped the game the last time: the slower list is used";
        } catch (IOException e) {
            return "; settings not changed: " + e;
        }
    }

    private static String read(File f) throws IOException {
        if (!f.isFile()) return "";
        try (InputStream i = new FileInputStream(f)) {
            java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
            byte[] b = new byte[1 << 16];
            for (int n; (n = i.read(b)) > 0 && o.size() < 8 << 20;) o.write(b, 0, n);
            return new String(o.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    static boolean ready(File user) { return new File(user, AT + "/" + DLL).length() >= 1 << 20; }

    private static String find(List<File> roots, File to) throws IOException {
        final long t0 = System.nanoTime();
        ArrayDeque<Object[]> todo = new ArrayDeque<>();
        for (File f : roots) if (f != null) {
            File d = new File(f, "Download");
            if (d.isDirectory()) todo.add(new Object[] { d, 1 });
        }
        for (File f : roots) if (f != null) todo.add(new Object[] { f, 0 });
        for (int n = 0; !todo.isEmpty() && n < MOST && (System.nanoTime() - t0) / 1000000 < LONGEST; n++) {
            Object[] at = todo.poll();
            File[] list = ((File) at[0]).listFiles();
            int depth = (Integer) at[1];
            if (list == null) continue;
            File dll = null, ini = null;
            for (File f : list) {
                String name = f.getName().toLowerCase(Locale.ROOT);
                if (f.isDirectory()) {
                    if (depth < DEEP && !name.startsWith(".") && !(name.equals("android") && depth == 0) && !name.equals("dcim")) todo.add(new Object[] { f, depth + 1 });
                } else if (name.equals("ue4ss.dll") && f.length() > 1 << 20) dll = f;
                else if (name.equals("ue4ss-settings.ini")) ini = f;
                else if (name.endsWith(".zip") && f.length() > 5 << 20 && (name.contains("ue4ss") || name.contains("galvan") || name.contains("ulti")) && fromZip(f, to)) return f.getPath();
            }
            if (dll != null) {
                File d = new File(to, DLL);
                if (d.length() != dll.length()) try (InputStream i = new FileInputStream(dll)) { copy(i, d); }
                if (ini != null) try (InputStream i = new FileInputStream(ini)) { copy(i, new File(to, INI)); }
                return dll.getPath() + (ini == null ? " (without its settings file)" : "");
            }
        }
        return null;
    }

    private static boolean fromZip(File zip, File to) {
        try (ZipFile z = new ZipFile(zip)) {
            ZipEntry dll = null, ini = null;
            for (java.util.Enumeration<? extends ZipEntry> e = z.entries(); e.hasMoreElements();) {
                ZipEntry x = e.nextElement();
                String n = x.getName().toLowerCase(Locale.ROOT);
                if (n.endsWith("ue4ss/ue4ss.dll") || n.equals("ue4ss.dll")) dll = x;
                else if (n.endsWith("ue4ss-settings.ini")) ini = x;
            }
            if (dll == null) return false;
            File d = new File(to, DLL);
            if (d.length() != dll.getSize()) try (InputStream i = z.getInputStream(dll)) { copy(i, d); }
            if (ini != null) try (InputStream i = z.getInputStream(ini)) { copy(i, new File(to, INI)); }
            return true;
        } catch (IOException | RuntimeException e) {
            return false;
        }
    }

    private static void copy(InputStream in, File to) throws IOException {
        File dir = to.getParentFile(), part = new File(dir, to.getName() + ".part");
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("no folder " + dir);
        try (OutputStream o = new FileOutputStream(part)) {
            byte[] b = new byte[1 << 16];
            for (int n; (n = in.read(b)) > 0;) o.write(b, 0, n);
        }
        if (to.exists() && !to.delete() || !part.renameTo(to)) throw new IOException("could not write " + to);
    }

    private static void write(File f, String s) throws IOException {
        try (OutputStream o = new FileOutputStream(f)) { o.write(s.getBytes(StandardCharsets.UTF_8)); }
    }

    private static final String TEST =
          "local function say(s) print('[PortTest] ' .. s .. '\\n') end\n"
        + "say('1 a Lua mod runs')\n"
        + "local ok, e = pcall(function()\n"
        + "  RegisterHook('/Script/Engine.PlayerController:ClientRestart', function(self) say('4 a hook on a game function: ' .. self:get():GetFullName()) end)\n"
        + "end)\n"
        + "say('2 hook asked for: ' .. tostring(ok) .. ' ' .. tostring(e))\n"
        + "local n = 0\n"
        + "LoopAsync(10000, function()\n"
        + "  n = n + 1\n"
        + "  ExecuteInGameThread(function()\n"
        + "    local good, err = pcall(function()\n"
        + "      local p = FindFirstOf('PlayerController')\n"
        + "      say('3 round ' .. n .. ': ' .. ((p and p:IsValid()) and p:GetFullName() or 'no player yet'))\n"
        + "    end)\n"
        + "    if not good then say('3 failed: ' .. tostring(err)) end\n"
        + "  end)\n"
        + "  return n >= 12\n"
        + "end)\n";
}
