package com.aikeychain.app;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.app.job.JobInfo;
import android.app.job.JobParameters;
import android.app.job.JobScheduler;
import android.app.job.JobService;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.os.SystemClock;
import android.util.Log;

/**
 * Brings the brain back when the phone killed it. Some phones (XOS and others) end background services to save
 * battery and never restart them; the keychain then finds nobody to talk to. Checked every 10 minutes, after the
 * phone was switched on, and after the app was updated. During a meeting it is checked every 45 seconds, because the
 * keychain waits 100 seconds for the phone and then stops. Does nothing if the brain was switched off in the app.
 *
 * XOS holds alarms back once the screen has been dark for two minutes, until somebody switches it on. It doesn't do
 * that with jobs, so there is one a few seconds behind every alarm. It only runs if the alarm did not come.
 */
public class Watchdog extends BroadcastReceiver {
    private static final long EVERY_MS = 10 * 60_000, MEETING_MS = 45_000;
    private static final int JOB = 1;

    private static PendingIntent intent(Context c) {
        return PendingIntent.getBroadcast(c, 1, new Intent(c, Watchdog.class), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    static void next(Context c) {
        AlarmManager am = (AlarmManager) c.getSystemService(Context.ALARM_SERVICE);
        JobScheduler js = (JobScheduler) c.getSystemService(Context.JOB_SCHEDULER_SERVICE);
        long ms = Brain.recording() ? MEETING_MS : EVERY_MS;
        try {
            if (am != null) am.setAndAllowWhileIdle(AlarmManager.ELAPSED_REALTIME_WAKEUP, SystemClock.elapsedRealtime() + ms, intent(c));
            if (js != null) js.schedule(new JobInfo.Builder(JOB, new ComponentName(c, Job.class)).setMinimumLatency(ms + 5_000).setOverrideDeadline(ms + 15_000).build());
        } catch (RuntimeException e) {               // the recording that is just starting goes on without a watchdog
            Log.w("AIKC", "[server] no watchdog: " + e);
        }
    }

    static void cancel(Context c) {
        AlarmManager am = (AlarmManager) c.getSystemService(Context.ALARM_SERVICE);
        JobScheduler js = (JobScheduler) c.getSystemService(Context.JOB_SCHEDULER_SERVICE);
        if (am != null) am.cancel(intent(c));
        if (js != null) js.cancel(JOB);
    }

    @Override
    public void onReceive(Context c, Intent i) { look(c); }

    private static void look(Context c) {
        if (!c.getSharedPreferences(MainActivity.PREFS, Context.MODE_PRIVATE).getBoolean("brain_on", true)) return;
        next(c);
        try {
            BrainService.start(c);                   // does nothing if it is running
        } catch (Exception e) {                      // newer Android versions may refuse this from the background
            Log.w("AIKC", "[server] could not restart: " + e);
        }
    }

    public static class Job extends JobService {
        @Override public boolean onStartJob(JobParameters p) { look(this); return false; }
        @Override public boolean onStopJob(JobParameters p) { return false; }
    }
}
