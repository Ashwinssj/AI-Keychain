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
    private static volatile MediaWatcher instance;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private MediaSessionManager msm;
    private MediaController current;
    private final MediaSessionManager.OnActiveSessionsChangedListener sessionsListener = this::onSessions;

    private final MediaController.Callback callback = new MediaController.Callback() {
        @Override public void onMetadataChanged(MediaMetadata metadata) { publish(); }
        @Override public void onPlaybackStateChanged(PlaybackState state) { pickBest(); publish(); }
        @Override public void onSessionDestroyed() { ui.post(() -> refresh()); }
    };

    static boolean hasAccess(Context c) {
        String flat = Settings.Secure.getString(c.getContentResolver(), "enabled_notification_listeners");
        return flat != null && flat.contains(c.getPackageName() + "/");
    }

    @Override
    public void onListenerConnected() {
        instance = this;
        msm = (MediaSessionManager) getSystemService(Context.MEDIA_SESSION_SERVICE);
        try {
            msm.addOnActiveSessionsChangedListener(sessionsListener, new ComponentName(this, MediaWatcher.class));
        } catch (SecurityException e) {
            Brain.get(this).log("music", "no access to media sessions: " + e.getMessage(), "warn");
        }
        Brain.get(this).log("music", "music access is on", "info");
        refresh();
    }

    @Override
    public void onListenerDisconnected() {
        try { if (msm != null) msm.removeOnActiveSessionsChangedListener(sessionsListener); } catch (Exception ignored) { }
        if (current != null) current.unregisterCallback(callback);
        current = null;
        instance = null;
        Brain.get(this).setNowPlaying(null);
    }

    private void refresh() {
        try {
            onSessions(msm.getActiveSessions(new ComponentName(this, MediaWatcher.class)));
        } catch (Exception e) {
            Brain.get(this).log("music", "can't read media sessions: " + e.getMessage(), "warn");
        }
    }

    private List<MediaController> sessions;

    private void onSessions(List<MediaController> list) {
        sessions = list;
        pickBest();
        publish();
    }

    /** Prefer the session that is playing; otherwise keep the current one, else the first. */
    private void pickBest() {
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

    private void publish() {
        MediaController c = current;
        if (c == null) { Brain.get(this).setNowPlaying(null); return; }
        MediaMetadata m = c.getMetadata();
        PlaybackState s = c.getPlaybackState();
        Brain.NowPlaying np = new Brain.NowPlaying();
        np.pkg = c.getPackageName();
        np.app = appLabel(np.pkg);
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
        Brain.get(this).setNowPlaying(np);
    }

    @Override
    public void onNotificationPosted(android.service.notification.StatusBarNotification sbn) {
        Brain.get(this).onPhoneNotification(sbn);   // ignored unless the user turned phone notifications on
    }

    static String label(Context c, String pkg) {
        try {
            PackageManager pm = c.getPackageManager();
            return String.valueOf(pm.getApplicationLabel(pm.getApplicationInfo(pkg, 0)));
        } catch (Exception e) {
            return prettyPackage(pkg);
        }
    }

    private String appLabel(String pkg) {
        try {
            PackageManager pm = getPackageManager();
            ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
            return String.valueOf(pm.getApplicationLabel(ai));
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
        MediaWatcher w = instance;
        if (w == null || w.current == null) return false;
        MediaController.TransportControls t = w.current.getTransportControls();
        PlaybackState s = w.current.getPlaybackState();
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
