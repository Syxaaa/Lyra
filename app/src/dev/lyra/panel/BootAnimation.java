// SPDX-License-Identifier: GPL-3.0-or-later

package dev.lyra.panel;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;

/**
 * Splash animation shown on the panel while iOS boots (tools/gen_logo.py).
 * Two emerald orbital arcs sweep around a geometric lyre cradle, three harmonic chords
 * trace into place, and the Vega apex star with its four constellation nodes ignites
 * and pulses smoothly until SpringBoard draws its first frame.
 */
final class BootAnimation {
    /** Seconds after which the intro settles into a gentle idle pulse. */
    static final float INTRO = 4.3f;
    /** Splash drawing bounds in logical units, centered vertically at (TOP + BOTTOM) / 2. */
    static final float WIDTH = 232, TOP = -150, BOTTOM = 74;

    private static final int WHITE = 0xFFF5F5F7, GREEN = 0xFF3DDC84, MINT = 0xFF86EFAC;
    private static final float CX = 0f, CY = -38f, ORBIT_R = 94f;
    private static final float VEGA_Y = -106f, VEGA_R = 24f, VEGA_INNER = 5f;

    private static final float[][] NODES = {
        {-40f, -74f, 6.2f},
        {40f, -74f, 6.2f},
        {-22f, -2f, 5.2f},
        {22f, -2f, 5.2f},
    };

    private static final float[][] CHORDS = {
        {-20f, -56f, 14f},
        {0f, -55f, 18f},
        {20f, -56f, 14f},
    };

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF orbitBox = new RectF(CX - ORBIT_R, CY - ORBIT_R, CX + ORBIT_R, CY + ORBIT_R);
    private final Path lyre = new Path();
    private final Path crossbar = new Path();
    private final Path soundboard = new Path();
    private final Path vega = new Path();

    BootAnimation() {
        lyre.moveTo(-42f, -74f);
        lyre.cubicTo(-60f, -52f, -62f, -16f, -52f, 6f);
        lyre.cubicTo(-42f, 28f, -22f, 36f, 0f, 36f);
        lyre.cubicTo(22f, 36f, 42f, 28f, 52f, 6f);
        lyre.cubicTo(62f, -16f, 60f, -52f, 42f, -74f);

        crossbar.moveTo(-40f, -60f);
        crossbar.quadTo(0f, -52f, 40f, -60f);

        soundboard.moveTo(-26f, 14f);
        soundboard.quadTo(0f, 24f, 26f, 14f);

        vega.moveTo(0f, -VEGA_R);
        vega.lineTo(VEGA_INNER, -VEGA_INNER);
        vega.lineTo(VEGA_R, 0f);
        vega.lineTo(VEGA_INNER, VEGA_INNER);
        vega.lineTo(0f, VEGA_R);
        vega.lineTo(-VEGA_INNER, VEGA_INNER);
        vega.lineTo(-VEGA_R, 0f);
        vega.lineTo(-VEGA_INNER, -VEGA_INNER);
        vega.close();

        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeCap(Paint.Cap.ROUND);
        stroke.setStrokeJoin(Paint.Join.ROUND);
    }

    /** Draws the emblem at `t` seconds, its origin at (cx, cy), `unit` pixels per unit. */
    void draw(Canvas c, float cx, float cy, float unit, float t) {
        c.save();
        c.translate(cx, cy);
        c.scale(unit, unit);

        float pulse = t < INTRO ? 0f : 0.5f - 0.5f * cos(TAU * (t - INTRO) / 2.8f);
        float orbitIn = cubicOut(seg(t, 0f, 1.15f));
        float orbitTurn = -32f * (1f - orbitIn);
        float sweep = 124f * orbitIn;
        stroke.setColor(GREEN);
        stroke.setStrokeWidth(10.5f);
        stroke.setAlpha((int) (255 * smooth(seg(t, 0f, 0.45f)) * (1f - 0.14f * pulse)));
        if (sweep > 0.5f) {
            c.save();
            c.rotate(orbitTurn, CX, CY);
            c.drawArc(orbitBox, -52f, sweep, false, stroke);
            c.drawArc(orbitBox, 128f, sweep, false, stroke);
            c.restore();
        }

        float frameIn = backOut(seg(t, 0.45f, 1.55f));
        float frameAlpha = smooth(seg(t, 0.45f, 0.95f));
        c.save();
        float frameScale = 0.82f + 0.18f * frameIn;
        c.scale(frameScale, frameScale, CX, CY);
        stroke.setColor(GREEN);
        stroke.setStrokeWidth(11f);
        stroke.setAlpha((int) (255 * frameAlpha));
        c.drawPath(lyre, stroke);
        c.restore();

        float chordProgress = smooth(seg(t, 1.1f, 2.15f));
        if (chordProgress > 0f) {
            stroke.setColor(MINT);
            stroke.setStrokeWidth(5f);
            stroke.setAlpha((int) (255 * chordProgress));
            c.drawPath(crossbar, stroke);
            c.drawPath(soundboard, stroke);
            for (int i = 0; i < CHORDS.length; i++) {
                float p = smooth(seg(t, 1.15f + i * 0.12f, 1.95f + i * 0.12f));
                if (p <= 0f) continue;
                float x = CHORDS[i][0], topY = CHORDS[i][1], botY = CHORDS[i][2];
                float curTop = lerp(botY, topY, p);
                c.drawLine(x, botY, x, curTop, stroke);
            }
        }

        for (int i = 0; i < NODES.length; i++) {
            float nodeStart = 1.75f + i * 0.18f;
            float s = backOut(seg(t, nodeStart, nodeStart + 0.45f));
            float a = smooth(seg(t, nodeStart, nodeStart + 0.25f));
            if (a <= 0f) continue;
            fill.setColor(WHITE);
            fill.setAlpha((int) (255 * a * (1f - 0.18f * pulse)));
            c.drawCircle(NODES[i][0], NODES[i][1], NODES[i][2] * s, fill);
        }

        float vegaScale = backOut(seg(t, 2.25f, 3.25f)) * (1f + 0.06f * pulse);
        float vegaAlpha = smooth(seg(t, 2.25f, 2.75f)) * (1f - 0.18f * pulse);
        if (vegaAlpha > 0f) {
            c.save();
            c.translate(0f, VEGA_Y);
            c.scale(vegaScale, vegaScale);
            fill.setColor(WHITE);
            fill.setAlpha((int) (255 * vegaAlpha));
            c.drawPath(vega, fill);
            c.restore();
        }

        c.restore();
    }

    private static final float TAU = (float) (2 * Math.PI);

    private static float cos(float a) {
        return (float) Math.cos(a);
    }

    private static float lerp(float a, float b, float u) {
        return a + (b - a) * u;
    }

    private static float seg(float t, float from, float to) {
        return Math.max(0, Math.min(1, (t - from) / (to - from)));
    }

    private static float smooth(float u) {
        return u * u * (3 - 2 * u);
    }

    private static float cubicOut(float u) {
        return 1 - (1 - u) * (1 - u) * (1 - u);
    }

    private static float backOut(float u) {
        float v = u - 1;
        return 1 + v * v * (2.7f * v + 1.7f);
    }
}
