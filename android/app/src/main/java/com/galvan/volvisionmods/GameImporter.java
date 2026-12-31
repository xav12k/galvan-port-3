package com.galvan.volvisionmods;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.StatFs;
import android.provider.DocumentsContract;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.zip.Inflater;
import java.util.zip.InflaterInputStream;

/**
 * Copies the player's own GALVAN (PC Win64, Unreal Engine 4, DX11) installation into app storage
 * (internal or removable SD card), or unpacks a ZIP/ZIP64 data pack via FileChannel.
 */
final class GameImporter {
    static final String MAIN_EXE = "Galvan/Binaries/Win64/Galvan-Win64-Shipping.exe";
    static final String MAIN_DLL = "Galvan/Binaries/Win64/tbb12.dll";
    static final String MAIN_DAT = "Galvan/Content/Paks/Galvan-Windows.pak";
    static final String MAIN_UCAS = "Galvan/Content/Paks/Galvan-Windows.ucas";

    interface Progress { void update(String file, long done, long total, long bytesPerSecond); }

    static final class Result {
        final boolean ok; final String message;
        Result(boolean ok, String message) { this.ok = ok; this.message = message; }
    }

    private final Context ctx;
    private final ContentResolver cr;
    private final File dest;
    private final Progress progress;
    private volatile boolean cancelled;
    private long done, total, t0, lastUi;
    private final byte[] buf = new byte[2 << 20];

    GameImporter(Context ctx, File dest, Progress progress) {
        this.ctx = ctx.getApplicationContext();
        this.cr = this.ctx.getContentResolver();
        this.dest = dest;
        this.progress = progress;
    }
    void cancel() { cancelled = true; }

    static boolean skipped(String rel) {
        String l = rel.toLowerCase(Locale.ROOT).replace('\\', '/');
        return l.startsWith("_commonredist/") || l.startsWith("_redist/") || l.endsWith(".pdb")
            || l.startsWith("directx/")
            || l.startsWith("engine/plugins/marketplace/") || l.contains("/d3d12/") || l.contains("/dml/")
            || l.startsWith("engine/plugins/nne/") || l.startsWith("engine/plugins/runtime/opencv/")
            || l.startsWith("manifest_")
            || l.startsWith("dotnet/")
            || l.startsWith("redist/")
            || l.endsWith(".part")
            || l.equals("installscript.vdf");
    }

    private static File findChildCI(File dir, String want) {
        if (dir == null || !dir.isDirectory()) return null;
        File direct = new File(dir, want);
        if (direct.exists()) return direct;
        File[] list = dir.listFiles();
        if (list == null) return null;
        for (File f : list) {
            if (f.getName().equalsIgnoreCase(want)) return f;
        }
        return null;
    }

    private static boolean hasRelFileCI(File root, String rel) {
        File cur = root;
        for (String part : rel.split("/")) {
            cur = findChildCI(cur, part);
            if (cur == null) return false;
        }
        return cur.isFile();
    }

    /* the Engine folder sits next to Galvan: without it the game stops at once (0.3.27: a folder with Galvan only was taken) */
    static final String ENGINE_DLL = "Engine/Binaries/ThirdParty/Ogg/Win64/VS2015/libogg_64.dll";
    static final String[] NEEDED = { MAIN_EXE, MAIN_DLL, MAIN_DAT, MAIN_UCAS, ENGINE_DLL };
    static List<String> missing(File dir) {
        List<String> no = new ArrayList<>();
        for (String f : NEEDED) if (!hasRelFileCI(dir, f) && !(f == ENGINE_DLL && engineFor(dir) != null)) no.add(f);
        return no;
    }

    /** The Engine folder of the game in root: root/Engine as the PC game has it, or one moved away from there (into the Galvan folder,
     * one level up, or a few folders down), so that the game still finds it. Null when there is none. */
    static File engineFor(File root) {
        if (root == null) return null;
        final String in = "Binaries/ThirdParty/Ogg/Win64/VS2015/libogg_64.dll";
        File e = findChildCI(root, "Engine");
        if (e != null && hasRelFileCI(e, in)) return e;
        File g = findChildCI(root, "Galvan");
        e = g == null ? null : findChildCI(g, "Engine");
        if (e != null && hasRelFileCI(e, in)) return e;
        File up = root.getParentFile();
        e = up == null ? null : findChildCI(up, "Engine");
        if (e != null && hasRelFileCI(e, in)) return e;
        java.util.ArrayDeque<File> todo = new java.util.ArrayDeque<>();
        java.util.ArrayDeque<Integer> depth = new java.util.ArrayDeque<>();
        todo.add(root); depth.add(0);
        while (!todo.isEmpty()) {
            File d = todo.poll(); int n = depth.poll();
            File[] list = d.listFiles();
            if (list == null) continue;
            for (File f : list) {
                if (!f.isDirectory()) continue;
                String nm = f.getName();
                if (nm.equalsIgnoreCase("Engine") && hasRelFileCI(f, in)) return f;
                if (n < 3 && !nm.equalsIgnoreCase("Content") && !nm.startsWith(".")) { todo.add(f); depth.add(n + 1); }
            }
        }
        return null;
    }
    static boolean installed(File dir) { return dir != null && missing(dir).isEmpty(); }

    static long freeBytes(File dir) {
        try {
            dir.mkdirs();
            return new StatFs(dir.getAbsolutePath()).getAvailableBytes();
        } catch (Exception e) {
            return 0L;
        }
    }

    private static final class Doc { String id, rel; long size; }

    private Cursor children(Uri tree, String docId) {
        return cr.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, docId), new String[] {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE }, null, null, null);
    }

    private boolean dirHasFileCI(Uri tree, String dirId, String want) {
        try (Cursor c = children(tree, dirId)) {
            if (c == null) return false;
            while (c.moveToNext()) {
                String name = c.getString(1), mime = c.getString(2);
                if (!DocumentsContract.Document.MIME_TYPE_DIR.equals(mime) && name != null && name.equalsIgnoreCase(want))
                    return true;
            }
        }
        return false;
    }

    private String findRoot(Uri tree, String docId, int depth) {
        boolean galvan = false, engine = false;
        List<String> dirs = new ArrayList<>();
        try (Cursor c = children(tree, docId)) {
            if (c == null) return null;
            while (c.moveToNext()) {
                String id = c.getString(0), name = c.getString(1), mime = c.getString(2);
                if (name == null) continue;
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    if ("Galvan".equalsIgnoreCase(name)) galvan = true;
                    else if ("Engine".equalsIgnoreCase(name)) engine = true;
                    dirs.add(id);
                }
            }
        }
        if (galvan && engine) return docId;
        if (depth >= 2) return null;
        for (String d : dirs) { String r = findRoot(tree, d, depth + 1); if (r != null) return r; }
        return null;
    }

    private void list(Uri tree, String docId, String prefix, List<Doc> out) {
        List<String[]> dirs = new ArrayList<>();
        try (Cursor c = children(tree, docId)) {
            if (c == null) return;
            while (c.moveToNext()) {
                String id = c.getString(0), name = c.getString(1), mime = c.getString(2);
                String rel = prefix + name;
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    if (!skipped(rel + "/")) dirs.add(new String[] { id, rel + "/" });
                } else if (!skipped(rel)) {
                    Doc d = new Doc(); d.id = id; d.rel = rel; d.size = c.isNull(3) ? 0 : c.getLong(3);
                    out.add(d);
                }
            }
        }
        for (String[] d : dirs) list(tree, d[0], d[1], out);
    }

    Result importTree(Uri tree) {
        try {
            String root = findRoot(tree, DocumentsContract.getTreeDocumentId(tree), 0);
            if (root == null)
                return new Result(false, ctx.getString(R.string.imp_missing_files));
            List<Doc> files = new ArrayList<>();
            list(tree, root, "", files);
            files.sort((a, b) -> Integer.compare(order(a.rel), order(b.rel)));
            total = 0;
            long need = 0;
            for (Doc d : files) {
                total += d.size;
                File f = new File(dest, d.rel);
                if (!(f.isFile() && f.length() == d.size)) need += d.size;
            }
            if (need > freeBytes(dest) - (500L << 20))
                return new Result(false, ctx.getString(R.string.imp_low_space, need / 1e9, freeBytes(dest) / 1e9));
            t0 = System.nanoTime(); done = 0;
            for (Doc d : files) {
                if (cancelled) return new Result(false, ctx.getString(R.string.imp_cancelled));
                File out = new File(dest, d.rel);
                if (out.isFile() && out.length() == d.size) { done += d.size; tick(d.rel); }
                else try (InputStream in = cr.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, d.id))) {
                    copy(in, out, d.rel);
                }
            }
            return new Result(true, ctx.getString(R.string.imp_done, files.size(), total / 1e9));
        } catch (Exception e) {
            return new Result(false, ctx.getString(R.string.imp_failed, String.valueOf(e.getMessage())));
        }
    }

    static final File HUB_FALLBACK = new File("/sdcard/recomp");

    static File findPack(List<File> dirs) {
        for (File dir : dirs) {
            File[] fs = dir == null ? null : dir.listFiles();
            if (fs == null) continue;
            for (File f : fs) {
                String n = f.getName().toLowerCase(Locale.ROOT);
                if (f.isFile() && f.canRead() && n.endsWith(".zip")
                        && (!dir.equals(HUB_FALLBACK) || n.startsWith("galvan")))
                    return f;
            }
        }
        return null;
    }

    /** Does this .zip hold the game, whatever it is called? Only its list of files at the end is read (a few MB at most). */
    static boolean zipHasGame(File zip) {
        try (java.io.RandomAccessFile f = new java.io.RandomAccessFile(zip, "r")) {
            long size = f.length();
            if (size < 22) return false;
            int tailLen = (int) Math.min(size, 65557L);
            byte[] t = new byte[tailLen];
            f.seek(size - tailLen); f.readFully(t);
            ByteBuffer tail = ByteBuffer.wrap(t).order(ByteOrder.LITTLE_ENDIAN);
            int eocd = -1;
            for (int i = tailLen - 22; i >= 0; i--) if (tail.getInt(i) == 0x06054b50) { eocd = i; break; }
            if (eocd < 0) return false;
            long cdSize = tail.getInt(eocd + 12) & 0xFFFFFFFFL, cdOff = tail.getInt(eocd + 16) & 0xFFFFFFFFL;
            long eocdAt = size - tailLen + eocd;
            if (eocdAt >= 20) {
                byte[] l = new byte[20];
                f.seek(eocdAt - 20); f.readFully(l);
                ByteBuffer loc = ByteBuffer.wrap(l).order(ByteOrder.LITTLE_ENDIAN);
                if (loc.getInt(0) == 0x07064b50) {
                    byte[] z = new byte[56];
                    f.seek(loc.getLong(8)); f.readFully(z);
                    ByteBuffer z64 = ByteBuffer.wrap(z).order(ByteOrder.LITTLE_ENDIAN);
                    if (z64.getInt(0) != 0x06064b50) return false;
                    cdSize = z64.getLong(40); cdOff = z64.getLong(48);
                }
            }
            if (cdSize <= 0 || cdSize > (64L << 20) || cdOff + cdSize > size) return false;
            byte[] cd = new byte[(int) cdSize];
            f.seek(cdOff); f.readFully(cd);
            String all = new String(cd, StandardCharsets.ISO_8859_1).toLowerCase(Locale.ROOT).replace('\\', '/');
            return all.contains("galvan/binaries/win64/galvan-win64-shipping.exe");
        } catch (Exception e) {
            return false;
        }
    }

    private static final class ZEntry {
        String name;
        int method;
        long compSize, size, localOff;
    }

    private void readFully(FileChannel ch, long pos, ByteBuffer dst) throws IOException {
        while (dst.hasRemaining()) {
            int n = ch.read(dst, pos);
            if (n < 0) throw new IOException(ctx.getString(R.string.imp_zip_eof));
            pos += n;
        }
    }

    private List<ZEntry> readZipCentralDir(FileChannel ch) throws IOException {
        long fileSize = ch.size();
        if (fileSize < 22) throw new IOException(ctx.getString(R.string.imp_zip_too_small));
        int tailLen = (int) Math.min(fileSize, 65557L);
        long tailOff = fileSize - tailLen;
        ByteBuffer tail = ByteBuffer.allocate(tailLen).order(ByteOrder.LITTLE_ENDIAN);
        readFully(ch, tailOff, tail);
        int eocd = -1;
        for (int i = tailLen - 22; i >= 0; i--) {
            if (tail.getInt(i) == 0x06054b50) { eocd = i; break; }
        }
        if (eocd < 0) throw new IOException(ctx.getString(R.string.imp_zip_no_cd));
        long cdEntries = tail.getShort(eocd + 10) & 0xFFFFL;
        long cdSize = tail.getInt(eocd + 12) & 0xFFFFFFFFL;
        long cdOff = tail.getInt(eocd + 16) & 0xFFFFFFFFL;
        long eocdFileOff = tailOff + eocd;
        if (eocdFileOff >= 20) {
            ByteBuffer loc = ByteBuffer.allocate(20).order(ByteOrder.LITTLE_ENDIAN);
            readFully(ch, eocdFileOff - 20, loc);
            if (loc.getInt(0) == 0x07064b50) {
                long z64Off = loc.getLong(8);
                ByteBuffer z64 = ByteBuffer.allocate(56).order(ByteOrder.LITTLE_ENDIAN);
                readFully(ch, z64Off, z64);
                if (z64.getInt(0) != 0x06064b50) throw new IOException(ctx.getString(R.string.imp_zip_bad_z64));
                cdEntries = z64.getLong(32);
                cdSize = z64.getLong(40);
                cdOff = z64.getLong(48);
            }
        }
        if (cdSize <= 0 || cdSize > (64L << 20)) throw new IOException(ctx.getString(R.string.imp_zip_cd_too_large, cdSize));
        ByteBuffer cd = ByteBuffer.allocate((int) cdSize).order(ByteOrder.LITTLE_ENDIAN);
        readFully(ch, cdOff, cd);
        List<ZEntry> out = new ArrayList<>((int) Math.min(cdEntries, 4096));
        int p = 0;
        for (long i = 0; i < cdEntries && p + 46 <= cd.capacity(); i++) {
            if (cd.getInt(p) != 0x02014b50) throw new IOException(ctx.getString(R.string.imp_zip_bad_entry, p));
            int method = cd.getShort(p + 10) & 0xFFFF;
            long csz = cd.getInt(p + 20) & 0xFFFFFFFFL;
            long usz = cd.getInt(p + 24) & 0xFFFFFFFFL;
            int nlen = cd.getShort(p + 28) & 0xFFFF;
            int elen = cd.getShort(p + 30) & 0xFFFF;
            int clen = cd.getShort(p + 32) & 0xFFFF;
            long loff = cd.getInt(p + 42) & 0xFFFFFFFFL;
            byte[] nb = new byte[nlen];
            cd.position(p + 46);
            cd.get(nb);
            String name = new String(nb, StandardCharsets.UTF_8);
            int ep = p + 46 + nlen, eend = ep + elen;
            while (ep + 4 <= eend) {
                int tag = cd.getShort(ep) & 0xFFFF;
                int sz = cd.getShort(ep + 2) & 0xFFFF;
                ep += 4;
                if (tag == 0x0001 && ep + sz <= eend) {
                    int q = ep;
                    if (usz == 0xFFFFFFFFL && q + 8 <= ep + sz) { usz = cd.getLong(q); q += 8; }
                    if (csz == 0xFFFFFFFFL && q + 8 <= ep + sz) { csz = cd.getLong(q); q += 8; }
                    if (loff == 0xFFFFFFFFL && q + 8 <= ep + sz) { loff = cd.getLong(q); }
                }
                ep += sz;
            }
            p += 46 + nlen + elen + clen;
            if (name.endsWith("/") || name.contains("..") || name.startsWith("/") || skipped(name)) continue;
            ZEntry ze = new ZEntry();
            ze.name = name; ze.method = method; ze.compSize = csz; ze.size = usz; ze.localOff = loff;
            out.add(ze);
        }
        return out;
    }

    private InputStream openEntryStream(final FileChannel ch, ZEntry e) throws IOException {
        ByteBuffer lh = ByteBuffer.allocate(30).order(ByteOrder.LITTLE_ENDIAN);
        readFully(ch, e.localOff, lh);
        if (lh.getInt(0) != 0x04034b50) throw new IOException(ctx.getString(R.string.imp_zip_bad_local, e.name));
        int nlen = lh.getShort(26) & 0xFFFF;
        int elen = lh.getShort(28) & 0xFFFF;
        final long start = e.localOff + 30L + nlen + elen;
        InputStream bounded = new InputStream() {
            long pos = start, rem = e.compSize;
            @Override public int read() throws IOException {
                byte[] b = new byte[1];
                int n = read(b, 0, 1);
                return n < 0 ? -1 : (b[0] & 0xFF);
            }
            @Override public int read(byte[] b, int off, int len) throws IOException {
                if (len == 0) return 0;
                if (rem <= 0) return -1;
                int want = (int) Math.min(len, rem);
                ByteBuffer bb = ByteBuffer.wrap(b, off, want);
                int n = ch.read(bb, pos);
                if (n < 0) return -1;
                pos += n; rem -= n;
                return n;
            }
        };
        if (e.method == 0) return bounded;
        if (e.method == 8) {
            final Inflater inf = new Inflater(true);
            return new InflaterInputStream(bounded, inf, 65536) {
                @Override public void close() throws IOException {
                    try { super.close(); } finally { inf.end(); }
                }
            };
        }
        throw new IOException(ctx.getString(R.string.imp_zip_bad_method, e.method, e.name));
    }

    Result extractPack(File zip, Runnable afterwards) {
        try (FileInputStream fis = new FileInputStream(zip)) {
            return extractPack(fis.getChannel(), afterwards);
        } catch (Exception e) {
            return new Result(false, ctx.getString(R.string.imp_extract_failed, String.valueOf(e.getMessage())));
        }
    }

    Result extractPack(FileChannel ch, Runnable afterwards) {
        try {
            List<ZEntry> es = readZipCentralDir(ch);
            /* Support ZIP packs with either flat layout (bin/watch_dogs.exe) or a top-level folder prefix */
            String stripPrefix = "";
            for (ZEntry e : es) {
                String n = e.name.replace('\\', '/');
                String nl = n.toLowerCase(Locale.ROOT);
                int idx = nl.indexOf("galvan/binaries/win64/galvan-win64-shipping.exe");
                if (idx >= 0 && (idx == 0 || n.charAt(idx - 1) == '/')) {
                    stripPrefix = n.substring(0, idx);
                    break;
                }
            }
            boolean hasExe = false, hasDll = false, hasDat = false;
            List<ZEntry> filtered = new ArrayList<>();
            for (ZEntry e : es) {
                String n = e.name.replace('\\', '/');
                if (!stripPrefix.isEmpty()) {
                    if (!n.startsWith(stripPrefix)) continue;
                    n = n.substring(stripPrefix.length());
                }
                if (n.isEmpty() || skipped(n)) continue;
                e.name = n;
                if (MAIN_EXE.equalsIgnoreCase(n)) hasExe = true;
                if (MAIN_DLL.equalsIgnoreCase(n)) hasDll = true;
                if (MAIN_DAT.equalsIgnoreCase(n)) hasDat = true;
                filtered.add(e);
            }
            if (!hasExe || !hasDll || !hasDat)
                return new Result(false, ctx.getString(R.string.imp_pack_no_exe));
            filtered.sort((a, b) -> Integer.compare(order(a.name), order(b.name)));
            total = 0;
            long need = 0;
            for (ZEntry e : filtered) {
                total += e.size;
                File f = new File(dest, e.name);
                if (!(f.isFile() && f.length() == e.size)) need += e.size;
            }
            if (need > freeBytes(dest) - (500L << 20))
                return new Result(false, ctx.getString(R.string.imp_low_space_extract, need / 1e9, freeBytes(dest) / 1e9));
            t0 = System.nanoTime(); done = 0;
            for (ZEntry e : filtered) {
                if (cancelled) return new Result(false, ctx.getString(R.string.imp_extract_cancelled));
                String rel = e.name;
                File out = new File(dest, rel);
                if (out.isFile() && out.length() == e.size) { done += e.size; tick(rel); }
                else try (InputStream in = openEntryStream(ch, e)) { copy(in, out, rel); }
            }
        } catch (Exception e) {
            return new Result(false, ctx.getString(R.string.imp_extract_failed, String.valueOf(e.getMessage())));
        }
        if (!installed(dest)) return new Result(false, ctx.getString(R.string.imp_pack_incomplete));
        if (afterwards != null) try { afterwards.run(); } catch (RuntimeException ignored) { }
        return new Result(true, ctx.getString(R.string.imp_pack_done, total / 1e9));
    }

    private static int order(String rel) {
        String l = rel.toLowerCase(Locale.ROOT);
        return (l.endsWith(".dll") || l.endsWith(".exe")) ? 0 : 1;
    }

    private void copy(InputStream in, File out, String rel) throws IOException {
        File parent = out.getParentFile();
        if (parent != null) parent.mkdirs();
        File part = new File(out.getPath() + ".part");
        try (OutputStream o = new FileOutputStream(part)) {
            int k;
            while ((k = in.read(buf)) > 0) {
                if (cancelled) throw new IOException(ctx.getString(R.string.imp_cancelled));
                o.write(buf, 0, k); done += k; tick(rel);
            }
        }
        if (!part.renameTo(out)) { out.delete(); if (!part.renameTo(out)) throw new IOException(ctx.getString(R.string.imp_write_failed, out.getPath())); }
    }

    private void tick(String rel) {
        long now = System.nanoTime();
        if (now - lastUi < 200_000_000L && done < total) return;
        lastUi = now;
        double s = (now - t0) / 1e9;
        progress.update(rel, done, total, s > 0.5 ? (long) (done / s) : 0);
    }
}
