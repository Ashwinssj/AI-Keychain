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

    static void start(Context c) {
        Intent i = new Intent(c, BrainService.class);
        if (Build.VERSION.SDK_INT >= 26) c.startForegroundService(i);
        else c.startService(i);
    }

    static void stop(Context c) {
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
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
            PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(this, CHANNEL) : new Notification.Builder(this);
        Notification n = b.setSmallIcon(R.drawable.ic_stat)
            .setContentTitle("AI Keychain brain is on")
            .setContentText("Your keychain can connect to this phone (Wi-Fi or hotspot)")
            .setContentIntent(open)
            .setOngoing(true)
            .build();
        startForeground(1, n);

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
        Brain.get(this).start();
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        Brain.get(this).stop();
        if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        if (wifiLock != null && wifiLock.isHeld()) wifiLock.release();
        if (multicastLock != null && multicastLock.isHeld()) multicastLock.release();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }
}
