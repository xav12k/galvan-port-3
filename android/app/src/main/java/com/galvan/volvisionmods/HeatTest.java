package com.galvan.volvisionmods;

import android.content.Context;
import android.os.BatteryManager;
import android.os.Handler;
import android.os.Looper;

/**
 * What makes the phone warm? This measures it: the battery's current and voltage while the game runs in one way after the other, 25 s
 * each, the first 7 s of each left out. The results go to the log. And without a test: the power every 30 s, and whether it is charged
 * (that heats too). Nothing leaves the phone.
 */
final class HeatTest {
    private static final String[] NAME = { "normal", "no made pictures", "20 shown at 40", "main thread on a middle core", "workers on the little cores", "small picture", "all of it", "normal again" };
    private static final int[] WHAT = { 16, 1, 2, 4, 8, 32, 47, 16 };
    private static final int EACH = 25000, SKIP = 7000;
    private final WdActivity game;
    private final Handler h = new Handler(Looper.getMainLooper());
    private final BatteryManager bm;
    private double sum; private int n, step = -1; private long since;
    private Runnable over;
    volatile int milliVolt, plugged;

    HeatTest(WdActivity game) { this.game = game; bm = (BatteryManager) game.getSystemService(Context.BATTERY_SERVICE); h.postDelayed(tick, 30000); }

    boolean runs() { return step >= 0; }
    /** @return what to say */
    String start(Runnable over) {
        if (runs()) { stop(); return "The heat test was stopped"; }
        if (plugged != 0) return "Take the charger off first: charging heats too";
        this.over = over;
        step = 0; begin();
        return "Heat test: stand still in the city for 4 minutes and touch nothing";
    }
    void stop() {
        if (!runs()) return;
        step = -1; Mods.half = false;
        game.sendMods(); WdActivity.nativeTest(0, null);
        sum = 0; n = 0; since = System.currentTimeMillis();
    }
    void close() { h.removeCallbacks(tick); }
    private void begin() {
        sum = 0; n = 0; since = System.currentTimeMillis();
        boolean half = (WHAT[step] & 32) != 0;
        if (half != Mods.half) { Mods.half = half; game.sendMods(); }
        WdActivity.nativeTest(WHAT[step], null);
    }
    private double milliWatt() {
        long c = bm == null ? 0 : bm.getLongProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
        if (c == Long.MIN_VALUE || c == 0 || milliVolt <= 0) return 0;
        double milliAmpere = Math.abs((double) c);
        if (milliAmpere > 20000) milliAmpere /= 1000;              // (most phones: millionths, some: thousandths)
        return milliAmpere * milliVolt / 1000;
    }
    private final Runnable tick = this::look;
    private void look() {
        long now = System.currentTimeMillis();
        if (since == 0) since = now;
        double w = milliWatt();
        if (w > 0 && (!runs() || now - since > SKIP)) { sum += w; n++; }
        try {
            if (now - since >= (runs() ? EACH : 30000)) {
                String mw = n > 0 ? Math.round(sum / n) + " mW" : "no number from this phone";
                if (!runs()) {
                    WdActivity.nativeTest(0, mw + (plugged != 0 ? ", on the charger" : ""));
                    sum = 0; n = 0; since = now;
                } else {
                    WdActivity.nativeTest(WHAT[step], "test " + (step + 1) + " of " + NAME.length + ", " + NAME[step] + ": " + mw);
                    if (plugged != 0 || ++step == NAME.length) { stop(); if (over != null) over.run(); }
                    else begin();
                }
            }
        } catch (UnsatisfiedLinkError ignored) { /* the game is not loaded yet */ }
        h.postDelayed(tick, runs() ? 500 : 2000);
    }
}
