package com.aikeychain.app;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.SystemClock;
import android.util.Log;

/**
 * Brings the brain back when the phone killed it. Some phones (XOS and others) end background services to save
 * battery and never restart them; the keychain then finds nobody to talk to. Checked every 10 minutes, after the
 * phone was switched on, and after the app was updated. During a meeting it is checked every 45 seconds, because the
 * keychain waits 100 seconds for the phone and then stops. Does nothing if the brain was switched off in the app.
 */
public class Watchdog extends BroadcastReceiver {
    private static final long EVERY_MS = 10 * 60_000, MEETING_MS = 45_000;

    private static PendingIntent intent(Context c) {
        return PendingIntent.getBroadcast(c, 1, new Intent(c, Watchdog.class), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    static void next(Context c) {
        AlarmManager am = (AlarmManager) c.getSystemService(Context.ALARM_SERVICE);
        long ms = Brain.recording() ? MEETING_MS : EVERY_MS;
        if (am != null) am.setAndAllowWhileIdle(AlarmManager.ELAPSED_REALTIME_WAKEUP, SystemClock.elapsedRealtime() + ms, intent(c));
    }

    static void cancel(Context c) {
        AlarmManager am = (AlarmManager) c.getSystemService(Context.ALARM_SERVICE);
        if (am != null) am.cancel(intent(c));
    }

    @Override
    public void onReceive(Context c, Intent i) {
        if (!c.getSharedPreferences(MainActivity.PREFS, Context.MODE_PRIVATE).getBoolean("brain_on", true)) return;
        next(c);
        try {
            BrainService.start(c);                   // does nothing if it is running
        } catch (Exception e) {                      // newer Android versions may refuse this from the background
            Log.w("AIKC", "[server] could not restart: " + e);
        }
    }
}
