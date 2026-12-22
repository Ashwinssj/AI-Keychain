package com.aikeychain.app;

import android.content.ComponentName;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.media.MediaMetadata;
import android.media.session.MediaController;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.service.notification.NotificationListenerService;

import java.util.List;

/**
 * Reads "now playing" from whatever music app is active (Spotify, YouTube Music, JioSaavn, ...)
 * through Android's media sessions, and sends play / pause / next / previous back to it.
 *
 * Android only allows this for apps the user has given "Notification access"
 * (Settings > Apps > Special access > Notification access > AI Keychain). No notification
 * content is read or stored; the listener is only the key that unlocks the media sessions.
 */
public class MediaWatcher extends NotificationListenerService {
    // Android only lets an app read media sessions if this listener is ENABLED (allowed in Settings). It does
    // not have to be bound: some phones (e.g. Transsion XOS) never re-bind a listener after an app update or
    // when the app was killed. So the sessions are watched from the app's own always-running service, and the
    // listener is only needed for notification pop-ups (and is asked to re-bind every 30 s if it isn't).
    private static volatile boolean bound;
    private static final Handler ui = new Handler(Looper.getMainLooper());
    private static Context app;
    private static MediaSessionManager msm;
    private static boolean watching;
    private static MediaController current;
    private static List<MediaController> sessions;
    private static final MediaSessionManager.OnActiveSessionsChangedListener sessionsListener = MediaWatcher::onSessions;

    private static final MediaController.Callback callback = new MediaController.Callback() {
        @Override public void onMetadataChanged(MediaMetadata metadata) { publish(); }
        @Override public void onPlaybackStateChanged(PlaybackState state) { pickBest(); publish(); }
        @Override public void onSessionDestroyed() { ui.post(MediaWatcher::refresh); }
    };

    static boolean hasAccess(Context c) {
        String flat = Settings.Secure.getString(c.getContentResolver(), "enabled_notification_listeners");
        return flat != null && flat.contains(c.getPackageName() + "/");
    }

    static boolean bound() { return bound; }

    private static ComponentName component(Context c) { return new ComponentName(c, MediaWatcher.class); }

    @Override
    public void onListenerConnected() {
        bound = true;
        Brain.get(this).log("music", "notification listener attached", "info");
        keepAlive(this);
    }

    @Override
    public void onListenerDisconnected() {
        bound = false;
        Brain.get(this).log("music", "notification listener detached - asking Android to re-attach it", "info");
        try { requestRebind(component(this)); } catch (Exception ignored) { }
    }

    @Override
    public void onNotificationPosted(android.service.notification.StatusBarNotification sbn) {
        Brain.get(this).onPhoneNotification(sbn);   // ignored unless the user turned phone notifications on
    }

    /** Called when the brain starts and every 30 s: keep music watching on and the listener attached. */
    static void keepAlive(Context ctx) {
        final Context c = ctx.getApplicationContext();
        boolean access = hasAccess(c);
        ui.post(() -> {
            if (!access) { stopWatching(); return; }
            if (!watching) startWatching(c);
            else refresh();                              // safety net: re-read the players now and then
        });
        if (access && !bound) {
            try { requestRebind(component(c)); } catch (Exception ignored) { }
        }
    }

    private static void startWatching(Context c) {
        app = c;
        msm = (MediaSessionManager) c.getSystemService(Context.MEDIA_SESSION_SERVICE);
        try {
            msm.addOnActiveSessionsChangedListener(sessionsListener, component(c), ui);
            watching = true;
            Brain.get(c).log("music", "watching music players", "info");
            refresh();
        } catch (SecurityException e) {
            Brain.get(c).log("music", "no access to media sessions: " + e.getMessage(), "warn");
        }
    }

    private static void stopWatching() {
        if (!watching) return;
        try { msm.removeOnActiveSessionsChangedListener(sessionsListener); } catch (Exception ignored) { }
        if (current != null) current.unregisterCallback(callback);
        current = null;
        sessions = null;
        watching = false;
        Brain.get(app).setNowPlaying(null);
        Brain.get(app).log("music", "music access was turned off", "info");
    }

    private static void refresh() {
        if (!watching) return;
        try {
            onSessions(msm.getActiveSessions(component(app)));
        } catch (Exception e) {
            Brain.get(app).log("music", "can't read media sessions: " + e.getMessage(), "warn");
        }
    }

    private static void onSessions(List<MediaController> list) {
        sessions = list;
        pickBest();
        publish();
    }

    /** Prefer the session that is playing; otherwise keep the current one, else the first. */
    private static void pickBest() {
        List<MediaController> list = sessions;
        MediaController best = null;
        if (list != null) {
            for (MediaController c : list) {
                PlaybackState s = c.getPlaybackState();
                if (s != null && s.getState() == PlaybackState.STATE_PLAYING) { best = c; break; }
            }
            if (best == null && current != null) {
                for (MediaController c : list) if (c.getSessionToken().equals(current.getSessionToken())) best = c;
            }
            if (best == null && !list.isEmpty()) best = list.get(0);
        }
        if (best != null && current != null && best.getSessionToken().equals(current.getSessionToken())) return;
        if (current != null) current.unregisterCallback(callback);
        current = best;
        if (current != null) current.registerCallback(callback, ui);
    }

    private static void publish() {
        MediaController c = current;
        if (c == null || app == null) { if (app != null) Brain.get(app).setNowPlaying(null); return; }
        MediaMetadata m = c.getMetadata();
        PlaybackState s = c.getPlaybackState();
        Brain.NowPlaying np = new Brain.NowPlaying();
        np.pkg = c.getPackageName();
        np.app = label(app, np.pkg);
        if (m != null) {
            np.title = firstNonEmpty(m.getString(MediaMetadata.METADATA_KEY_TITLE), m.getString(MediaMetadata.METADATA_KEY_DISPLAY_TITLE));
            np.artist = firstNonEmpty(m.getString(MediaMetadata.METADATA_KEY_ARTIST), m.getString(MediaMetadata.METADATA_KEY_ALBUM_ARTIST),
                m.getString(MediaMetadata.METADATA_KEY_DISPLAY_SUBTITLE));
            np.album = firstNonEmpty(m.getString(MediaMetadata.METADATA_KEY_ALBUM));
            np.durationMs = Math.max(0, m.getLong(MediaMetadata.METADATA_KEY_DURATION));
            Bitmap art = m.getBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART);
            if (art == null) art = m.getBitmap(MediaMetadata.METADATA_KEY_ART);
            if (art == null) art = m.getBitmap(MediaMetadata.METADATA_KEY_DISPLAY_ICON);
            if (art == null && m.getDescription() != null) art = m.getDescription().getIconBitmap();
            np.art = art;
            if (art == null) {
                np.artUri = firstNonEmpty(m.getString(MediaMetadata.METADATA_KEY_ALBUM_ART_URI),
                    m.getString(MediaMetadata.METADATA_KEY_ART_URI), m.getString(MediaMetadata.METADATA_KEY_DISPLAY_ICON_URI),
                    m.getDescription() != null && m.getDescription().getIconUri() != null ? m.getDescription().getIconUri().toString() : null);
            }
        }
        if (s != null) {
            np.playing = s.getState() == PlaybackState.STATE_PLAYING || s.getState() == PlaybackState.STATE_BUFFERING;
            long pos = s.getPosition();
            if (np.playing && s.getLastPositionUpdateTime() > 0) {
                pos += (long) ((android.os.SystemClock.elapsedRealtime() - s.getLastPositionUpdateTime()) * s.getPlaybackSpeed());
            }
            np.positionMs = Math.max(0, pos);
        }
        Brain.get(app).setNowPlaying(np);
    }

    static String label(Context c, String pkg) {
        try {
            PackageManager pm = c.getPackageManager();
            return String.valueOf(pm.getApplicationLabel(pm.getApplicationInfo(pkg, 0)));
        } catch (Exception e) {
            return prettyPackage(pkg);
        }
    }

    /** "com.meld.app" -> "Meld" when Android won't tell us the app's name. */
    static String prettyPackage(String pkg) {
        if (pkg.contains("youtube.music")) return "YT Music";
        if (pkg.contains("spotify")) return "Spotify";
        java.util.List<String> skip = java.util.Arrays.asList("com", "org", "net", "in", "co", "io", "app", "apps", "android", "mobile", "player", "music", "audio", "media", "free", "pro");
        for (String part : pkg.split("\\.")) {
            if (part.length() > 1 && !skip.contains(part.toLowerCase(java.util.Locale.US))) {
                return Character.toUpperCase(part.charAt(0)) + part.substring(1);
            }
        }
        return pkg;
    }

    private static String firstNonEmpty(String... v) {
        for (String s : v) if (s != null && !s.trim().isEmpty()) return s.trim();
        return "";
    }

    /** toggle | play | pause | next | prev. @return false if no player / no access. */
    static boolean control(String action) {
        MediaController cur = current;
        if (cur == null) return false;
        MediaController.TransportControls t = cur.getTransportControls();
        PlaybackState s = cur.getPlaybackState();
        boolean playing = s != null && s.getState() == PlaybackState.STATE_PLAYING;
        switch (action) {
            case "play": t.play(); break;
            case "pause": t.pause(); break;
            case "next": t.skipToNext(); break;
            case "prev": t.skipToPrevious(); break;
            default: if (playing) t.pause(); else t.play();
        }
        return true;
    }
}
