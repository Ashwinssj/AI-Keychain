package com.aikeychain.app;

import java.util.ArrayDeque;

/**
 * Shared speed limit for one cloud service. NVIDIA answers "429 Too Many Requests" above roughly 40 requests a
 * minute, and every refused request used to become a hole in the transcript. The gate spaces requests out and
 * hands the capacity to whoever needs it most: the user waiting for a chat answer first, then meetings,
 * and live captions only when there is room to spare.
 */
final class Gate {
    static final int CAPTION = 0, MEETING = 1, USER = 2;
    private static final int[] SHARE = {45, 85, 100};          // percent of the limit each may fill
    private final int perMinute;
    private final ArrayDeque<Long> sent = new ArrayDeque<>();
    private long blockedUntil;
    private int refusals;

    Gate(int perMinute) { this.perMinute = perMinute; }

    private static long now() { return System.nanoTime() / 1_000_000; }

    /** Milliseconds until there is room for one more request. */
    private long pause(long t, int who) {
        while (!sent.isEmpty() && t - sent.peekFirst() >= 60_000) sent.removeFirst();
        if (t < blockedUntil) return blockedUntil - t;
        int room = Math.max(1, perMinute * SHARE[who] / 100), k = sent.size() - room, i = 0;
        if (k >= 0) for (long x : sent) if (i++ == k) return 60_000 - (t - x);
        return 0;
    }

    /** Would a request get its turn within this time? */
    synchronized boolean soon(int who, long ms) { return pause(now(), who) <= ms; }

    /** Wait for a turn. @return false if this is a caption and there is no room for it right now. */
    boolean enter(int who) throws InterruptedException {
        long end = now() + 120_000;
        synchronized (this) {
            while (true) {
                long t = now(), wait = pause(t, who);
                if (wait <= 0 || t >= end) { sent.addLast(t); return true; }
                if (who == CAPTION) return false;
                wait(Math.max(20, Math.min(wait, 1000)));
            }
        }
    }

    /** The service said "too many requests": everybody waits, longer each time in a row. */
    synchronized void refused(long retryAfterMs) {
        refusals = Math.min(refusals + 1, 5);
        long pause = retryAfterMs > 0 ? Math.min(retryAfterMs, 60_000) : 2000L << refusals;     // 4 s ... 64 s
        blockedUntil = Math.max(blockedUntil, now() + pause);
    }

    synchronized void accepted() { refusals = 0; }
    synchronized int lastMinute() {
        long t = now();
        while (!sent.isEmpty() && t - sent.peekFirst() >= 60_000) sent.removeFirst();
        return sent.size();
    }
}
