package com.example.fm1looper;

/** Timing and sample maths with no Android code, so it can be tested on a computer. */
final class LoopMath {
    static final long NS = 1_000_000_000L;

    static long beatNs(int bpm) { return 60L * NS / bpm; }

    /** 24 MIDI clocks per beat. Computed from the start, so rounding never piles up. */
    static long tickNs(long startNs, long tick, int bpm) {
        return startNs + tick * 60L * NS / (24L * bpm);
    }

    /** The audio frame at a given time, from one known (frame, time) pair. */
    static long frameAt(long timeNs, long knownFrame, long knownNs, int rate) {
        return knownFrame + Math.round((timeNs - knownNs) * (double) rate / NS);
    }

    /** Where in the loop (in frames) we should be at a given time. */
    static double target(long timeNs, long anchorNs, long loopNs, int loopFrames) {
        long into = Math.floorMod(timeNs - anchorNs, loopNs);
        return into * (double) loopFrames / loopNs;
    }

    /** Signed shortest distance from position to target around the loop. */
    static double error(double target, double pos, int loopFrames) {
        double e = (target - pos) % loopFrames;
        if (e > loopFrames / 2.0) e -= loopFrames;
        if (e < -loopFrames / 2.0) e += loopFrames;
        return e;
    }

    /** Short fades at both ends to stop a click at the loop point. */
    static void fadeEdges(short[] stereo, int fadeFrames) {
        int frames = stereo.length / 2;
        int n = Math.min(fadeFrames, frames / 2);
        for (int i = 0; i < n; i++) {
            float g = i / (float) n;
            for (int c = 0; c < 2; c++) {
                stereo[i * 2 + c] *= g;
                stereo[(frames - 1 - i) * 2 + c] *= g;
            }
        }
    }

    /**
     * Fill out (stereo) from the loop, starting at pos. Large errors jump;
     * small ones are corrected by playing up to 0.2% fast or slow.
     * Returns the new position.
     */
    static double render(short[] loop, short[] out, double pos, double error) {
        int frames = loop.length / 2;
        if (Math.abs(error) > 2000) {
            pos += error;
            error = 0;
        }
        double step = 1.0 + Math.max(-0.002, Math.min(0.002, error / 48000.0));
        pos = ((pos % frames) + frames) % frames;
        for (int i = 0; i < out.length / 2; i++) {
            int a = (int) pos;
            int b = (a + 1) % frames;
            double f = pos - a;
            for (int c = 0; c < 2; c++) {
                out[i * 2 + c] = (short) (loop[a * 2 + c] * (1 - f) + loop[b * 2 + c] * f);
            }
            pos += step;
            if (pos >= frames) pos -= frames;
        }
        return pos;
    }
}
