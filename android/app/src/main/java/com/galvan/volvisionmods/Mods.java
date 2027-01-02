package com.galvan.volvisionmods;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.LinkedHashMap;
import java.util.Map;

/**
 * The mod menu: what can be chosen, in the launcher and (when it is switched on there) in the game too. Each choice is 0, "Auto": what
 * the quality preset does, or one of its own. Off: no button in the game, and nothing here counts. The launcher and the game are two
 * processes, so the choices have a file of their own that is read again each time.
 */
final class Mods {
    static final class Mod {
        final String key, label; final String[] values; final int tab, bad, start;
        /** @param bad the bit of nativeModsBad that says it did not work
         *  @param start 1: more of it needs a new start of the game, 2: all of it does */
        Mod(int tab, String key, String label, int bad, int start, String... values) { this.tab = tab; this.key = key; this.label = label; this.bad = bad; this.start = start; this.values = values; }
    }
    static final String[] TABS = { "GRAPHICS", "CITY AND SKY", "STYLE" };
    private static final String[] COLOURS = { "Auto", "Blue", "Red", "Purple", "Gold", "Orange", "White", "Pink", "Cyan", "Black", "Green", "Silver" };
    private static String[] hours() { String[] h = new String[25]; h[0] = "Auto"; for (int i = 0; i < 24; i++) h[i + 1] = i + ":00"; return h; }
    /** New ones go to the end: a code that players share is the places of the choices, one after the other. */
    static final Mod[] ALL = {
        new Mod(0, "shadow", "Shadows", 16, 0, "Auto", "Off", "Low", "High"),
        new Mod(0, "glow", "Light glow", 16, 0, "Auto", "Off", "On"),
        new Mod(0, "fog", "Clouds and fog", 16, 0, "Auto", "Off", "On"),
        new Mod(0, "fx", "Fire and smoke", 16, 0, "Auto", "Less", "Normal"),
        new Mod(0, "marks", "Burn marks", 16, 0, "Auto", "Few"),
        new Mod(0, "plants", "Trees and grass", 16, 2, "Auto", "Less", "Normal"),
        new Mod(0, "far", "Far things", 16, 0, "Auto", "Simple", "Detailed"),
        new Mod(0, "sharp", "Sharpness", 16, 0, "Auto", "Lower", "Higher", "Best"),
        new Mod(1, "npc", "NPCs", 0, 1, "Auto", "0", "1", "2", "3", "4", "5", "6", "7", "8"),
        new Mod(1, "cars", "AI cars", 0, 1, "Auto", "0%", "25%", "50%", "75%", "100%"),
        new Mod(1, "clock", "Time of day", 1, 0, hours()),
        new Mod(1, "sky", "Weather", 2, 0, "Auto", "Clear", "Cloudy", "Overcast", "Fog", "Light rain", "Rain", "Storm", "Light snow", "Snow", "Blizzard", "Sandstorm", "Changing"),
        new Mod(2, "body", "Alien size", 4, 0, "Auto", "30%", "50%", "75%", "125%", "150%", "200%", "250%", "300%"),
        new Mod(1, "cool", "Cool mode", 0, 0, "Off", "On", "Strong"),
        new Mod(2, "look", "Picture style", 0, 0, "Auto", "Comic", "Black and white", "Warm", "Cold", "Vivid", "Old film"),
        new Mod(2, "bright", "Brightness", 0, 0, "Auto", "Darker", "A little darker", "A little brighter", "Brighter"),
        new Mod(2, "omni", "Omnitrix colour", 32, 0, COLOURS),
        new Mod(2, "omni2", "Second colour", 32, 0, COLOURS),
        new Mod(2, "omnifx", "Omnitrix light", 32, 0, "Still", "Fading", "Rainbow"),
        new Mod(2, "hair", "Ben's hair", 0, 0, "Auto", "Blue", "Green", "Pink", "Purple", "Rainbow", "White"),
        new Mod(2, "clothes", "Ben's shirt", 32, 0, COLOURS),
        new Mod(2, "eyes", "Ben's eyes", 32, 0, COLOURS),
        new Mod(2, "special", "Albedo mode", 32, 0, "Off", "On"),
        new Mod(1, "space", "Galaxy sky", 0, 0, "Off", "On"),
        new Mod(2, "skin", "Ben's model", 0, 0, "Game's own", "Classic Ben", "Classic Ben 2"),
    };
    /** what MAX FPS, BALANCED and BEST LOOK choose: graphics, people and cars; the others stay as they are */
    static final String[] QUICK = { "MAX FPS", "BALANCED", "BEST LOOK" };
    private static final int[][] QUICKS = { { 1, 1, 1, 1, 1, 1, 1, 1, 3, 2 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 2, 2, 2, 2, 0, 2, 2, 2, 0, 0 } };
    /** Cool mode: the phone is hot, so these win over what was chosen. */
    static volatile boolean hot;
    private static final String[] COOLER = { "shadow", "fog", "fx", "far" };
    private Mods() { }

    @SuppressWarnings("deprecation")
    static SharedPreferences prefs(Context c) { return c.getSharedPreferences("mods", Context.MODE_MULTI_PROCESS); }
    static boolean on(Context c) { return prefs(c).getBoolean("on", false); }
    static void turn(Context c) { prefs(c).edit().putBoolean("on", !on(c)).commit(); }
    static Mod of(String key) { for (Mod m : ALL) if (m.key.equals(key)) return m; return null; }
    /** what is chosen; 0 while the mod menu is off */
    private static int value(Context c, String key) {
        if (!on(c)) return 0;
        int v = chosen(c, key);
        if (!hot || prefs(c).getInt("cool", 0) == 0) return v;
        for (String k : COOLER) if (k.equals(key)) return 1;
        if (key.equals("npc")) return v == 0 ? 4 : Math.min(v, 4);     // three people on a path
        if (key.equals("cars")) return v == 0 ? 2 : Math.min(v, 2);    // one car of four
        return v;
    }
    /** @return whether that changes anything now */
    static boolean heat(Context c, int tenths) {
        boolean h = hot ? tenths > 375 : tenths >= 390, other = h != hot;
        hot = h;
        return other && on(c) && chosen(c, "cool") > 0;
    }
    /* ---- all the choices as a short code: a letter or digit for each, and one at the end that tells typing mistakes ---- */
    private static final String SIGNS = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ";      // no I and no O
    private static char check(String s) { int n = 7; for (int i = 0; i < s.length(); i++) n = (n * 31 + s.charAt(i)) % 9973; return SIGNS.charAt(n % SIGNS.length()); }
    static String code(Context c) {
        StringBuilder b = new StringBuilder();
        for (Mod m : ALL) b.append(SIGNS.charAt(chosen(c, m.key)));
        return "GALVAN-" + b + check(b.toString());
    }
    /** @return false: that is no such code, and nothing was changed. A code of an older version is shorter: what it does not know stays Auto. */
    static boolean use(Context c, String text) {
        if (text == null) return false;
        java.util.regex.Matcher f = java.util.regex.Pattern.compile("GALVAN-([0-9A-Z]{8,60})").matcher(text.toUpperCase(java.util.Locale.ROOT));
        if (!f.find()) return false;
        String s = f.group(1), v = s.substring(0, s.length() - 1);
        if (check(v) != s.charAt(s.length() - 1) || v.length() > ALL.length) return false;
        SharedPreferences.Editor e = prefs(c).edit();
        for (int i = 0; i < ALL.length; i++) {
            int x = i < v.length() ? SIGNS.indexOf(v.charAt(i)) : 0;
            if (x < 0 || x >= ALL[i].values.length) return false;
            e.putInt(ALL[i].key, x).remove("bad_" + ALL[i].key);
        }
        return e.commit();
    }
    static void reset(Context c) { SharedPreferences.Editor e = prefs(c).edit(); for (Mod m : ALL) e.remove(m.key).remove("bad_" + m.key); e.commit(); }
    static void keep(Context c) { prefs(c).edit().putString("mine", code(c)).commit(); }
    static boolean mine(Context c) { return use(c, prefs(c).getString("mine", null)); }
    /** a surprise: only what makes the game no slower */
    static void surprise(Context c) {
        java.util.Random r = new java.util.Random();
        SharedPreferences.Editor e = prefs(c).edit();
        for (String k : new String[] { "clock", "sky", "body", "look", "omni", "omni2", "omnifx", "hair", "clothes", "eyes" }) e.putInt(k, r.nextInt(of(k).values.length)).remove("bad_" + k);
        e.commit();
    }
    /** the buttons that launcher and game share. @return what to say, or null */
    static String press(Context c, String what) {
        switch (what) {
            case "reset": reset(c); return "Everything is back to Auto";
            case "random": surprise(c); return null;
            case "keep": keep(c); return "Saved as MY MODE";
            case "mine": return mine(c) ? null : "Nothing is saved yet: press SAVE first";
            case "copy":
                ((android.content.ClipboardManager) c.getSystemService(Context.CLIPBOARD_SERVICE)).setPrimaryClip(android.content.ClipData.newPlainText("GALVAN", code(c)));
                return "Your code is copied: send it to your friends";
            case "paste": {
                android.content.ClipData d = ((android.content.ClipboardManager) c.getSystemService(Context.CLIPBOARD_SERVICE)).getPrimaryClip();
                CharSequence s = d != null && d.getItemCount() > 0 ? d.getItemAt(0).coerceToText(c) : null;
                return use(c, s == null ? null : s.toString()) ? "The code is used" : "No GALVAN code found: copy one first";
            }
            default: return null;
        }
    }
    static int chosen(Context c, String key) { Mod m = of(key); return Math.max(0, Math.min(m.values.length - 1, prefs(c).getInt(key, 0))); }
    /** one further, or one back */
    static void step(Context c, String key, int by) {
        Mod m = of(key);
        if (m == null) return;
        int n = m.values.length;
        SharedPreferences.Editor e = prefs(c).edit().putInt(key, (chosen(c, key) + by + n) % n).remove("bad_" + key);
        if ("skin".equals(key) && (chosen(c, key) + by + n) % n > 0) e.putInt("special", 0);   // a new model: no Albedo mode on it
        if ("special".equals(key) && value(c, "skin") > 0) e.putInt("special", 0);
        if ("special".equals(key)) for (String k : new String[] { "hair", "clothes", "eyes", "omni", "omni2" }) e.remove(k);   // Special Ben on or off: Ben's own look comes back when it goes off
        e.commit();
    }
    static void quick(Context c, int q) {
        if (q < 0 || q >= QUICKS.length) return;
        SharedPreferences.Editor e = prefs(c).edit();
        for (int i = 0; i < QUICKS[q].length; i++) e.putInt(ALL[i].key, QUICKS[q][i]).remove("bad_" + ALL[i].key);
        e.commit();
    }
    /** which of the three it is now, -1: the player's own */
    static int quickNow(Context c) {
        for (int q = 0; q < QUICKS.length; q++) {
            int i = 0;
            while (i < QUICKS[q].length && chosen(c, ALL[i].key) == QUICKS[q][i]) i++;
            if (i == QUICKS[q].length) return q;
        }
        return -1;
    }
    static boolean bad(Context c, Mod m) { return prefs(c).getBoolean("bad_" + m.key, false); }
    /** what the game could not do, so that the launcher tells it too */
    static void tellBad(Context c, int bits) {
        SharedPreferences.Editor e = prefs(c).edit();
        for (Mod m : ALL) if (m.bad != 0 && m.bad != 16 && (bits & m.bad) != 0) e.putBoolean("bad_" + m.key, true);
        e.commit();
    }
    static JSONObject json(Context c) throws JSONException {
        JSONArray a = new JSONArray();
        for (Mod m : ALL) a.put(new JSONObject().put("k", m.key).put("l", m.label).put("v", m.values[chosen(c, m.key)]).put("i", chosen(c, m.key)).put("n", m.values.length).put("bad", bad(c, m)).put("tab", m.tab).put("start", m.start));
        return new JSONObject().put("on", on(c)).put("quick", quickNow(c)).put("code", code(c)).put("mine", prefs(c).contains("mine")).put("all", a);
    }

    /* ---- what it means for the engine ---- */
    /** Settings that the ini file does not name: what the engine has by itself. */
    private static final String[] USUAL = { "r.Fog=1", "fx.Niagara.DecalRenderer.Enabled=1", "foliage.LODDistanceScale=1", "foliage.CullDistanceScale=1", "grass.Enable=1" };
    private static String[] settings(Context c) {
        String s = "";
        switch (value(c, "shadow")) {
            case 1: s += "r.ShadowQuality=0;"; break;
            case 2: s += "r.ShadowQuality=1;r.Shadow.CSM.MaxCascades=1;r.Shadow.MaxCSMResolution=1024;r.Shadow.MaxResolution=512;r.Shadow.DistanceScale=0.6;"; break;
            case 3: s += "r.ShadowQuality=3;r.Shadow.CSM.MaxCascades=2;r.Shadow.MaxCSMResolution=2048;r.Shadow.MaxResolution=1024;r.Shadow.DistanceScale=1;"; break;
        }
        switch (value(c, "glow")) { case 1: s += "r.BloomQuality=0;"; break; case 2: s += "r.BloomQuality=3;"; break; }
        switch (value(c, "fog")) { case 1: s += "r.Fog=0;r.VolumetricFog=0;r.VolumetricCloud=0;"; break; case 2: s += "r.Fog=1;r.VolumetricFog=1;r.VolumetricCloud=1;"; break; }
        switch (value(c, "fx")) { case 1: s += "fx.Niagara.QualityLevel=0;r.ParticleLODBias=2;"; break; case 2: s += "fx.Niagara.QualityLevel=2;r.ParticleLODBias=0;"; break; }
        if (value(c, "marks") == 1) s += "fx.Niagara.DecalRenderer.Enabled=0;";
        switch (value(c, "plants")) {
            case 1: s += "foliage.DensityScale=0.2;foliage.LODDistanceScale=0.25;foliage.CullDistanceScale=0.4;grass.Enable=0;"; break;
            case 2: s += "foliage.DensityScale=0.8;foliage.LODDistanceScale=1;foliage.CullDistanceScale=1;grass.Enable=1;"; break;
        }
        switch (value(c, "far")) {
            case 1: s += "r.ViewDistanceScale=0.35;r.StaticMeshLODDistanceScale=3;r.SkeletalMeshLODBias=2;"; break;
            case 2: s += "r.ViewDistanceScale=1;r.StaticMeshLODDistanceScale=1;r.SkeletalMeshLODBias=0;"; break;
        }
        return s.isEmpty() ? new String[0] : s.split(";");
    }
    /** What changes while the game runs. Not trees and grass: that stopped the game for a second (0.3.33's log). */
    private static final String[] TOUCHED = { "r.ShadowQuality", "r.Shadow.CSM.MaxCascades", "r.Shadow.MaxCSMResolution", "r.Shadow.MaxResolution", "r.Shadow.DistanceScale",
        "r.BloomQuality", "r.Fog", "r.VolumetricFog", "r.VolumetricCloud", "fx.Niagara.QualityLevel", "r.ParticleLODBias", "fx.Niagara.DecalRenderer.Enabled",
        "r.ViewDistanceScale", "r.StaticMeshLODDistanceScale", "r.SkeletalMeshLODBias" };
    private static LinkedHashMap<String, String> preset = new LinkedHashMap<>();     // without mods: where "Auto" goes back to
    private static int presetScale;
    static volatile boolean half;                                  // the heat test tries a small picture
    private static int scale(Context c) { if (half) return 45; int v = value(c, "sharp"); return v == 0 ? presetScale : Math.max(40, Math.min(100, presetScale * (v == 1 ? 85 : v == 2 ? 120 : 140) / 100)); }

    /** For the ini file: the player's choices over the preset's. @return the percent of the size that is drawn */
    static int over(Context c, LinkedHashMap<String, String> set, int scale) {
        preset = new LinkedHashMap<>(); presetScale = scale;
        for (String v : USUAL) preset.put(v.substring(0, v.indexOf('=')), v);
        preset.putAll(set);
        for (String v : settings(c)) set.put(v.substring(0, v.indexOf('=')), v);
        set.put("r.ScreenPercentage", "r.ScreenPercentage=" + scale(c));
        return scale(c);
    }
    /** The galaxy sky's pictures, where the game finds them as C:\\Temp (game_unlock.c, set_space). */
    private static void skyPictures(Context c) {
        java.io.File d = new java.io.File(c.getExternalFilesDir(null), "user/C/Temp");
        d.mkdirs();
        for (String[] f : new String[][] { { "sky/moon.png", "galvan_moon.png" }, { "sky/night.jpg", "galvan_night.jpg" } }) {
            java.io.File to = new java.io.File(d, f[1]);
            try (java.io.InputStream in = c.getAssets().open(f[0])) {
                if (to.length() == in.available()) continue;
                try (java.io.OutputStream out = new java.io.FileOutputStream(to)) { byte[] b = new byte[65536]; int n; while ((n = in.read(b)) > 0) out.write(b, 0, n); }
            } catch (java.io.IOException e) { android.util.Log.w("Mods", "sky picture " + f[0] + ": " + e); }
        }
    }
    static final String[] SKINS = { null, "ClassicBen", "BenModel2" };
    /** Ben's model from a mod pack, put in place before the game starts: the pack Download/Galvan/Mods/<name>/zGalvan_<name>_P.pak,
     *  .utoc and .ucas goes into the game's Paks (the other one is taken out), and its pictures (textures/<slot>.png) go to
     *  C:\\Temp\\skin, where game_unlock.c gives them to his body. Returns what it did, for the log; null when nothing was chosen. */
    static String skinPacks(Context c, java.io.File game) {
        final int skin = value(c, "skin");
        java.io.File paks = new java.io.File(game, "Galvan/Content/Paks"), pics = new java.io.File(c.getExternalFilesDir(null), "user/C/Temp/skin");
        StringBuilder log = new StringBuilder();
        for (int k = 1; k < SKINS.length; k++) if (k != skin)
            for (String x : new String[] { "pak", "utoc", "ucas" }) { java.io.File f = new java.io.File(paks, "zGalvan_" + SKINS[k] + "_P." + x); if (f.delete()) log.append("took out ").append(f.getName()).append('\n'); }
        java.io.File[] old = pics.listFiles();
        if (old != null) for (java.io.File f : old) f.delete();
        prefs(c).edit().putBoolean("skin_ready", false).commit();
        if (skin <= 0 || skin >= SKINS.length) return log.length() > 0 ? log.toString() : null;
        java.io.File from = null;
        for (java.io.File d : new java.io.File[] { new java.io.File(Launcher.downloadHome(), "Mods/" + SKINS[skin]), new java.io.File(game, "Mods/" + SKINS[skin]),
                new java.io.File(Launcher.downloadHome(), "Mods"), new java.io.File(game, "Mods") })
            if (new java.io.File(d, "zGalvan_" + SKINS[skin] + "_P.utoc").isFile()) { from = d; break; }
        if (from == null) return log.append("no pack for ").append(SKINS[skin]).append(" in Download/Galvan/Mods").toString();
        int n = 0;
        for (String x : new String[] { "pak", "utoc", "ucas" }) {
            java.io.File a = new java.io.File(from, "zGalvan_" + SKINS[skin] + "_P." + x), b = new java.io.File(paks, a.getName());
            if (!a.isFile()) { log.append("missing ").append(a.getName()).append('\n'); continue; }
            if (copy(a, b)) n++; else log.append("could not copy ").append(a.getName()).append('\n');
        }
        java.io.File[] t = new java.io.File(from, "textures").listFiles();
        int np = 0;
        pics.mkdirs();
        if (t != null) for (java.io.File f : t) if (f.getName().endsWith(".png") && copy(f, new java.io.File(pics, f.getName()))) np++;
        prefs(c).edit().putBoolean("skin_ready", n == 3 && np > 0).commit();
        return log.append(SKINS[skin]).append(": ").append(n).append(" pack files from ").append(from).append(", ").append(np).append(" pictures").toString();
    }
    private static boolean copy(java.io.File a, java.io.File b) {
        if (b.isFile() && b.length() == a.length() && b.lastModified() >= a.lastModified()) return true;
        try (java.io.InputStream in = new java.io.FileInputStream(a); java.io.OutputStream out = new java.io.FileOutputStream(b)) {
            byte[] x = new byte[1 << 20]; int k; while ((k = in.read(x)) > 0) out.write(x, 0, k); return true;
        } catch (java.io.IOException e) { android.util.Log.w("Mods", "copy " + a + ": " + e); return false; }
    }
    /** For the running game (game_unlock.c, w64_mods). */
    static String lines(Context c, boolean hud) {
        LinkedHashMap<String, String> now = new LinkedHashMap<>();
        for (String k : TOUCHED) if (preset.containsKey(k)) now.put(k, preset.get(k));
        for (String v : settings(c)) { String k = v.substring(0, v.indexOf('=')); if (now.containsKey(k)) now.put(k, v); }
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, String> e : now.entrySet()) b.append(e.getValue().replace('=', ' ')).append('\n');
        int npc = value(c, "npc"), cars = value(c, "cars");
        final boolean space = value(c, "space") == 1;              // the galaxy sky: at night and clear, unless a time or a weather is chosen
        if (space) skyPictures(c);
        // a model of Ben's from a mod pack (skinPacks): his own colours stay. Only when the pack was put in place: without it the game
        // has its own Ben, and hiding his parts left only his arms (0.3.43's test)
        final int skin = prefs(c).getBoolean("skin_ready", false) ? value(c, "skin") : 0;
        final boolean special = skin == 0 && value(c, "special") == 1;          // Special Ben: white hair, red clothes, red eyes, the aliens' eyes red too
        b.append("@scale ").append(scale(c)).append("\n@npc ").append(npc - 1).append("\n@cars ").append(cars == 0 ? -1 : (cars - 1) * 25)
         .append("\n@marks ").append(value(c, "marks") == 1 ? 3 : 12).append("\n@hour ").append(value(c, "clock") == 0 ? (space ? 2300 : -1) : (value(c, "clock") - 1) * 100)
         .append("\n@weather ").append(value(c, "sky") == 0 && space ? 1 : value(c, "sky")).append("\n@space ").append(space ? 1 : 0).append("\n@size ").append(new int[] { 100, 30, 50, 75, 125, 150, 200, 250, 300 }[value(c, "body")]).append("\n@hud ").append(hud ? 1 : 0)
         .append("\n@omni ").append(special ? 2 : value(c, "omni")).append("\n@omni2 ").append(special ? 9 : value(c, "omni2")).append("\n@omnifx ").append(value(c, "omnifx")).append("\n@hair ").append(special ? 6 : skin > 0 ? 0 : value(c, "hair")).append("\n@clothes ").append(special ? 2 : skin > 0 ? 0 : value(c, "clothes")).append("\n@eyes ").append(special ? 2 : skin > 0 ? 0 : value(c, "eyes")).append("\n@special ").append(special ? 1 : 0).append("\n@skin ").append(skin)
         .append("\n@calm ").append(value(c, "cool") == 2 || (hot && value(c, "cool") == 1) ? 1 : 0);     // 20 pictures shown at 40: a third less work
        int look = value(c, "look");                               // comic, strength of the colours, warm or cold
        b.append("\n@comic ").append(look == 1 ? 1 : 0).append("\n@colour ").append(new String[] { "1", "1.15", "0", "1.05", "0.95", "1.45", "0.35" }[look])
         .append("\n@warm ").append(new String[] { "0", "0", "0", "1", "-1", "0", "1.4" }[look])
         .append("\n@bright ").append(new String[] { "1", "0.75", "0.88", "1.12", "1.25" }[value(c, "bright")]).append('\n');
        return b.toString();
    }
}
