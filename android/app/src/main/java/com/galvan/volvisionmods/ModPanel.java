package com.galvan.volvisionmods;

import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** The mod menu over the running game: a column at the right side, so that the change is seen in the picture beside it. */
final class ModPanel extends FrameLayout {
    private final WdActivity game;
    private final LinearLayout list;
    private final TextView note;
    private final float d;
    private final Runnable close;

    ModPanel(WdActivity game, Runnable close) {
        super(game);
        this.game = game; this.close = close;
        d = getResources().getDisplayMetrics().density;
        setBackgroundColor(0xE8061A0A);
        setClickable(true);                                       // (a finger here does not move the player)
        LinearLayout all = new LinearLayout(game);
        all.setOrientation(LinearLayout.VERTICAL);
        all.setPadding(px(14), px(8), px(14), px(6));
        LinearLayout top = row();
        TextView t = text("MOD MENU", 17f, 0xFFE4FF5A);
        top.addView(t, new LinearLayout.LayoutParams(0, px(38), 1f));
        top.addView(button("\u2715", close, false), new LinearLayout.LayoutParams(px(44), px(34)));
        all.addView(top);
        LinearLayout quick = row();
        for (int i = 0; i < Mods.QUICK.length; i++) {
            final int q = i;
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, px(34), 1f);
            if (i > 0) p.leftMargin = px(6);
            quick.addView(button(Words.t(Mods.QUICK[i]), () -> { Mods.quick(game, q); changed(); }, false), p);
        }
        all.addView(quick);
        list = new LinearLayout(game);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView s = new ScrollView(game);
        s.addView(list);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        p.topMargin = px(6);
        all.addView(s, p);
        note = text("", 11f, 0xFFB9F5A8);
        note.setMinLines(2);
        all.addView(note);
        addView(all, new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        draw();
    }
    private int px(float v) { return Math.round(v * d); }
    private LinearLayout row() { LinearLayout l = new LinearLayout(game); l.setGravity(Gravity.CENTER_VERTICAL); return l; }
    private TextView text(String s, float size, int color) {
        TextView t = new TextView(game);
        t.setText(s); t.setTextSize(size); t.setTextColor(color); t.setTypeface(null, Typeface.BOLD); t.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        return t;
    }
    private TextView button(String s, Runnable does, boolean lit) {
        TextView t = text(s, 12f, lit ? 0xFF052408 : Color.WHITE);
        t.setGravity(Gravity.CENTER); t.setSingleLine(true);
        GradientDrawable g = new GradientDrawable();
        g.setColor(lit ? 0xFF9DFF3A : 0xFF12401A); g.setStroke(Math.max(1, px(1)), 0xFF41C41F); g.setCornerRadius(px(3));
        t.setBackground(g);
        t.setOnClickListener(v -> does.run());
        return t;
    }
    private void line(String label, String value, boolean own, boolean bad, Runnable back, Runnable on) {
        LinearLayout l = row();
        l.setPadding(px(8), 0, 0, 0);
        l.setBackgroundColor(0x18FFFFFF);
        TextView name = text(label, 13f, Color.WHITE);
        name.setMaxLines(2);
        l.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));
        l.addView(button("\u2039", back, false), new LinearLayout.LayoutParams(px(36), px(34)));
        TextView v = text(value, 12.5f, bad ? 0xFFFFB08A : own ? 0xFFE4FF5A : 0xFF9DDC8C);
        v.setGravity(Gravity.CENTER); v.setMaxLines(2);
        l.addView(v, new LinearLayout.LayoutParams(px(82), ViewGroup.LayoutParams.MATCH_PARENT));
        l.addView(button("\u203A", on, false), new LinearLayout.LayoutParams(px(36), px(34)));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(40));
        p.bottomMargin = px(4);
        list.addView(l, p);
    }
    private void draw() {
        list.removeAllViews();
        buttons(new String[] { "RANDOM", "random" }, new String[] { "MY MODE", "mine" }, new String[] { "SAVE", "keep" }, new String[] { "RESET", "reset" });
        buttons(new String[] { "MOVIE MODE", "movie" }, new String[] { "COPY CODE", "copy" }, new String[] { "USE CODE", "paste" });
        buttons(new String[] { "HEAT TEST (4 min)", "heat" });
        Runnable hud = () -> { game.hud = !game.hud; changed(); };
        line(Words.t("Signs on the screen"), Words.t(game.hud ? "On" : "Off"), !game.hud, false, hud, hud);
        for (int tab = 0; tab < Mods.TABS.length; tab++) {
          TextView head = text(Words.t(Mods.TABS[tab]), 11f, 0xFF9FE08C);
          list.addView(head, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(24)));
          for (Mods.Mod m : Mods.ALL) {
            if (m.tab != tab) continue;
            int is = Mods.chosen(game, m.key);
            line(Words.t(m.label), Words.t(Mods.bad(game, m) ? "does not work here" : m.values[is]), is != 0, Mods.bad(game, m),
                () -> change(m, -1), () -> change(m, 1));
          }
        }
    }
    private void buttons(String[]... what) {
        LinearLayout l = row();
        for (int i = 0; i < what.length; i++) {
            final String k = what[i][1];
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, px(32), 1f);
            if (i > 0) p.leftMargin = px(5);
            l.addView(button(Words.t(what[i][0]), () -> press(k), false), p);
        }
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(36));
        list.addView(l, p);
    }
    private void press(String what) {
        if (what.equals("movie")) { game.movieMode(); return; }
        if (what.equals("heat")) { android.widget.Toast.makeText(game, Words.t(game.heatTest()), android.widget.Toast.LENGTH_LONG).show(); close.run(); return; }
        String say = Mods.press(game, what);
        note.setText(say == null ? "" : Words.t(say));
        changed();
    }
    private void change(Mods.Mod m, int by) {
        Mods.step(game, m.key, by);
        note.setText(m.start == 1 ? Words.t("Less of it works in some seconds, more of it when the game starts again") : m.start == 2 ? Words.t("Works when the game starts again") : "");
        changed();
    }
    private final Runnable look = this::look;
    private void look() {
        Mods.tellBad(game, WdActivity.nativeModsBad());
        if (getParent() != null) draw();
    }
    private void changed() {
        game.sendMods();
        draw();
        removeCallbacks(look);
        postDelayed(look, 5000);                                  // the game has tried it by then
    }
}
