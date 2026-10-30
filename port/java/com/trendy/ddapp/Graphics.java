package com.trendy.ddapp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.view.Display;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.TreeSet;
import java.util.concurrent.locks.LockSupport;

/**
 * Resolution and frame-rate settings, for phones that can't hold the full-resolution, full-refresh
 * default. Opened from the "Graphics" button that build.py adds to the game's Back-button prompt.
 *
 * - Resolution scale: replaces the 100% that build.py used to force in JavaCallback_SetFixedSizeScale
 *   (the surface is sized once, so a change applies the next time the game starts).
 * - Frame rate: the window asks for the matching display mode, and the render thread waits before
 *   each swap where the panel stays faster than the cap (30 fps, or OEM "always high refresh"
 *   settings). Android clamps the EGL swap interval to 1, so that can't do it. Applies live.
 *
 * Compiled to patches/smali/com/trendy/ddapp/Graphics*.smali (see port/java/README.md).
 */
final class Graphics {
    private static final int[] SCALES = {100, 75, 50};

    private static volatile int fps = -1;  // 0 = the display's highest rate, -1 = not loaded yet
    private static long next;              // System.nanoTime() at which the next frame may be shown
    private static Display display;

    private static SharedPreferences prefs(Activity a) {
        return a.getSharedPreferences("ddport", Activity.MODE_PRIVATE);
    }

    /** From JavaCallback_SetFixedSizeScale: the render scale (the game's own request is ignored). */
    static float scale(Activity a) {
        return prefs(a).getInt("scale", 100) / 100f;
    }

    /** From onWindowFocusChanged: the display mode to ask for. */
    static float refreshRate(Activity a) {
        int f = cap(a);
        Integer[] rates = rates(a);
        return f == 0 ? rates[rates.length - 1] : Math.max(f, 60);
    }

    /** From JavaCallback_swapBuffers, on the render thread: holds frames back to the cap. */
    static void beforeSwap(Activity a) {
        int f = cap(a);
        if (display == null) display = a.getWindowManager().getDefaultDisplay();
        if (f == 0 || f >= display.getRefreshRate() - 1) return;  // vsync already limits it
        // ponytail: sleep-based pacing, may judder if the frame phase sits right on a vsync;
        // eglPresentationTimeANDROID (what Android's Swappy does) if that shows up
        long now = System.nanoTime();
        if (now >= next) {
            next = now + 1_000_000_000L / f;  // late (or first frame): restart the cadence
            return;
        }
        for (long d; (d = next - System.nanoTime()) > 0; ) LockSupport.parkNanos(d);
        next += 1_000_000_000L / f;
    }

    /** From the game's Back-button prompt (ddapp$17). */
    static void addButton(AlertDialog.Builder b, final Activity a) {
        b.setNeutralButton("Graphics", new DialogInterface.OnClickListener() {
            @Override
            public void onClick(DialogInterface d, int which) {
                show(a);
            }
        });
    }

    private static int cap(Activity a) {
        if (fps < 0) fps = prefs(a).getInt("fps", 0);
        return fps;
    }

    /** 30, 60 and every refresh rate the panel offers at its current resolution, ascending. */
    private static Integer[] rates(Activity a) {
        Display d = a.getWindowManager().getDefaultDisplay();
        Display.Mode cur = d.getMode();
        TreeSet<Integer> set = new TreeSet<>();
        set.add(30);
        set.add(60);
        for (Display.Mode m : d.getSupportedModes()) {
            if (m.getPhysicalWidth() == cur.getPhysicalWidth() && m.getPhysicalHeight() == cur.getPhysicalHeight()) {
                set.add(Math.round(m.getRefreshRate()));
            }
        }
        return set.toArray(new Integer[0]);
    }

    private static void show(final Activity a) {
        final SharedPreferences p = prefs(a);
        View game = a.findViewById(android.R.id.content);  // what the render scale applies to
        int w = game.getWidth(), h = game.getHeight();
        int pad = Math.round(20 * a.getResources().getDisplayMetrics().density);

        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(pad, pad / 2, pad, 0);

        box.addView(label(a, "Resolution (applies the next time the game starts)", pad));
        final RadioGroup scales = new RadioGroup(a);
        int scale = p.getInt("scale", 100);
        for (int s : SCALES) {
            scales.addView(option(a, s, s + "%  (" + w * s / 100 + " × " + h * s / 100 + ")", s == scale));
        }
        box.addView(scales);

        box.addView(label(a, "Frame rate", pad));
        final RadioGroup rates = new RadioGroup(a);
        Integer[] all = rates(a);
        int cur = cap(a) == 0 ? all[all.length - 1] : cap(a);
        for (int i = 0; i < all.length; i++) {
            String text = all[i] + " fps" + (i == all.length - 1 ? "  (default)" : "");
            rates.addView(option(a, all[i], text, all[i] == cur));
        }
        box.addView(rates);

        final int top = all[all.length - 1];
        ScrollView scroll = new ScrollView(a);  // a landscape phone can't fit every refresh rate
        scroll.addView(box);
        new AlertDialog.Builder(a)
                .setTitle("Graphics")
                .setView(scroll)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(android.R.string.ok, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface d, int which) {
                        int s = scales.getCheckedRadioButtonId(), r = rates.getCheckedRadioButtonId();
                        int f = r < 0 || r == top ? 0 : r;
                        p.edit().putInt("scale", s < 0 ? 100 : s).putInt("fps", f).apply();
                        fps = f;  // the display mode follows in onWindowFocusChanged when this closes
                    }
                })
                .show();
    }

    private static TextView label(Activity a, String text, int pad) {
        TextView t = new TextView(a);
        t.setText(text);
        t.setPadding(0, pad / 2, 0, 0);
        return t;
    }

    private static RadioButton option(Activity a, int id, String text, boolean checked) {
        RadioButton r = new RadioButton(a);
        r.setId(id);  // the value itself: 100/75/50 or the fps
        r.setText(text);
        r.setChecked(checked);
        return r;
    }
}
