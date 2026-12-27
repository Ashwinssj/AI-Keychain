package com.aikeychain.app;

import android.app.Activity;
import android.app.DownloadManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.DhcpInfo;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.webkit.JavascriptInterface;
import android.webkit.URLUtil;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Toast;

import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.SocketTimeoutException;
import java.util.ArrayList;
import java.util.List;

/**
 * AI Keychain — the phone app.
 *
 * By default the phone itself is the keychain's brain (BrainService: speech,
 * AI, notes, chat) and this screen shows it at http://127.0.0.1:5000.
 * "Switch server" can point it at another brain (e.g. the laptop server),
 * found with the same UDP discovery the keychain uses.
 */
public class MainActivity extends Activity {
    private static final int DISCOVERY_PORT = 8766;
    private static final String SETUP_URL = "file:///android_asset/setup.html";
    static final String LOCAL_URL = "http://127.0.0.1:5000/", PREFS = "aikc";

    private WebView web;                       // null while the page is given up to save memory (see dropWeb)
    private boolean resumed;
    private SharedPreferences prefs;
    private String serverUrl;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private volatile boolean discovering = false;
    private int localRetries = 0;
    private volatile int opening;              // counts the pages opened: a newer one ends the waiting for an older one

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        if (!prefs.getBoolean("v2", false)) {
            // v2: the phone is the brain. Start there (the laptop is one tap away in Switch server).
            prefs.edit().putBoolean("v2", true).putBoolean("brain_on", true).putString("server", LOCAL_URL).apply();
        }
        serverUrl = prefs.getString("server", LOCAL_URL);
        if (brainOn()) BrainService.start(this);
        createWeb();
        askBatteryExemption();
    }

    /** The page is not needed or its process is gone. It is built again when somebody looks at the app. */
    private void dropWeb() {
        WebView old = web;
        web = null;
        if (old == null) return;
        android.view.ViewGroup parent = (android.view.ViewGroup) old.getParent();
        if (parent != null) parent.removeView(old);
        old.destroy();
    }

    private void createWeb() {
        web = new WebView(this);
        web.setBackgroundColor(0xFF0A0E1C);
        setContentView(web);

        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setAllowFileAccess(true);
        s.setUserAgentString(s.getUserAgentString() + " AIKeychainApp/1.0");

        web.addJavascriptInterface(new Bridge(), "AndroidBridge");
        web.setWebChromeClient(new WebChromeClient());   // enables alert()/confirm()
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest req) {
                Uri u = req.getUrl();
                if ("file".equals(u.getScheme())) return false;
                if (serverUrl != null && u.getHost() != null && u.getHost().equals(Uri.parse(serverUrl).getHost())) {
                    return false;
                }
                startActivity(new Intent(Intent.ACTION_VIEW, u));   // other links -> browser
                return true;
            }

            @Override
            public void onReceivedError(WebView view, WebResourceRequest req, WebResourceError err) {
                if (!req.isForMainFrame() || req.getUrl().toString().startsWith("file:")) return;
                if (LOCAL_URL.equals(serverUrl) && brainOn() && localRetries++ < 5) {
                    ui.postDelayed(() -> loadApp(), 700);    // the brain is still starting up
                    return;
                }
                showSetup("Can't reach the brain at " + hostOf(serverUrl) + " - searching again...");
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                if (url != null && url.startsWith("http")) localRetries = 0;
            }

            /**
             * Android ends the process that draws the page when the phone runs out of memory. If the app doesn't
             * answer this with true, Android kills the whole app as well: the brain, and a meeting being recorded.
             */
            @Override
            public boolean onRenderProcessGone(WebView view, android.webkit.RenderProcessGoneDetail detail) {
                if (view != web) return true;
                dropWeb();
                if (resumed) createWeb();
                return true;
            }
        });
        web.setDownloadListener((url, userAgent, contentDisposition, mimeType, length) -> {
            try {
                String name = URLUtil.guessFileName(url, contentDisposition, mimeType);
                DownloadManager.Request r = new DownloadManager.Request(Uri.parse(url));
                r.setMimeType(mimeType);
                r.setTitle(name);
                r.setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, name);
                r.setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
                ((DownloadManager) getSystemService(DOWNLOAD_SERVICE)).enqueue(r);
                toast("Saving " + name + " to Downloads");
            } catch (Exception e) {
                toast("Download failed: " + e.getMessage());
            }
        });

        loadApp();
    }

    private boolean brainOn() { return prefs.getBoolean("brain_on", true); }

    /** Ask once to be excluded from battery optimisation, so Android doesn't stop the brain. */
    private void askBatteryExemption() {
        if (prefs.getBoolean("asked_battery", false) || android.os.Build.VERSION.SDK_INT < 23) return;
        prefs.edit().putBoolean("asked_battery", true).apply();
        try {
            android.os.PowerManager pm = (android.os.PowerManager) getSystemService(POWER_SERVICE);
            if (pm != null && !pm.isIgnoringBatteryOptimizations(getPackageName())) {
                Intent i = new Intent(android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS);
                i.setData(Uri.parse("package:" + getPackageName()));
                startActivity(i);
            }
        } catch (Exception ignored) {
        }
    }

    private void useLocal() {
        prefs.edit().putBoolean("brain_on", true).putString("server", LOCAL_URL).apply();
        serverUrl = LOCAL_URL;
        localRetries = 0;
        BrainService.start(this);
        loadApp();
    }

    private void loadApp() {
        int my = ++opening;
        String url = serverUrl;
        if (web == null) return;
        if (!LOCAL_URL.equals(url) || !brainOn()) { web.loadUrl(url); return; }
        android.webkit.CookieManager.getInstance().setCookie(LOCAL_URL, "own=" + Brain.get(this).pageSecret + "; Path=/api/claude; HttpOnly; SameSite=Strict");
        // The brain in this phone needs a moment after the start. The page is opened when it answers, not before.
        new Thread(() -> {
            for (int i = 0; i < 25 && my == opening; i++) {
                try (java.net.Socket s = new java.net.Socket()) {
                    s.connect(new java.net.InetSocketAddress("127.0.0.1", Brain.HTTP_PORT), 300);
                    break;
                } catch (Exception e) {
                    android.os.SystemClock.sleep(150);
                }
            }
            ui.post(() -> { if (my == opening && web != null) web.loadUrl(url); });
        }, "open-page").start();
    }

    private void showSetup(String message) {
        String url = SETUP_URL;
        List<String> q = new ArrayList<>();
        if (message != null) q.add("msg=" + Uri.encode(message));
        if (serverUrl != null) q.add("last=" + Uri.encode(serverUrl));
        q.add("brain=" + (brainOn() ? "1" : "0"));
        if (!q.isEmpty()) url += "?" + android.text.TextUtils.join("&", q);
        opening++;
        if (web != null) web.loadUrl(url);
    }

    private static String hostOf(String url) {
        if (url == null) return "?";
        Uri u = Uri.parse(url);
        return u.getHost() + (u.getPort() > 0 ? ":" + u.getPort() : "");
    }

    private void toast(String msg) {
        ui.post(() -> Toast.makeText(this, msg, Toast.LENGTH_SHORT).show());
    }

    private void js(String code) {
        ui.post(() -> { if (web != null) web.evaluateJavascript(code, null); });
    }

    // ------------------------------------------------------------------ discovery
    private List<InetAddress> discoveryTargets() {
        List<InetAddress> out = new ArrayList<>();
        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            DhcpInfo d = wm != null ? wm.getDhcpInfo() : null;
            if (d != null && d.ipAddress != 0) {
                int mask = d.netmask != 0 ? d.netmask : 0x00FFFFFF;      // little-endian /24 fallback
                int bcast = (d.ipAddress & mask) | ~mask;
                byte[] b = {(byte) bcast, (byte) (bcast >> 8), (byte) (bcast >> 16), (byte) (bcast >> 24)};
                out.add(InetAddress.getByAddress(b));
                if (d.gateway != 0) {                                     // phone-hotspot case
                    int g = d.gateway;
                    out.add(InetAddress.getByAddress(new byte[]{(byte) g, (byte) (g >> 8), (byte) (g >> 16), (byte) (g >> 24)}));
                }
            }
            out.add(InetAddress.getByName("255.255.255.255"));
            out.add(InetAddress.getByName("127.0.0.1"));                // server running in Termux on this phone
        } catch (Exception ignored) {
        }
        return out;
    }

    private void discover() {
        if (discovering) return;
        discovering = true;
        new Thread(() -> {
            String found = null;
            try (DatagramSocket sock = new DatagramSocket()) {
                sock.setBroadcast(true);
                sock.setSoTimeout(700);
                byte[] query = "AIKC? app".getBytes();
                List<InetAddress> targets = discoveryTargets();
                for (int attempt = 0; attempt < 5 && found == null; attempt++) {
                    for (InetAddress a : targets) {
                        try {
                            sock.send(new DatagramPacket(query, query.length, a, DISCOVERY_PORT));
                        } catch (Exception ignored) {
                        }
                    }
                    long end = System.currentTimeMillis() + 900;
                    while (found == null && System.currentTimeMillis() < end) {
                        byte[] buf = new byte[256];
                        DatagramPacket p = new DatagramPacket(buf, buf.length);
                        try {
                            sock.receive(p);
                        } catch (SocketTimeoutException e) {
                            break;
                        }
                        String msg = new String(p.getData(), 0, p.getLength());
                        if (msg.startsWith("AIKC!")) {
                            int http = 5000;
                            for (String part : msg.split(" ")) {
                                if (part.startsWith("http=")) {
                                    try { http = Integer.parseInt(part.substring(5)); } catch (NumberFormatException ignored) { }
                                }
                            }
                            found = "http://" + p.getAddress().getHostAddress() + ":" + http + "/";
                        }
                    }
                }
            } catch (Exception ignored) {
            }
            discovering = false;
            final String f = found;
            js(f != null ? "window.onFound && onFound('" + f + "')" : "window.onNotFound && onNotFound()");
        }, "discovery").start();
    }

    private void connect(String raw) {
        String url = raw == null ? "" : raw.trim();
        if (url.isEmpty()) return;
        if (!url.startsWith("http://") && !url.startsWith("https://")) url = "http://" + url;
        Uri u = Uri.parse(url);
        if (u.getPort() < 0) url = u.getScheme() + "://" + u.getHost() + ":5000/";
        if (!url.endsWith("/")) url += "/";
        serverUrl = url;
        prefs.edit().putString("server", url).apply();
        loadApp();
    }

    // ------------------------------------------------------------------ JS bridge
    private class Bridge {
        @JavascriptInterface public void discover() { MainActivity.this.discover(); }

        @JavascriptInterface public void connect(String url) { ui.post(() -> MainActivity.this.connect(url)); }

        @JavascriptInterface public void changeServer() { ui.post(() -> showSetup(null)); }

        @JavascriptInterface public void useLocal() { ui.post(MainActivity.this::useLocal); }

        @JavascriptInterface public boolean brainOn() { return MainActivity.this.brainOn(); }

        @JavascriptInterface public void setBrain(boolean on) {
            ui.post(() -> {
                prefs.edit().putBoolean("brain_on", on).apply();
                if (on) BrainService.start(MainActivity.this);
                else BrainService.stop(MainActivity.this);
                toast(on ? "Phone brain is on" : "Phone brain is off");
            });
        }

        @JavascriptInterface public String lastServer() { return serverUrl == null ? "" : serverUrl; }

        @JavascriptInterface public String version() { return "2.0"; }

        @JavascriptInterface public boolean musicAccess() { return MediaWatcher.hasAccess(MainActivity.this); }

        /** Opens Android's contact picker; the chosen number goes on the call list. */
        @JavascriptInterface public void pickContact() {
            ui.post(() -> {
                try {
                    startActivityForResult(new Intent(Intent.ACTION_PICK,
                        android.provider.ContactsContract.CommonDataKinds.Phone.CONTENT_URI), 43);
                } catch (Exception e) {
                    toast("No contacts app found");
                }
            });
        }

        /** Android's own Allow / Don't allow dialog for calls + contacts (AI Chat "call Rahul"). */
        @JavascriptInterface public void requestPhonePerms() {
            ui.post(() -> requestPermissions(new String[] {
                android.Manifest.permission.CALL_PHONE, android.Manifest.permission.READ_CONTACTS }, 42));
        }

        @JavascriptInterface public void openMusicAccess() {
            ui.post(() -> {
                try {
                    startActivity(new Intent("android.settings.ACTION_NOTIFICATION_LISTENER_SETTINGS"));
                    toast("Turn on AI Keychain to show and control your music");
                } catch (Exception e) {
                    toast("Open Settings > Apps > Special access > Notification access");
                }
            });
        }

        /** The phone's list of apps that may start by themselves. Only the user can change it (see PhoneStops). */
        @JavascriptInterface public void openAutoStart() {
            ui.post(() -> {
                try {                                            // Infinix, Tecno, itel
                    startActivity(new Intent("com.cyin.himgr.applicationmanager.view.activities.AUTO_START_ACTIVITY"));
                    toast("Switch on AI Keychain in this list");
                } catch (Exception e) {
                    startActivity(new Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + getPackageName())));
                    toast("Allow AI Keychain to start by itself and to run in the background");
                }
            });
        }

        @JavascriptInterface public void copy(String text) {
            ui.post(() -> {
                ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                if (cm != null) cm.setPrimaryClip(ClipData.newPlainText("AI Keychain", text));
            });
        }
    }

    // ------------------------------------------------------------------ lifecycle
    @Override
    public void onBackPressed() {
        if (web != null && web.canGoBack()) web.goBack();
        else super.onBackPressed();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != 43 || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        String[] cols = { android.provider.ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME,
            android.provider.ContactsContract.CommonDataKinds.Phone.NUMBER };
        try (android.database.Cursor c = getContentResolver().query(data.getData(), cols, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String name = c.getString(0), number = c.getString(1);
                String err = Brain.get(this).callListAdd(name, number, "");
                toast(err == null ? "Added " + name + " to the call list" : err);
            }
        } catch (Exception e) {
            toast("Couldn't read that contact");
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(requestCode, permissions, results);
        if (requestCode == 42) Brain.get(this).emitPhone();     // the Settings card updates itself
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (web == null) createWeb();
        web.onResume();
        if (brainOn()) Brain.get(this).worker.submit(Brain.get(this)::takeClaudeKey);
    }

    @Override
    protected void onPause() {
        resumed = false;
        if (web != null) web.onPause();
        super.onPause();
    }

    /** The phone is short of memory and nobody is looking at the page: give its memory back, the brain needs little without it. */
    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (!resumed && level != TRIM_MEMORY_UI_HIDDEN) dropWeb();
    }

    @Override
    protected void onDestroy() {
        dropWeb();
        super.onDestroy();
    }
}
