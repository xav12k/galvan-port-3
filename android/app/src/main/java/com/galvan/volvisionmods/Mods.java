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
        final String key, label; final String[] values; final int bad; final boolean restart;
        /** @param bad the bit of nativeModsBad that says it did not work  @param restart more of it needs a new start */
        Mod(String key, String label, int bad, boolean restart, String... values) { this.key = key; this.label = label; this.bad = bad; this.restart = restart; this.values = values; }
    }
    static final Mod[] ALL = {
        new Mod("shadow", "Shadows", 16, false, "Auto", "Off", "Low", "High"),
        new Mod("glow", "Light glow", 16, false, "Auto", "Off", "On"),
        new Mod("fog", "Clouds and fog", 16, false, "Auto", "Off", "On"),
        new Mod("fx", "Fire and smoke", 16, false, "Auto", "Less", "Normal"),
        new Mod("marks", "Burn marks", 16, false, "Auto", "Few"),
        new Mod("plants", "Trees and grass", 16, true, "Auto", "Less", "Normal"),
        new Mod("far", "Far things", 16, false, "Auto", "Simple", "Detailed"),
        new Mod("sharp", "Sharpness", 16, false, "Auto", "Lower", "Higher", "Best"),
        new Mod("npc", "NPCs", 0, true, "Auto", "0", "1", "2", "3", "4", "5", "6", "7", "8"),
        new Mod("cars", "AI cars", 0, true, "Auto", "0%", "25%", "50%", "75%", "100%"),
        new Mod("hour", "Time of day", 1, false, "Auto", "Morning", "Day", "Sunset", "Night"),
        new Mod("weather", "Weather", 2, true, "Auto", "Clear", "Rain", "Storm", "Snow"),
        new Mod("size", "Alien size", 4, false, "Auto", "Small", "Big", "Giant"),
    };
    /** what MAX FPS, BALANCED and BEST LOOK choose; time, weather and size stay as they are */
    static final String[] QUICK = { "MAX FPS", "BALANCED", "BEST LOOK" };
    private static final int[][] QUICKS = { { 1, 1, 1, 1, 1, 1, 1, 1, 3, 2 }, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 3, 2, 2, 2, 0, 2, 2, 2, 9, 5 } };
    private Mods() { }

    @SuppressWarnings("deprecation")
    static SharedPreferences prefs(Context c) { return c.getSharedPreferences("mods", Context.MODE_MULTI_PROCESS); }
    static boolean on(Context c) { return prefs(c).getBoolean("on", false); }
    static void turn(Context c) { prefs(c).edit().putBoolean("on", !on(c)).commit(); }
    static Mod of(String key) { for (Mod m : ALL) if (m.key.equals(key)) return m; return null; }
    /** what is chosen; 0 while the mod menu is off */
    private static int value(Context c, String key) { return on(c) ? chosen(c, key) : 0; }
    static int chosen(Context c, String key) { Mod m = of(key); return Math.max(0, Math.min(m.values.length - 1, prefs(c).getInt(key, 0))); }
    /** one further, or one back */
    static void step(Context c, String key, int by) {
        Mod m = of(key);
        if (m == null) return;
        int n = m.values.length;
        prefs(c).edit().putInt(key, (chosen(c, key) + by + n) % n).remove("bad_" + key).commit();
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
        for (Mod m : ALL) a.put(new JSONObject().put("k", m.key).put("l", m.label).put("v", m.values[chosen(c, m.key)]).put("i", chosen(c, m.key)).put("n", m.values.length).put("bad", bad(c, m)));
        return new JSONObject().put("on", on(c)).put("quick", quickNow(c)).put("all", a);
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
    private static final String[] TOUCHED = { "r.ShadowQuality", "r.Shadow.CSM.MaxCascades", "r.Shadow.MaxCSMResolution", "r.Shadow.MaxResolution", "r.Shadow.DistanceScale",
        "r.BloomQuality", "r.Fog", "r.VolumetricFog", "r.VolumetricCloud", "fx.Niagara.QualityLevel", "r.ParticleLODBias", "fx.Niagara.DecalRenderer.Enabled",
        "foliage.LODDistanceScale", "foliage.CullDistanceScale", "grass.Enable", "r.ViewDistanceScale", "r.StaticMeshLODDistanceScale", "r.SkeletalMeshLODBias" };
    private static LinkedHashMap<String, String> preset = new LinkedHashMap<>();     // without mods: where "Auto" goes back to
    private static int presetScale;
    private static int scale(Context c) { int v = value(c, "sharp"); return v == 0 ? presetScale : Math.max(40, Math.min(100, presetScale * (v == 1 ? 85 : v == 2 ? 120 : 140) / 100)); }

    /** For the ini file: the player's choices over the preset's. @return the percent of the size that is drawn */
    static int over(Context c, LinkedHashMap<String, String> set, int scale) {
        preset = new LinkedHashMap<>(); presetScale = scale;
        for (String v : USUAL) preset.put(v.substring(0, v.indexOf('=')), v);
        preset.putAll(set);
        for (String v : settings(c)) set.put(v.substring(0, v.indexOf('=')), v);
        set.put("r.ScreenPercentage", "r.ScreenPercentage=" + scale(c));
        return scale(c);
    }
    /** For the running game (game_unlock.c, w64_mods). */
    static String lines(Context c, boolean hud) {
        LinkedHashMap<String, String> now = new LinkedHashMap<>();
        for (String k : TOUCHED) if (preset.containsKey(k)) now.put(k, preset.get(k));
        for (String v : settings(c)) { String k = v.substring(0, v.indexOf('=')); if (now.containsKey(k)) now.put(k, v); }
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, String> e : now.entrySet()) b.append(e.getValue().replace('=', ' ')).append('\n');
        int npc = value(c, "npc"), cars = value(c, "cars");
        b.append("@scale ").append(scale(c)).append("\n@npc ").append(npc - 1).append("\n@cars ").append(cars == 0 ? -1 : (cars - 1) * 25)
         .append("\n@marks ").append(value(c, "marks") == 1 ? 3 : 12).append("\n@hour ").append(new int[] { -1, 750, 1200, 1800, 2300 }[value(c, "hour")])
         .append("\n@weather ").append(value(c, "weather")).append("\n@size ").append(new int[] { 100, 60, 150, 220 }[value(c, "size")]).append("\n@hud ").append(hud ? 1 : 0).append('\n');
        return b.toString();
    }
}
