package com.aikeychain.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;

/**
 * Keeps the phone brain alive in the background (screen off, app closed) so the
 * keychain can always reach it over the hotspot.
 */
public class BrainService extends Service {
    private static final String CHANNEL = "brain";
    private PowerManager.WakeLock wakeLock;
    private WifiManager.WifiLock wifiLock;
    private WifiManager.MulticastLock multicastLock;

    private static volatile boolean on;
    private static volatile String shown = "";

    static void start(Context c) {
        Intent i = new Intent(c, BrainService.class);
        if (Build.VERSION.SDK_INT >= 26) c.startForegroundService(i);
        else c.startService(i);
    }

    /** The line in the notification bar (silent). "" = nothing special going on. */
    static void status(Context c, String text) {
        if (!on || text.equals(shown)) return;
        shown = text;
        NotificationManager nm = (NotificationManager) c.getSystemService(NOTIFICATION_SERVICE);
        if (nm != null) nm.notify(1, notification(c, text));
    }

    private static Notification notification(Context c, String text) {
        PendingIntent open = PendingIntent.getActivity(c, 0, new Intent(c, MainActivity.class),
            PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(c, CHANNEL) : new Notification.Builder(c);
        return b.setSmallIcon(R.drawable.ic_stat)
            .setContentTitle("AI Keychain brain is on")
            .setContentText(text.isEmpty() ? "Your keychain can connect to this phone (Wi-Fi or hotspot)" : text)
            .setContentIntent(open)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .build();
    }

    static void stop(Context c) {
        Watchdog.cancel(c);
        c.stopService(new Intent(c, BrainService.class));
    }

    @Override
    public void onCreate() {
        super.onCreate();
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= 26 && nm != null) {
            NotificationChannel ch = new NotificationChannel(CHANNEL, "Keychain brain", NotificationManager.IMPORTANCE_LOW);
            ch.setDescription("Shown while the phone is the keychain's brain");
            nm.createNotificationChannel(ch);
        }
        startForeground(1, notification(this, ""));
        shown = "";
        on = true;

        PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
        wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "aikc:brain");
        wakeLock.acquire();
        WifiManager wm = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
        if (wm != null) {
            wifiLock = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "aikc:wifi");
            wifiLock.acquire();
            multicastLock = wm.createMulticastLock("aikc:discovery");   // lets UDP discovery broadcasts in
            multicastLock.acquire();
        }
        Brain.get(this).start();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        Watchdog.next(this);
        Brain.get(this).start();
        return START_STICKY;
    }

    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        Brain.get(this).trimMemory();
    }

    @Override
    public void onDestroy() {
        on = false;
        Brain.get(this).stop();
        if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        if (wifiLock != null && wifiLock.isHeld()) wifiLock.release();
        if (multicastLock != null && multicastLock.isHeld()) multicastLock.release();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }
}
