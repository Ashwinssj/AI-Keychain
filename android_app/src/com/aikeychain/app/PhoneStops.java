package com.aikeychain.app;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.SystemClock;

import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/**
 * Did the phone itself end the app? Some phones (Infinix, Tecno and others) do that in two ways, and an app can change
 * neither, so the page tells the user what to do:
 * "off": the app is ended soon after the screen goes dark and may not start again, unless the user allows it in a list
 * of the phone. The keychain then finds nobody.
 * "closed": the app may start again and is back after a second, but whenever memory is short the phone ends it once more,
 * at the earliest five minutes after each start. A running recording loses some seconds every time. Apps that the user
 * has locked in the view of the recent apps are left alone.
 */
final class PhoneStops {
    private static final long KEPT_OFF_MS = 2 * 60_000;          // a phone that allows it brings the app back within seconds
    private static final long DAY_MS = 24 * 3600_000L;

    private PhoneStops() { }

    /** One end of the app, from Android's own record. */
    static final class End {
        final long at;
        final boolean byPhone;
        End(long at, boolean byPhone) { this.at = at; this.byPhone = byPhone; }
    }

    /** The app has just been started. @return what the page should tell: {kind, at, back, times, again}, or null */
    static JSONObject look(Context c, SharedPreferences prefs) {
        if (Build.VERSION.SDK_INT < 30) return null;             // older Android versions keep no record
        List<End> ends = new ArrayList<>();
        try {
            ActivityManager am = (ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE);
            for (ApplicationExitInfo e : am.getHistoricalProcessExitReasons(null, 0, 0)) {       // the last one first
                if (!c.getPackageName().equals(e.getProcessName())) continue;                    // the helper that draws the page
                int r = e.getReason();
                // Not the user ("Force stop", an update), not a crash; and the brain was working at that moment.
                ends.add(new End(e.getTimestamp(), e.getImportance() <= ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND_SERVICE
                    && (r == ApplicationExitInfo.REASON_SIGNALED || r == ApplicationExitInfo.REASON_LOW_MEMORY
                        || r == ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE || r == ApplicationExitInfo.REASON_OTHER)));
            }
        } catch (RuntimeException e) {
            return null;
        }
        long now = System.currentTimeMillis();
        return judge(ends, now, now - SystemClock.elapsedRealtime(), prefs);
    }

    /**
     * Until the user has seen to it, every stop is worth telling. After that a stop with the app kept off, and stops that
     * come again and again.
     */
    static JSONObject judge(List<End> ends, long now, long phoneOnSince, SharedPreferences prefs) {
        long done = prefs.getLong("stops_done", 0), at = 0;
        int times = 0;
        for (End e : ends) {
            if (!e.byPhone || e.at <= done) continue;
            if (times++ == 0) at = e.at;
        }
        if (at > 0 && at == ends.get(0).at && at > phoneOnSince && now - at > KEPT_OFF_MS) {
            prefs.edit().putLong("stops_at", at).putLong("stops_back", now).apply();
        }
        long keptOffAt = prefs.getLong("stops_at", 0), back = prefs.getLong("stops_back", 0);
        if (keptOffAt <= done) keptOffAt = back = 0;
        if (keptOffAt == 0 && (done > 0 || times == 0)) return closed(ends, now, prefs);
        if (keptOffAt >= at || done > 0) at = keptOffAt; else back = 0;
        return Brain.obj("kind", "off", "at", at / 1000, "back", back / 1000, "times", Math.max(1, times));
    }

    /** One stop a day is no reason to bother anybody. If the user has locked the app already, it takes a few more. */
    private static JSONObject closed(List<End> ends, long now, SharedPreferences prefs) {
        long locked = prefs.getLong("stops_locked", 0), at = 0;
        long since = Math.max(Math.max(prefs.getLong("stops_done", 0), locked), now - DAY_MS);
        int times = 0;
        for (End e : ends) {
            if (!e.byPhone || e.at <= since) continue;
            if (times++ == 0) at = e.at;
        }
        return times < (locked > 0 ? 4 : 2) ? null : Brain.obj("kind", "closed", "at", at / 1000, "times", times, "again", locked > 0);
    }

    static void done(SharedPreferences.Editor e) { e.putLong("stops_done", System.currentTimeMillis()); }
    static void locked(SharedPreferences.Editor e) { e.putLong("stops_locked", System.currentTimeMillis()); }
}
