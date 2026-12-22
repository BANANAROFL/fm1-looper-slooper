package com.example.fm1looper;

import android.content.Context;
import android.graphics.*;
import android.view.MotionEvent;
import android.view.View;

/** The whole screen, drawn on a 1000 x 460 grid and scaled to fit. */
final class LooperView extends View {
    interface Actions { void connect(); void record(int bpm, int bars); }

    private static final int PAPER = 0xFFF4EBDD, INK = 0xFF1F2A2E, FAINT = 0x331F2A2E,
            ORANGE = 0xFFE8531F, TEAL = 0xFF17756F;
    private static final float W = 1000, H = 460;
    private static final String[] NAMES = {"TEMPO", "BARS", "TIMING", "LEVEL"};
    private static final int[] BAR_CHOICES = {1, 2, 4, 8};

    private final Engine engine;
    private final Actions actions;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF box = new RectF();
    // Knob values, 0 to 1
    private final float[] knobs = {50f / 180, 2f / 3, 200f / 600, 1f};
    private String status = "Plug in the FM-1, then press CONNECT";
    private float scale = 1, left, top, lastY;
    private int dragging = -1;

    LooperView(Context context, Engine engine, Actions actions) {
        super(context);
        this.engine = engine;
        this.actions = actions;
        paint.setTypeface(Typeface.MONOSPACE);
    }

    void setStatus(String text) { status = text.replace("\n", "   "); invalidate(); }

    private int bpm() { return 40 + Math.round(knobs[0] * 180); }
    private int bars() { return BAR_CHOICES[Math.round(knobs[1] * 3)]; }
    private int timing() { return Math.round(knobs[2] * 600) - 200; }

    private static float knobX(int i) { return 510 + i * 138; }

    @Override
    protected void onDraw(Canvas c) {
        c.drawColor(PAPER);
        scale = Math.min(getWidth() / W, getHeight() / H);
        left = (getWidth() - W * scale) / 2;
        top = (getHeight() - H * scale) / 2;
        c.save();
        c.translate(left, top);
        c.scale(scale, scale);

        int state = engine.state();
        boolean rec = state == Engine.RECORDING || state == Engine.COUNT_IN;

        text(c, "FM1 LOOPER", 30, 42, 30, INK, Paint.Align.LEFT);
        String info = engine.hasLoop() ? "LOOP " + engine.loopBpm() + " BPM" : "EMPTY";
        text(c, info, 30, 68, 17, TEAL, Paint.Align.LEFT);
        text(c, "CONNECT", 970, 42, 20, ORANGE, Paint.Align.RIGHT);

        // Loop ring: one dot per beat, a sweep for the position
        float cx = 210, cy = 215, r = 115;
        stroke(FAINT, 14);
        c.drawCircle(cx, cy, r, paint);
        float progress = engine.progress();
        box.set(cx - r, cy - r, cx + r, cy + r);
        stroke(rec ? ORANGE : TEAL, 14);
        if (progress > 0) c.drawArc(box, -90, progress * 360, false, paint);
        int beats = bars() * 4;
        for (int i = 0; i < beats; i++) {
            double a = Math.PI * 2 * i / beats - Math.PI / 2;
            fill(i % 4 == 0 ? INK : FAINT);
            c.drawCircle(cx + (float) Math.cos(a) * (r + 22),
                    cy + (float) Math.sin(a) * (r + 22), i % 4 == 0 ? 5 : 3, paint);
        }
        String middle = state == Engine.COUNT_IN ? "COUNT" : state == Engine.RECORDING ? "REC"
                : state == Engine.PLAYING ? "PLAY" : "STOP";
        text(c, middle, cx, cy + 12, 36, rec ? ORANGE : INK, Paint.Align.CENTER);

        // Waveform
        text(c, "WAVE", 450, 92, 16, ORANGE, Paint.Align.LEFT);
        float[] peaks = engine.peaks();
        stroke(FAINT, 2);
        c.drawLine(450, 175, 970, 175, paint);
        if (peaks != null) {
            stroke(INK, 2);
            for (int i = 0; i < peaks.length; i++) {
                float x = 450 + i * 520f / peaks.length, h = Math.max(1, peaks[i] * 68);
                c.drawLine(x, 175 - h, x, 175 + h, paint);
            }
            if (state == Engine.PLAYING) {
                stroke(ORANGE, 3);
                c.drawLine(450 + progress * 520, 102, 450 + progress * 520, 248, paint);
            }
        }

        // Knobs
        String[] values = {String.valueOf(bpm()), String.valueOf(bars()),
                timing() + " MS", Math.round(knobs[3] * 100) + "%"};
        for (int i = 0; i < 4; i++) {
            float x = knobX(i), y = 322;
            box.set(x - 40, y - 40, x + 40, y + 40);
            stroke(FAINT, 7);
            c.drawArc(box, 135, 270, false, paint);
            stroke(i % 2 == 0 ? ORANGE : TEAL, 7);
            c.drawArc(box, 135, 270 * knobs[i], false, paint);
            double a = Math.toRadians(135 + 270 * knobs[i]);
            stroke(INK, 4);
            c.drawLine(x, y, x + (float) Math.cos(a) * 28, y + (float) Math.sin(a) * 28, paint);
            text(c, values[i], x, y + 62, 20, INK, Paint.Align.CENTER);
            text(c, NAMES[i], x, y + 82, 14, TEAL, Paint.Align.CENTER);
        }

        // Transport: play, stop, record, clear
        fill(INK);
        Path play = new Path();
        play.moveTo(75, 379); play.lineTo(75, 415); play.lineTo(105, 397); play.close();
        c.drawPath(play, paint);
        c.drawRect(159, 381, 191, 413, paint);
        fill(ORANGE);
        c.drawCircle(260, 397, 20, paint);
        stroke(INK, 5);
        c.drawLine(329, 381, 361, 413, paint);
        c.drawLine(361, 381, 329, 413, paint);

        text(c, status.toUpperCase(java.util.Locale.ROOT), 500, 447, 15, INK, Paint.Align.CENTER);
        c.restore();
        if (state != Engine.IDLE) postInvalidateOnAnimation();
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        float x = (e.getX() - left) / scale, y = (e.getY() - top) / scale;
        if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
            dragging = -1;
            lastY = y;
            for (int i = 0; i < 4; i++) {
                if (Math.abs(x - knobX(i)) < 65 && Math.abs(y - 340) < 75) dragging = i;
            }
            if (dragging < 0) tap(x, y);
        } else if (e.getActionMasked() == MotionEvent.ACTION_MOVE && dragging >= 0) {
            knobs[dragging] = Math.max(0, Math.min(1, knobs[dragging] + (lastY - y) / 220));
            lastY = y;
            engine.setShiftMs(timing());
            engine.setLevel(knobs[3]);
        } else if (e.getActionMasked() == MotionEvent.ACTION_UP) {
            dragging = -1;
        }
        invalidate();
        return true;
    }

    private void tap(float x, float y) {
        if (x > 830 && y < 75) actions.connect();
        if (y < 355 || y > 430) return;
        if (x > 50 && x < 130) engine.replay();
        else if (x >= 135 && x < 215) { engine.stop(); setStatus("Stopped"); }
        else if (x >= 220 && x < 300) actions.record(bpm(), bars());
        else if (x >= 305 && x < 385) engine.clear();
    }

    private void fill(int color) {
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(color);
    }

    private void stroke(int color, float width) {
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(width);
        paint.setColor(color);
    }

    private void text(Canvas c, String s, float x, float y, float size, int color, Paint.Align align) {
        fill(color);
        paint.setTextSize(size);
        paint.setTextAlign(align);
        c.drawText(s, x, y, paint);
    }
}
