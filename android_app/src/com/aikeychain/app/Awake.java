package com.aikeychain.app;

import android.content.Context;
import android.os.PowerManager;
import android.os.SystemClock;

/**
 * Keeps the phone awake while something is recorded, and until what was said is written down. With a dark screen it would
 * otherwise fall asleep between two messages: waiting times then stand still, and the notes come late.
 *
 * The lock is only held while there is work, a minute or two at a time. Its name says what it is for, because some
 * phones go by the name: "Sleep Master" on Infinix (XOS) takes every lock that is older than ten seconds away when the
 * screen goes dark, except the ones for audio.
 */
final class Awake {
    private static PowerManager.WakeLock lock;
    private static long until;                                    // on a clock that also runs while the phone sleeps

    private Awake() { }

    static synchronized void ready(Context c) {
        PowerManager pm = (PowerManager) c.getSystemService(Context.POWER_SERVICE);
        if (pm == null || lock != null) return;
        lock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aikc:AudioRecording");
        lock.setReferenceCounted(false);                          // asking again makes it longer, and brings it back if it was taken away
    }

    /** There is work: stay awake for this long from now. Costs next to nothing, so it can be called with every piece of sound. */
    static synchronized void hold(long ms) {
        long now = SystemClock.elapsedRealtime();
        if (lock == null || until - now >= (ms < 30_000 ? ms : ms - 15_000)) return;     // long enough already, or asked for a moment ago
        until = now + ms;
        lock.acquire(ms);
    }

    /** How long the phone has slept since it was switched on, in ms. */
    static long slept() { return SystemClock.elapsedRealtime() - SystemClock.uptimeMillis(); }
}
