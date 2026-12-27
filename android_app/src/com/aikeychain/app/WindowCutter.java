package com.aikeychain.app;

import java.util.List;

/**
 * Splits a long recording into windows of about 15-28 s for accurate transcription, cutting in the middle of
 * a pause whenever there is one. Works on the stream as it arrives and keeps only loudness values in memory
 * (one number per 16 ms), never audio: the windows are read back from the recording file.
 *
 * Longer windows matter: a 3-second snippet gives a speech model almost no context, and it starts guessing.
 */
final class WindowCutter {
    static final int RATE = 16000, FRAME = 256;                    // 16 ms
    static final int MIN_FRAMES = 15 * RATE / FRAME;               // don't cut before 15 s ...
    static final int MAX_FRAMES = 28 * RATE / FRAME;               // ... and never go past 28 s
    private static final int PAUSE_FRAMES = 22;                    // 350 ms of quiet = a pause
    private static final int HISTORY = 20 * RATE / FRAME;          // background level: quietest tenth of 20 s
    private static final int REMARK = 19;                          // 300 ms

    /** One window, in samples from the start of the recording. */
    static final class Cut {
        final long from, to;
        final int speechMs;        // how much of it is louder than the background
        final float swing;         // loudness range (dB) between its quiet and loud parts
        Cut(long from, long to, int speechMs, float swing) { this.from = from; this.to = to; this.speechMs = speechMs; this.swing = swing; }
        double seconds() { return (to - from) / (double) RATE; }
    }

    private final Speech.HighPass highPass = new Speech.HighPass(120);   // measure without wind and rumble
    private final float[] db = new float[MAX_FRAMES + 8];
    private int n, quietRun;
    private long start;                    // first sample of the window being built
    private final float[] hist = new float[HISTORY];
    private int histPos, histN;
    private float floor = 25;
    private final byte[] part = new byte[FRAME * 2];
    private int partLen;

    /** Continue a recording that already has this many samples (after a restart). */
    WindowCutter(long startSample) { start = startSample; }

    void feed(byte[] pcm, int off, int len, List<Cut> out) {
        while (len > 0) {
            int take = Math.min(len, part.length - partLen);
            System.arraycopy(pcm, off, part, partLen, take);
            partLen += take; off += take; len -= take;
            if (partLen == part.length) { frame(out); partLen = 0; }
        }
    }

    private void frame(List<Cut> out) {
        byte[] f = highPass.process(part, 0, part.length);
        double acc = 0;
        for (int i = 0; i < FRAME; i++) {
            int v = (short) ((f[2 * i] & 0xff) | (f[2 * i + 1] << 8));
            acc += (double) v * v;
        }
        float d = (float) (20 * Math.log10(Math.max(Math.sqrt(acc / FRAME), 1)));
        db[n++] = d;
        hist[histPos] = d;
        histPos = (histPos + 1) % HISTORY;
        if (histN < HISTORY) histN++;
        if ((histPos & 15) == 0 || histN < 32) {
            float[] h = java.util.Arrays.copyOf(hist, histN);
            java.util.Arrays.sort(h);
            floor = h[histN / 10];
        }
        quietRun = d < floor + 6 ? quietRun + 1 : 0;
        if (n >= MIN_FRAMES && quietRun >= PAUSE_FRAMES) cutAt(n - quietRun / 2, out);
        else if (n >= MAX_FRAMES) cutAt(quietestSpot(), out);
    }

    /** No pause for 28 s: cut at the quietest 160 ms of the second half, so a word is unlikely to be split. */
    private int quietestSpot() {
        final int w = 10;
        int best = n;
        double bestSum = Double.MAX_VALUE;
        for (int i = n / 2; i + w <= n - 2; i++) {
            double sum = 0;
            for (int k = 0; k < w; k++) sum += db[i + k];
            sum -= (i - n / 2) * 0.01;                         // of two equal spots, take the later one
            if (sum < bestSum) { bestSum = sum; best = i + w / 2; }
        }
        return best;
    }

    private void cutAt(int frames, List<Cut> out) {
        if (frames <= 0) return;
        out.add(describe(frames));
        start += (long) frames * FRAME;
        n -= frames;
        System.arraycopy(db, frames, db, 0, n);
        quietRun = Math.min(quietRun, n);
    }

    private Cut describe(int frames) {
        float[] s = java.util.Arrays.copyOf(db, frames);
        java.util.Arrays.sort(s);
        float lo = s[frames / 10], swing = s[Math.min(frames - 1, frames * 95 / 100)] - lo;
        // "Yes, approved" in a quiet half minute is less than those 5 %: 0.3 s count if they stand out clearly
        if (frames > REMARK) swing = Math.max(swing, s[frames - REMARK] - lo - 6);
        // the background is the quieter of "this window" and "the last 20 s": a window full of talk has no quiet part
        float base = Math.min(floor, lo);
        int loud = 0;
        for (int i = 0; i < frames; i++) if (db[i] > base + 8) loud++;
        return new Cut(start, start + (long) frames * FRAME, loud * FRAME * 1000 / RATE, swing);
    }

    /** End of the recording (or a pause pressed by the user): close what is left, if it is worth transcribing. */
    void flush(List<Cut> out) {
        if (n * FRAME >= RATE * 3 / 10) cutAt(n, out);
        else { start += (long) n * FRAME; n = 0; }
        quietRun = 0;
        partLen = 0;
    }

    /** First sample not yet inside a closed window. */
    long openFrom() { return start; }
}
