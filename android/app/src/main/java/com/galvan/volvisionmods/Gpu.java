package com.galvan.volvisionmods;

import android.content.Context;
import android.content.SharedPreferences;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Build;

/**
 * The graphics chip's name ("Mali-G57 MC2"), asked once from OpenGL and kept, and how strong a Mali is: the start settings and
 * the picture settings differ (WdActivity.writeEngineIni).
 */
final class Gpu {
    static final int NOT_MALI = 0, STRONG = 1, MID = 2, WEAK = 3;
    private Gpu() { }

    static String name(Context c) {
        SharedPreferences p = c.getSharedPreferences(Launcher.PREFS, Context.MODE_PRIVATE);
        String key = Build.FINGERPRINT;
        if (key.equals(p.getString("gpu_name_for", ""))) return p.getString("gpu_name", "");
        String n = ask();
        if (!n.isEmpty()) p.edit().putString("gpu_name", n).putString("gpu_name_for", key).apply();
        return n;
    }

    /** Weak: about a quarter of the test phone's Adreno 725 or less. Mid: up to about its speed. */
    static int mali(String name) {
        String s = name == null ? "" : name;
        if (s.contains("Immortalis")) return STRONG;
        int at = s.indexOf("Mali");
        if (at < 0) return NOT_MALI;
        s = s.substring(at + 4);
        if (s.matches(".*G1-?\\s?(Ultra|Premium|Pro).*")) return STRONG;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("G(\\d+)").matcher(s);
        if (!m.find() || m.group(1).length() > 4) return WEAK;             /* Mali-T..., older */
        int g = Integer.parseInt(m.group(1));
        java.util.regex.Matcher k = java.util.regex.Pattern.compile("M[CP]\\s?(\\d{1,2})").matcher(s);
        int cores = k.find() ? Integer.parseInt(k.group(1)) : 0;
        if (g < 76 || g == 310 || g == 510) return WEAK;
        if (g == 610 || g == 615) return cores != 0 && cores <= 2 ? WEAK : MID;
        if (g == 710 || g == 715 || g == 720 || g == 725 || g == 925) return cores != 0 && cores <= 6 ? MID : STRONG;
        return MID;                                                        /* G76, G77, G78 and what is not known */
    }

    private static String ask() {
        EGLDisplay d = EGL14.EGL_NO_DISPLAY;
        EGLContext x = EGL14.EGL_NO_CONTEXT;
        EGLSurface s = EGL14.EGL_NO_SURFACE;
        String r = null;
        try {
            d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
            int[] v = new int[2];
            if (!EGL14.eglInitialize(d, v, 0, v, 1)) return "";
            EGLConfig[] c = new EGLConfig[1];
            int[] want = { EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE };
            if (!EGL14.eglChooseConfig(d, want, 0, c, 0, 1, v, 0) || v[0] < 1) return "";
            x = EGL14.eglCreateContext(d, c[0], EGL14.EGL_NO_CONTEXT, new int[] { EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE }, 0);
            s = EGL14.eglCreatePbufferSurface(d, c[0], new int[] { EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE }, 0);
            if (EGL14.eglMakeCurrent(d, s, s, x)) r = GLES20.glGetString(GLES20.GL_RENDERER);
        } catch (Throwable ignored) {
        } finally {
            /* (no eglTerminate: the launcher's own window uses this display) */
            try {
                if (d != EGL14.EGL_NO_DISPLAY) {
                    EGL14.eglMakeCurrent(d, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                    if (s != null && s != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(d, s);
                    if (x != null && x != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(d, x);
                }
            } catch (Throwable ignored) { }
        }
        return r == null ? "" : r.trim();
    }
}
