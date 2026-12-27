package com.aikeychain.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Base64;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * The phone brain: the same job as phone_server/keychain/hub.py, running inside
 * the Android app so the keychain works with nothing but the phone.
 */
final class Brain {
    static final String VERSION = "2.8.1-phone";
    static final int WS_PORT = 8765, HTTP_PORT = 5000, DISCOVERY_PORT = 8766;
    private static final String TAG = "AIKC";
    private static Brain instance;

    static synchronized Brain get(Context c) {
        if (instance == null) instance = new Brain(c.getApplicationContext());
        return instance;
    }

    /** Is a meeting being recorded right now? */
    static synchronized boolean recording() { return instance != null && instance.recorder.meetings.recording(); }

    final Context ctx;
    final SharedPreferences prefs;
    final File dataDir;
    final Store store;
    final Speech speech;
    final Voice voice;
    final ExecutorService worker = Executors.newFixedThreadPool(3);
    /** Speech pieces are transcribed in order on this single thread. */
    final ExecutorService sttQueue = Executors.newSingleThreadExecutor();
    final long started = System.currentTimeMillis();

    // keychain connection
    volatile KeychainServer.Conn device;
    private final JSONObject deviceInfo = new JSONObject();

    // live state
    final ArrayDeque<JSONObject> events = new ArrayDeque<>();
    private JSONObject pipeline = obj("stage", "idle");
    private JSONObject lastNote;
    private final JSONObject mic = new JSONObject();
    private final JSONObject metrics = new JSONObject();
    private final AtomicInteger job = new AtomicInteger();
    private volatile long lastLevelEmit;
    private final java.util.concurrent.ScheduledExecutorService timers = Executors.newSingleThreadScheduledExecutor();
    final Recorder recorder;                  // meetings: recording, transcript and notes

    // ---------------------------------------------------------------- Claude Code sessions on the laptop
    /** Between the keychain and laptop_helper/. What is said and answered there goes into no log, and to no page but our own. */
    final ClaudeLink claude = new ClaudeLink(new ClaudeLink.App() {
        @Override public void claudeChanged() { emit(obj("t", "claude")); }
        @Override public void claudeLog(String what) { log("claude", what, "info"); }
    }, ClaudeLink.PORT);
    /** Only the page inside this app gets this (as a cookie): others on the Wi-Fi and other apps can't read the answers. */
    final String pageSecret = java.util.UUID.randomUUID().toString();

    private File claudeKey() { return new File(ctx.getNoBackupFilesDir(), "claude.key"); }

    /** "claude_helper.py pair" has put a key into the app's folder by USB cable? */
    void takeClaudeKey() {
        File dir = ctx.getExternalFilesDir(null);
        String what = dir == null ? null : ClaudeLink.take(new File(dir, "claude.key"), claudeKey());
        if (what == null) return;
        log("claude", what, "info");
        synchronized (this) { if (running) claude.start(ClaudeLink.kept(claudeKey())); }
    }

    /** A recording for Claude has the mode "claude:<number>". */
    private static boolean forClaude(String mode) { return mode.startsWith("claude:"); }

    private static String forLog(String mode, String words) { return forClaude(mode) ? "(for Claude)" : "'" + words + "'"; }

    // ---------------------------------------------------------------- music (now playing)
    static final class NowPlaying {
        String pkg = "", app = "", title = "", artist = "", album = "";
        boolean playing;
        long positionMs, durationMs;
        android.graphics.Bitmap art;
        String artUri = "";                    // used when the player gives a link instead of a picture
    }
    private volatile JSONObject music = obj("active", false);
    private volatile byte[] artJpeg;          // colour cover for the app
    private volatile byte[] artBits;          // 64x64 1-bit cover for the OLED (512 bytes)
    private volatile int artVersion;
    private volatile String artKey = "";
    private volatile String lastNpLine = "";

    // ---------------------------------------------------------------- phone actions (AI Chat)
    private final java.util.LinkedList<JSONObject> notifs = new java.util.LinkedList<>();   // newest first, memory only
    private final java.util.Map<String, String> notifSeen = new java.util.HashMap<>();       // key -> last title|text
    private final java.util.Map<String, String[]> notifApps = new java.util.LinkedHashMap<>(); // pkg -> {name, category}
    private volatile List<Phone.Match> choice;                                               // call waiting for the keychain
    private volatile List<Phone.Match> callSuggest = new java.util.ArrayList<>();            // "add Ashwin to the call list?"
    private volatile String callSuggestFor = "";
    private volatile int choiceId;
    private final java.util.concurrent.atomic.AtomicInteger choiceSeq = new java.util.concurrent.atomic.AtomicInteger();

    // ---------------------------------------------------------------- guided mic test
    private volatile JSONObject micTest;          // armed: what is said next with D7 is scored against this text
    private volatile long micTestAt;
    private volatile JSONObject lastMicTest;

    // ---------------------------------------------------------------- call list: the only people AI Chat may call
    static final int CALL_LIST_MAX = 25;

    JSONArray callList() {
        try { return new JSONArray(prefs.getString("call_list", "[]")); } catch (Exception e) { return new JSONArray(); }
    }

    /** @return null when added, otherwise why not. */
    synchronized String callListAdd(String name, String number, String nick) {
        name = name == null ? "" : name.trim();
        number = number == null ? "" : number.trim();
        if (Phone.digits(number).length() < 3) return "That number doesn't look right";
        if (name.isEmpty()) name = number;
        JSONArray a = callList();
        for (int i = 0; i < a.length(); i++)
            if (Phone.digits(a.optJSONObject(i).optString("number")).equals(Phone.digits(number))) return name + " is already on the list";
        if (a.length() >= CALL_LIST_MAX) return "The call list is full (" + CALL_LIST_MAX + ")";
        a.put(obj("name", name, "number", number, "nick", nick == null ? "" : nick.trim()));
        prefs.edit().putString("call_list", a.toString()).apply();
        log("phone", "added " + name + " to the call list", "info");
        List<Phone.Match> left = new java.util.ArrayList<>();
        for (Phone.Match x : callSuggest) if (!Phone.digits(x.number).equals(Phone.digits(number))) left.add(x);
        callSuggest = left;
        emitPhone();
        return null;
    }

    private synchronized void callListEdit(String number, String nick, boolean remove) {
        JSONArray a = callList(), out = new JSONArray();
        for (int i = 0; i < a.length(); i++) {
            JSONObject e = a.optJSONObject(i);
            if (Phone.digits(e.optString("number")).equals(Phone.digits(number))) {
                if (remove) { log("phone", "removed " + e.optString("name") + " from the call list", "info"); continue; }
                try { e.put("nick", nick == null ? "" : nick.trim()); } catch (Exception ignored) { }
            }
            out.put(e);
        }
        prefs.edit().putString("call_list", out.toString()).apply();
        emitPhone();
    }

    /** For the AI: "Chinmay Joshi; Sunita Patil (also called: Aai, Mummy)". */
    String callListPrompt() {
        JSONArray a = callList();
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < a.length(); i++) {
            JSONObject e = a.optJSONObject(i);
            if (sb.length() > 0) sb.append("; ");
            sb.append(e.optString("name"));
            if (!e.optString("nick").trim().isEmpty()) sb.append(" (also called: ").append(e.optString("nick").trim()).append(")");
        }
        return sb.toString();
    }

    /** The call-list name or nickname that appears in this text (spelling-tolerant), or null. */
    String listedNameIn(String text) {
        String[] words = Phone.norm(text).split(" ");
        JSONArray a = callList();
        for (int i = 0; i < a.length(); i++) {
            JSONObject e = a.optJSONObject(i);
            java.util.List<String> forms = new java.util.ArrayList<>();
            forms.add(e.optString("name"));
            for (String n : e.optString("nick").split(",")) if (!n.trim().isEmpty()) forms.add(n.trim());
            for (String f : forms) {
                String first = Phone.norm(f).split(" ")[0];
                if (first.length() < 3) continue;
                for (String w : words) if (w.equals(first) || Phone.phonetic(w).equals(Phone.phonetic(first))) return e.optString("number");
            }
        }
        return null;
    }

    /** For speech-to-text: every name and nickname, comma separated. */
    String callListHint() {
        JSONArray a = callList();
        java.util.LinkedHashSet<String> names = new java.util.LinkedHashSet<>();
        for (int i = 0; i < a.length(); i++) {
            JSONObject e = a.optJSONObject(i);
            names.add(e.optString("name").trim());
            for (String n : e.optString("nick").split(",")) if (!n.trim().isEmpty()) names.add(n.trim());
        }
        names.remove("");
        return String.join(", ", names);
    }

    boolean notifRead() { return prefs.getBoolean("notif_read", false); }
    boolean notifPopups() { return prefs.getBoolean("notif_popups", false); }
    boolean popupFor(String pkg, String cat) {
        String k = "notif_app_" + pkg;
        return prefs.contains(k) ? prefs.getBoolean(k, true) : Phone.popupByDefault(pkg, cat);
    }

    /** "ai" (assistant: eyes, notes, chat) or "music" (now-playing screen is the keychain's home). */
    String keychainMode() { return prefs.getString("kc_mode", "ai"); }
    // the Wi-Fi choice last requested from the app (null = none pending)
    private volatile String wantedWifi;
    private volatile long wantedWifiAt;
    private volatile boolean mirrorOn;

    // app clients (Server-Sent Events)
    static final class Client {
        final int id;
        final LinkedBlockingQueue<String> q = new LinkedBlockingQueue<>(400);
        volatile boolean mirror, behind;
        Client(int id) { this.id = id; }
        void tell(String s) { if (!q.offer(s)) behind = true; }
    }
    final Map<Integer, Client> clients = new ConcurrentHashMap<>();
    private final AtomicInteger clientIds = new AtomicInteger();

    private KeychainServer keychainServer;
    private HttpServer httpServer;
    private volatile boolean running;
    private boolean resumed;
    volatile JSONObject stops;                 // the phone switched the app off: see PhoneStops

    private Brain(Context ctx) {
        this.ctx = ctx;
        Awake.ready(ctx);
        this.prefs = ctx.getSharedPreferences("aikc_brain", Context.MODE_PRIVATE);
        this.dataDir = new File(ctx.getFilesDir(), "data");
        this.store = new Store(dataDir);
        this.speech = new Speech(ctx);
        this.voice = new Voice(ctx);
        this.recorder = new Recorder(this);
        try {
            deviceInfo.put("connected", false);
            mic.put("level", 0).put("last", speech.lastStats);
            metrics.put("utterances", 0).put("frames", 0).put("audio_bytes", 0);
        } catch (Exception ignored) { }
    }

    static JSONObject obj(Object... kv) {
        JSONObject o = new JSONObject();
        try { for (int i = 0; i + 1 < kv.length; i += 2) o.put((String) kv[i], kv[i + 1]); } catch (Exception ignored) { }
        return o;
    }

    // ------------------------------------------------------------------ lifecycle
    synchronized void start() {
        if (running) {                             // the watchdog looks in every ten minutes: time for what is still waiting for the internet
            if (recorder.meetings.unwritten()) Awake.hold(75_000);
            return;
        }
        running = true;
        boolean first = !resumed;
        resumed = true;
        if (first) recorder.meetings.resumeAll();  // before the keychain can connect: it may continue one of them
        try {
            keychainServer = new KeychainServer(this);
            keychainServer.start();
            httpServer = new HttpServer(this);
            httpServer.start();
            log("server", "phone brain v" + VERSION + " ready - keychain ws :" + WS_PORT + " - app http :" + HTTP_PORT, "info");
            for (String ip : addresses()) log("server", "app on the LAN -> http://" + ip + ":" + HTTP_PORT, "info");
            if (apiKey().isEmpty()) log("server", "NVIDIA API key not set - add it in Settings", "warn");
        } catch (Exception e) {
            log("server", "could not start: " + e.getMessage(), "error");
        }
        claude.start(ClaudeLink.kept(claudeKey()));
        worker.submit(() -> {                      // the offline speech model: ready on disk, in memory only when it is used
            if (!(cloudStt() ? speech.unpack() : speech.load())) log("stt", speech.error(), "warn");
        });
        if (!first) return;                        // switched off and on again: the timers below are still running
        stops = PhoneStops.look(ctx, prefs);
        if (stops != null) log("server", stops.optString("kind").equals("off")
            ? "this phone has switched the app off: it must be allowed in the phone's list of apps that may start by themselves"
            : "this phone ends the app again and again to save memory: it must be locked in the view of the recent apps", "warn");
        // music + notifications: keep watching players and keep the listener attached (some phones drop it)
        timers.scheduleAtFixedRate(() -> MediaWatcher.keepAlive(ctx), 0, 30, java.util.concurrent.TimeUnit.SECONDS);
        timers.scheduleAtFixedRate(() -> {
            if (music.optBoolean("playing")) { lastNpLine = npLine(); deviceSend(lastNpLine); }
        }, 15, 15, java.util.concurrent.TimeUnit.SECONDS);
        timers.scheduleAtFixedRate(() -> deviceSend(timeLine()), 1, 1, java.util.concurrent.TimeUnit.HOURS);
        timers.scheduleAtFixedRate(() -> { if (cloudStt()) speech.unloadIfIdle(180_000); }, 60, 60, java.util.concurrent.TimeUnit.SECONDS);
    }

    synchronized void stop() {
        running = false;
        if (keychainServer != null) keychainServer.stop();
        if (httpServer != null) httpServer.stop();
        claude.stop();
    }

    boolean isRunning() { return running; }

    /** The phone is short of memory: give back what isn't needed right now. */
    void trimMemory() { worker.submit(() -> { if (cloudStt()) speech.unloadIfIdle(5000); }); }

    String apiKey() { return prefs.getString("api_key", ""); }
    String model() { return prefs.getString("model", Llm.DEFAULT_MODEL); }
    String sttModel() { return prefs.getString("stt_model", Llm.DEFAULT_STT_MODEL); }
    /** auto | en | hi | mr */
    String lang() { return prefs.getString("lang", "auto"); }
    boolean cloudStt() { return !"offline".equals(prefs.getString("stt", "cloud")); }
    String geminiKey() { return prefs.getString("gemini_key", ""); }
    String speechEngine() { return geminiKey().isEmpty() ? "NVIDIA " + sttModel().replaceAll(".*/", "") : "Google " + Llm.geminiName(); }
    Llm llm() {
        Llm l = new Llm(apiKey(), model(), sttModel());
        l.geminiKey = geminiKey();
        l.aiName = aiName();
        return l;
    }

    /** What the assistant is called on the keychain, in the app and by itself. */
    String aiName() { return prefs.getString("ai_name", "Mimo"); }

    /** @return the cleaned name, or null if it isn't usable. */
    String setAiName(String name) {
        String n = name == null ? "" : name.replaceAll("[^\\p{L}\\p{M}\\p{N} ]", "").trim().replaceAll("\\s+", " ");
        if (n.isEmpty()) return null;
        if (n.length() > 12) n = n.substring(0, 12).trim();
        prefs.edit().putString("ai_name", n).apply();
        deviceSend("NAME:" + Text.oledSafe(Text.hasDevanagari(n) ? Text.romanize(n) : n, 12));
        log("settings", "assistant name: " + n, "info");
        emit(obj("t", "ai_name", "name", n));
        return n;
    }

    String langTag() { return "auto".equals(lang()) ? "en" : lang(); }

    String maskedKey() {
        String k = apiKey();
        if (k.isEmpty()) return "";
        return k.length() > 12 ? k.substring(0, 6) + "…" + k.substring(k.length() - 4) : "set";
    }

    static List<String> addresses() {
        List<String> out = new ArrayList<>();
        try {
            for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!ni.isUp() || ni.isLoopback()) continue;
                for (InetAddress a : Collections.list(ni.getInetAddresses())) {
                    if (a instanceof Inet4Address) out.add(a.getHostAddress());
                }
            }
        } catch (Exception ignored) { }
        if (out.isEmpty()) out.add("127.0.0.1");
        return out;
    }

    // ------------------------------------------------------------------ events
    void log(String src, String msg, String level) {
        JSONObject e = obj("ts", System.currentTimeMillis() / 1000.0, "src", src, "msg", msg, "level", level);
        synchronized (events) {
            events.addLast(e);
            while (events.size() > 400) events.removeFirst();
        }
        Log.i(TAG, "[" + src + "] " + msg);
        try { emit(new JSONObject(e.toString()).put("t", "log")); } catch (Exception ignored) { }
    }

    JSONArray recentEvents(int n) {
        JSONArray a = new JSONArray();
        synchronized (events) {
            int skip = Math.max(0, events.size() - n), i = 0;
            for (JSONObject e : events) if (i++ >= skip) a.put(e);
        }
        return a;
    }

    void emit(JSONObject o) {
        String s = o.toString();
        for (Client c : clients.values()) c.tell(s);
    }

    private void emitMirror(String s) {
        for (Client c : clients.values()) if (c.mirror) c.tell(s);
    }

    Client register() {
        Client c = new Client(clientIds.incrementAndGet());
        clients.put(c.id, c);
        return c;
    }

    void unregister(Client c) {
        clients.remove(c.id);
        updateMirror();
    }

    // ------------------------------------------------------------------ device
    boolean deviceSend(String text) {
        KeychainServer.Conn d = device;
        return d != null && d.sendText(text);
    }

    void setDeviceInfo(JSONObject patch) {
        synchronized (deviceInfo) {
            try {
                Iterator<String> it = patch.keys();
                while (it.hasNext()) { String k = it.next(); deviceInfo.put(k, patch.get(k)); }
                deviceInfo.put("last_seen", System.currentTimeMillis() / 1000.0);
            } catch (Exception ignored) { }
        }
        emit(obj("t", "device", "device", deviceSnapshot()));
    }

    JSONObject deviceSnapshot() {
        synchronized (deviceInfo) {
            try { return new JSONObject(deviceInfo.toString()); } catch (Exception e) { return new JSONObject(); }
        }
    }

    void updateMirror() {
        boolean want = false;
        for (Client c : clients.values()) want |= c.mirror;
        if (want != mirrorOn || want) {
            mirrorOn = want;
            deviceSend("MIRROR:" + (want ? 1 : 0));
        }
    }

    /** The clock on the keychain: TIME:<unix seconds>|<minutes ahead of UTC here>|<12 or 24> */
    private String timeLine() {
        long now = System.currentTimeMillis();
        return "TIME:" + now / 1000 + "|" + java.util.TimeZone.getDefault().getOffset(now) / 60000 + "|"
            + (android.text.format.DateFormat.is24HourFormat(ctx) ? 24 : 12);
    }

    void onDeviceConnected(KeychainServer.Conn c) {
        if (c.bench) {                             // a test client next to the real keychain
            c.sendText("WELCOME " + obj("server", VERSION, "time", System.currentTimeMillis() / 1000));
            return;
        }
        KeychainServer.Conn old = device;
        device = c;
        if (old != null && old != c) { log("keychain", "new connection replaces the previous one", "warn"); old.close(); }
        setDeviceInfo(obj("connected", true, "ip", c.peer, "server_ip", c.local, "connected_at", System.currentTimeMillis() / 1000.0));
        log("keychain", "connected from " + c.peer, "info");
        c.sendText("WELCOME " + obj("server", VERSION, "time", System.currentTimeMillis() / 1000));
        c.sendText("LANG:" + langTag());
        c.sendText("NAME:" + Text.oledSafe(Text.hasDevanagari(aiName()) ? Text.romanize(aiName()) : aiName(), 12));
        c.sendText("MODE:" + keychainMode());
        byte[] bits = artBits;
        c.sendFrame(0x2, bits != null ? artFrame(bits) : new byte[] { 0x03 });
        c.sendText(npLine());
        updateMirror();
        claude.connected(c, c::sendText);
    }

    void onDeviceClosed(KeychainServer.Conn c) {
        c.recording = false;
        recorder.linkLost(c);
        claude.closed(c);
        if (device == c) {
            device = null;
            setDeviceInfo(obj("connected", false, "off", c.bye != null, "disconnected_at", System.currentTimeMillis() / 1000.0));
            if (c.bye == null) log("keychain", "disconnected", "warn");
        }
    }

    /** Per-connection recording state lives on the connection. */
    void onDeviceBinary(KeychainServer.Conn c, byte[] data) {
        if (data.length == 0) return;
        int kind = data[0] & 0xff;
        if (kind == 0x01) {
            Meeting m = c.meeting;
            if (m != null || c.recording) Awake.hold(60_000);
            if (m != null) recorder.audio(c, m, data, 1, data.length - 1);                     // every second goes to a file
            else if (c.recording && c.audio.size() < 16000 * 2 * 90) c.audio.write(data, 1, data.length - 1);   // chat: 60 s at most
            if (c.recording) segmentFeed(c, data, 1, data.length - 1);
            if (c.bench) return;
            bump("audio_bytes", data.length - 1);
            long now = System.currentTimeMillis();
            if (now - lastLevelEmit >= 80) {
                lastLevelEmit = now;
                int peak = 1;
                for (int i = 1; i + 1 < data.length; i += 2) peak = Math.max(peak, Math.abs((short) ((data[i] & 0xff) | (data[i + 1] << 8))));
                double db = 20 * Math.log10(peak / 32768.0);
                int lvl = (int) Math.max(0, Math.min(100, (db + 60) / 54 * 100));
                try { mic.put("level", lvl); } catch (Exception ignored) { }
                emit(obj("t", "level", "v", lvl));
            }
        } else if (kind == 0x02 && data.length == 1025) {
            bump("frames", 1);
            if (mirrorOn) {
                String b64 = Base64.encodeToString(data, 1, 1024, Base64.NO_WRAP);
                emitMirror(obj("t", "fb", "d", b64).toString());
            }
        }
    }

    void onDeviceText(KeychainServer.Conn c, String text) {
        text = text.trim();
        try {
            if (c.bench && !text.startsWith("REC:") && !text.equals("CANCEL")) return;
            if (text.startsWith("STAT ")) {
                JSONObject st = new JSONObject(text.substring(5));
                setDeviceInfo(st);
                recorder.screen(c, st.optString("screen"));
                return;
            }
            if (text.equals("PING")) { c.sendText("PONG"); return; }
            if (text.startsWith("CC:")) { claude.text(c, text); return; }
            if (text.startsWith("EVT ")) { log("keychain", text.substring(4), "info"); return; }
            if (text.startsWith("BYE")) {                // switching itself off; the link closes next
                String why = text.length() > 4 ? text.substring(4) : "";
                c.bye = why;
                log("keychain", "switched off" + (why.equals("button") ? " with the BOOT button"
                    : why.equals("idle") ? " after 30 min unused" : why.equals("battery") ? " - battery low, charge it"
                    : "") + ". Hold BOOT for 1 s to switch it on.", why.equals("battery") ? "warn" : "info");
                return;
            }
            if (text.startsWith("WIFI:NETS ")) {
                JSONArray nets = new JSONArray(text.substring(10));
                setDeviceInfo(obj("nets", nets));
                List<String> names = new ArrayList<>();
                for (int i = 0; i < nets.length(); i++) names.add(nets.optString(i));
                log("keychain", "saved Wi-Fi networks: " + android.text.TextUtils.join(", ", names), "info");
                return;
            }
            if (text.startsWith("WIFI:INFO ")) {
                JSONObject info = new JSONObject(text.substring(10));
                setDeviceInfo(obj("wifi_seen", info.optJSONObject("seen") == null ? new JSONObject() : info.optJSONObject("seen"),
                    "wifi_fail", info.optString("fail"), "wifi_prefer", info.optString("prefer")));
                if (!info.optString("fail").isEmpty()) log("keychain", "Wi-Fi problem: " + info.optString("fail"), "warn");
                // A choice sent while the keychain was switching networks can be lost: send it again.
                String want = wantedWifi;
                if (want != null) {
                    if (want.equals(info.optString("prefer"))) wantedWifi = null;
                    else if (System.currentTimeMillis() - wantedWifiAt < 180000) c.sendText("WIFI:USE:" + want);
                    else wantedWifi = null;
                }
                return;
            }
            log("keychain", "<- " + text.substring(0, Math.min(80, text.length())), "info");
            if (text.startsWith("HELLO ")) {
                setDeviceInfo(new JSONObject(text.substring(6)).put("off", false));   // it's back on
                c.sendText(timeLine());
                recorder.hello(c);
            } else if (text.startsWith("REC:START")) {
                recorder.leave(c);
                recorder.stopWaiting(c);
                c.mode = text.startsWith("REC:START:CLAUDE:") ? "claude:" + text.substring(17) : text.endsWith("CHAT") ? "chat" : "note";
                c.audio.reset();
                c.seg.reset();
                c.segMs = c.segSpeechMs = c.segSilenceMs = c.segCount = c.totalSpeechMs = c.segFrames = 0;
                c.audioMs = 0;
                c.lastPiece = "";
                c.noise = 400;
                c.histPos = c.histN = 0;
                c.floorDb = 40;
                c.hpf.reset();
                c.piecesKept = c.piecesDropped = c.piecesUnclear = 0;
                c.recStartedAt = System.currentTimeMillis();
                c.pausedAt = c.pausedMs = 0;
                synchronized (c.live) { c.live.setLength(0); }
                c.segError = null;
                job.incrementAndGet();
                if (c.mode.equals("note")) {
                    if (real(c)) endMicTest("a meeting is being recorded");      // a test is read with D7: never take a meeting for one
                    c.recording = recorder.start(c);
                } else if (forClaude(c.mode)) {
                    if (real(c)) { endMicTest("a command for Claude is being spoken"); setStage("idle", null, null, null, null); }   // an answer that was still coming is given up
                    c.recording = claude.ready(c);
                    if (!c.recording) { c.endedAt = System.currentTimeMillis(); c.sendText("ERR:Laptop not connected"); }
                } else {
                    c.recording = true;
                    if (real(c)) setStage("listening", c.mode, null, null, null);
                }
            } else if (text.startsWith("REC:CONTINUE")) {
                c.mode = "note";
                c.hpf.reset();
                c.seg.reset();
                c.segMs = c.segSpeechMs = c.segSilenceMs = c.segFrames = 0;
                if (recorder.resume(c)) { c.recording = true; job.incrementAndGet(); }
                else onDeviceText(c, "REC:START:NOTE");      // nothing to continue: start fresh
            } else if (text.equals("REC:PAUSE") || text.equals("REC:RESUME")) {
                if (text.endsWith("PAUSE")) { cutSegment(c); c.pausedAt = System.currentTimeMillis(); }   // words so far appear right away
                else if (c.pausedAt > 0) { c.pausedMs += System.currentTimeMillis() - c.pausedAt; c.pausedAt = 0; }
                if (c.meeting != null) recorder.pause(c, text.endsWith("PAUSE"));
                else if (real(c)) setStage(text.endsWith("PAUSE") ? "paused" : "listening", c.mode, null, null, null);
            } else if (text.equals("REC:END") && c.meeting != null) {
                c.recording = false;
                bump("utterances", 1);
                recorder.end(c);
            } else if (text.equals("REC:END")) {
                if (!c.recording) {                         // the storage ran full, or the app was restarted in between
                    if (System.currentTimeMillis() - c.endedAt > 60_000) c.sendText("ERR:Recording was cut off");
                    return;
                }
                c.recording = false;
                c.recEndedAt = System.currentTimeMillis();
                cutSegment(c);
                final byte[] pcm = c.audio.toByteArray();
                c.audio.reset();
                final int j = job.get();
                final String mode = c.mode;
                if (real(c)) { if (!forClaude(mode)) setStage("transcribing", mode, null, null, null); deviceSend("STAGE:transcribing"); }
                sttQueue.submit(() -> finishUtterance(c, pcm, mode, j));   // runs after the pieces
            } else if (text.equals("REC:CANCEL") || text.equals("CANCEL")) {
                c.recording = false;
                c.audio.reset();
                job.incrementAndGet();
                if (text.startsWith("REC:")) recorder.discard(c); else recorder.stopWaiting(c);
                if (real(c)) setStage("idle", null, null, null, null);
            } else if (text.startsWith("ASK:")) {
                String[] parts = text.split(":", 3);
                if (parts.length == 3 && !parts[2].trim().isEmpty()) {
                    final int j = job.incrementAndGet();
                    final String q = parts[2].trim(), mode = parts[1].toLowerCase();
                    worker.submit(() -> answer(q, mode, "keychain", j, true, false));
                }
            } else if (text.equals("SAVE")) {
                String why = saveLastNote();
                c.sendText(why == null ? "SAVED" : "SAVE_FAIL:" + why);
            } else if (text.equals("CLEAR")) {
                lastNote = null;
                setStage("idle", null, null, null, null);
                c.sendText("CLEARED");
            } else if (text.startsWith("MEDIA:")) {
                String a = text.substring(6).toLowerCase(java.util.Locale.US);
                if (!MediaWatcher.control(a)) c.sendText("ERR:No music app is playing");
                else recorder.after(2, () -> c.sendText(npLine()));      // what the player really did, also if it did nothing
            } else if (text.startsWith("CHOICE:")) {
                onChoice(text.substring(7));
            } else if (text.startsWith("MODE:SET:")) {
                setKeychainMode(text.substring(9), false);
            } else if (text.equals("CHAT:RESET")) {
                newChatTopic();
                c.sendText("CHAT_RESET");
            }
        } catch (Exception e) {
            log("keychain", "bad message: " + e.getMessage(), "warn");
        }
    }

    private void bump(String key, long by) {
        synchronized (metrics) { try { metrics.put(key, metrics.optLong(key) + by); } catch (Exception ignored) { } }
    }

    /** Stop waiting for the test sentence: what is said from now on is a normal question or meeting again. */
    private void endMicTest(String why) {
        if (micTest == null) return;
        micTest = null;
        if (!why.isEmpty()) log("mic", "mic test ended: " + why, "info");
        emit(obj("t", "mic_test", "armed", false));
    }

    // ------------------------------------------------------------------ pipeline
    synchronized void setStage(String stage, String mode, String heard, String reply, String error) {
        try {
            JSONObject p = new JSONObject(pipeline.toString());
            if ("listening".equals(stage) || "transcribing".equals(stage)) { p.put("heard", ""); p.put("reply", ""); p.put("error", ""); }
            p.put("stage", stage).put("ts", System.currentTimeMillis() / 1000.0);
            if (mode != null) p.put("mode", mode);
            if (heard != null) p.put("heard", heard);
            if (reply != null) p.put("reply", reply);
            if (error != null) p.put("error", error);
            p.remove("percent");
            p.remove("waiting");
            pipeline = p;
            emit(obj("t", "pipeline", "pipeline", p));
        } catch (Exception ignored) { }
    }

    /** The Device tab shows what the keychain is doing: a question typed in the app must not take it over meanwhile. */
    private void stage(boolean typed, String stage, String mode, String heard, String reply, String error) {
        KeychainServer.Conn c = device;
        if (typed && (c != null && c.recording || recorder.onTab())) return;
        setStage(stage, mode, heard, reply, error);
    }

    /** The Device tab says that a meeting is being recorded. */
    synchronized boolean showsRecording() {
        String s = pipeline.optString("stage");
        return "note".equals(pipeline.optString("mode")) && (s.equals("listening") || s.equals("paused"));
    }

    boolean isCurrent(int j) { return j == job.get(); }

    /** A recording from the keychain itself (not a file replayed for testing). */
    private static boolean real(KeychainServer.Conn c) { return !c.bench; }

    // ------------------------------------------------------------------ piece-by-piece speech
    /** Energy-based pause detection on the live audio; each phrase is transcribed as soon as it ends. */
    private void segmentFeed(KeychainServer.Conn c, byte[] data, int off, int len) {
        // 120 Hz high-pass first: wind and traffic rumble otherwise raise the "room" level and hide
        // quiet or distant speech. The filtered audio is also what the speech recogniser gets.
        byte[] f = c.hpf.process(data, off, len);
        c.seg.write(f, 0, f.length);
        int n = f.length / 2;
        if (n == 0) return;
        double acc = 0;
        for (int i = 0; i < n; i++) {
            int v = (short) ((f[2 * i] & 0xff) | (f[2 * i + 1] << 8));
            acc += (double) v * v;
        }
        double rms = Math.sqrt(acc / n);
        int ms = n * 1000 / Speech.RATE;
        c.segMs += ms;
        c.audioMs += ms;
        float db = (float) (20 * Math.log10(Math.max(rms, 1)));
        if (c.segFrames < c.segDb.length) c.segDb[c.segFrames++] = db;
        // Room noise floor = the quietest 15 % of the last ~3 s. It follows a fan, traffic or a
        // speaker hum within a second, so the pauses between sentences are always found.
        c.hist[c.histPos] = db;
        c.histPos = (c.histPos + 1) % c.hist.length;
        if (c.histN < c.hist.length) c.histN++;
        if ((c.histPos & 7) == 0 || c.histN < 16) {
            float[] h = java.util.Arrays.copyOf(c.hist, c.histN);
            java.util.Arrays.sort(h);
            c.floorDb = h[(int) (h.length * 0.15)];
        }
        // 9 dB above the room. The old fixed floor (41.6 = -49 dBFS) was above a normal voice at 1 m in the
        // open (~-54 dBFS, no walls to reflect it), so outdoor speech counted as silence. 30 = -60 dBFS only
        // keeps the mic's own hiss out.
        boolean speech = db > Math.max(c.floorDb + 9, 30f);
        if (speech) { c.segSpeechMs += ms; c.totalSpeechMs += ms; c.segSilenceMs = 0; } else c.segSilenceMs += ms;
        boolean pauseAfterSpeech = c.segSpeechMs >= 250 && c.segSilenceMs >= 550;
        if (pauseAfterSpeech || c.segMs >= 7000) cutSegment(c);
    }

    private void cutSegment(KeychainServer.Conn c) {
        final byte[] piece = c.seg.toByteArray();
        final int pieceMs = piece.length / 32, speechMs = c.segSpeechMs;
        // Speech near the mic swings 20+ dB between syllables and pauses; steady noise or a faint
        // far-away voice swings much less. Measure the swing (10th..90th percentile) of this piece.
        float[] db = java.util.Arrays.copyOf(c.segDb, c.segFrames);
        java.util.Arrays.sort(db);
        final float swing = db.length < 10 ? 0 : db[(int) (db.length * 0.9)] - db[(int) (db.length * 0.1)];
        c.seg.reset();
        c.segMs = c.segSpeechMs = c.segSilenceMs = c.segFrames = 0;
        if (speechMs < 250) return;                      // nothing that looks like speech: never sent
        if (swing < 10) { c.piecesDropped++; return; }   // steady noise: never sent
        if (c.meeting != null) { recorder.caption(c, c.meeting, piece); return; }
        final boolean borderline = swing < 22;           // faint or distant speech: the model checks it first
        final int j = job.get(), idx = ++c.segCount;
        final String lang = lang(), mode = c.mode;
        sttQueue.submit(() -> {
            if (j != job.get()) return;                                      // cancelled / new recording
            String t = transcribePiece(piece, lang, c, borderline);
            if (t.isEmpty()) c.piecesUnclear++; else c.piecesKept++;
            if (j != job.get() || t.isEmpty()) return;
            String all;
            synchronized (c.live) {
                if (c.live.length() > 0) c.live.append(' ');
                c.live.append(t);
                all = c.live.toString();
            }
            log("stt", String.format(java.util.Locale.US, "piece %d (%.1fs, swing %.0f dB): %s", idx, pieceMs / 1000.0, swing, forLog(mode, t)), "info");
            if (!real(c)) return;                     // a replayed test: nothing on the keychain or in the app's cards
            String tail = all.length() > 400 ? all.substring(all.length() - 400) : all;
            deviceSend("PARTIAL:" + Text.oledSafe(Text.hasDevanagari(tail) ? Text.romanize(tail) : tail, 190));
            if (!forClaude(mode)) setLiveHeard(all);
        });
    }

    /** Cloud speech for every language, offline Vosk as the English fallback. */
    private String transcribePiece(byte[] raw, String lang, KeychainServer.Conn c, boolean borderline) {
        JSONObject[] st = new JSONObject[1];
        byte[] clean = Speech.condition(raw, st);
        if (st[0].optBoolean("silent")) return "";
        if (cloudStt() && !(apiKey().isEmpty() && geminiKey().isEmpty())) {
            try {
                byte[] wav = Speech.wavBytes(clean);
                if (borderline) {
                    String verdict = llm().clarity(wav, Gate.USER);
                    if (verdict != null && !"CLEAR".equals(verdict)) {
                        log("stt", "skipped an unclear piece (" + verdict.toLowerCase(java.util.Locale.US) + " speech)", "info");
                        return "";
                    }
                }
                // Plain transcription first. Given a list of names, the model turns unsure or faint speech into one
                // of them ("Kunal", "Mahesh P Armstrong" - seen in real use), so the call-list names are only used
                // for a second pass when the words already contain a call request, to get the name spelled right.
                // (A "commands like call ..." hint was also tested and dropped: it invented "call" in Hindi/Marathi.)
                Llm.Result r = llm().transcribe(wav, lang, "", Gate.USER);
                String names = "chat".equals(c.mode) ? callListHint() : "";
                // Second pass with the names only if the plain words already hold a call word or a listed name
                // ("Gauri Ashwin" -> "Call Ashwin"), and kept only if it still has a call word and the SAME person:
                // a pass that turns "Ashwin" into "Kunal" is rejected.
                String heardName = names.isEmpty() || !r.ok ? null : listedNameIn(r.text);
                if (r.ok && !names.isEmpty() && (CALL_WORDS.matcher(r.text).find() || heardName != null)) {
                    Llm.Result named = llm().transcribe(wav, lang, names, Gate.USER);
                    boolean samePerson = heardName == null || heardName.equals(listedNameIn(named.text));
                    if (named.ok && CALL_WORDS.matcher(named.text).find() && samePerson) {
                        if (!named.text.equals(r.text)) log("stt", "call heard as '" + r.text + "' -> with your call list: '" + named.text + "'", "info");
                        r = named;
                    }
                }
                if (r.ok) {
                    String t = r.text;
                    if (t.isEmpty()) return "";                       // no words in it
                    LoopGuard g = LoopGuard.check(t, -1, raw.length / 32000.0);
                    if (g.state == LoopGuard.BAD || Text.isStockInvention(t, borderline) || t.equalsIgnoreCase(c.lastPiece)) {
                        log("stt", "dropped a suspicious piece (" + g.why + "): " + forLog(c.mode, t), "info");
                        return "";
                    }
                    t = g.text;
                    c.lastPiece = t;
                    return t;
                }
                c.segError = r.error;
                log("stt", "cloud speech failed: " + r.error, "warn");
            } catch (Exception e) {
                c.segError = e.getMessage();
                log("stt", "cloud speech failed: " + e.getMessage(), "warn");
            }
        }
        if ("hi".equals(lang) || "mr".equals(lang)) {
            c.segError = "Hindi and Marathi recognition needs internet (mobile data).";
            return "";
        }
        try { return speech.recognizeOffline(clean); }
        catch (Exception e) { c.segError = e.getMessage(); return ""; }
    }

    synchronized void setLiveHeard(String text) {
        try {
            JSONObject p = new JSONObject(pipeline.toString()).put("heard", text);
            pipeline = p;
            emit(obj("t", "pipeline", "pipeline", p));
        } catch (Exception ignored) { }
    }

    /** How far the transcript of the meeting is that just ended, and why it is not moving ("" = it is). */
    synchronized void setProgress(int percent, String waiting) {
        if (!pipeline.optString("stage").matches("transcribing|thinking")) return;                // it shows something else by now
        try {
            pipeline = new JSONObject(pipeline.toString()).put("percent", percent).put("waiting", waiting);
            emit(obj("t", "pipeline", "pipeline", pipeline));
        } catch (Exception ignored) { }
    }

    /** What the microphone card describes: a minute of the last meeting as long as its recording exists, otherwise the last question.
     *  A meeting can only be heard on the phone itself, never on other devices in the Wi-Fi. */
    byte[] lastSound(boolean onThisPhone) throws Exception {
        JSONObject rep = mic.optJSONObject("last");
        String id = rep == null ? "" : rep.optString("recording");
        if (!id.isEmpty()) {
            Meeting m = onThisPhone && recorder.meetings.hasAudio(id) ? recorder.meetings.find(id) : null;
            return m == null ? null : Speech.wavBytes(m.sample());
        }
        File f = new File(dataDir, "last_utterance.wav");
        if (!f.exists()) return null;
        try (java.io.FileInputStream in = new java.io.FileInputStream(f)) { return HttpServer.readAll(in); }
    }

    void micReport(JSONObject rep) {
        try { mic.put("last", rep); } catch (Exception ignored) { }
        emit(obj("t", "mic", "mic", mic));
    }

    /** The line in the phone's notification bar. */
    void serviceStatus() {
        String t = "";
        for (Meeting m : recorder.meetings.open()) {
            if (m.test || m.finished) continue;
            t = m.recording ? m.link == null ? "Meeting: waiting for the keychain to come back" : "Recording a meeting"
                : !m.waiting.isEmpty() ? "Meeting saved. Notes are waiting: " + m.waiting
                : m.allDone() ? "Writing the meeting notes" : "Transcribing the meeting: " + m.percent() + "%";
        }
        BrainService.status(ctx, t);
    }

    /** AI Chat, commands for Claude, mic tests. Runs on sttQueue after every piece of this recording has been transcribed. */
    private void finishUtterance(KeychainServer.Conn c, byte[] pcm, String mode, int j) {
        bump("utterances", 1);
        JSONObject[] stOut = new JSONObject[1];
        byte[] clean = Speech.condition(pcm, stOut);
        JSONObject st = stOut[0];
        String text;
        synchronized (c.live) { text = c.live.toString().trim(); }
        double seconds = c.audioMs / 1000.0;
        JSONObject rep = Speech.report(pcm);
        if (pcm.length > 0 && real(c) && !forClaude(mode)) {
            speech.lastStats = st;
            try {
                long wall = c.recEndedAt - c.recStartedAt - c.pausedMs;
                if (c.recStartedAt > 0 && wall > 3000) rep.put("received_pct", Math.min(100, Math.round(100.0 * c.audioMs / wall)));
                rep.put("pieces_kept", c.piecesKept).put("pieces_dropped", c.piecesDropped).put("pieces_unclear", c.piecesUnclear)
                    .put("words", text.isEmpty() ? 0 : text.split("\\s+").length).put("mode", mode);
                if (rep.has("received_pct") && rep.optInt("received_pct") < 95)
                    rep.getJSONArray("tips").put("Only " + rep.optInt("received_pct") + "% of the audio arrived: the Wi-Fi link is weak here.");
                for (java.util.Iterator<String> k = st.keys(); k.hasNext(); ) { String key = k.next(); if (!rep.has(key)) rep.put(key, st.get(key)); }
                if (clean.length > 0) Speech.writeWav(new File(dataDir, "last_utterance.wav"), clean);
                Speech.writeWav(new File(dataDir, "last_raw.wav"), pcm);          // untouched, for measuring
                mic.put("last", rep);
            } catch (Exception ignored) { }
            emit(obj("t", "mic", "mic", mic));
            log("mic", String.format(java.util.Locale.US, "recording: voice %.0f dBFS, noise %.0f dBFS, SNR %.0f dB, %d%% wind, pieces %d kept / %d unclear / %d noise -> %s",
                rep.optDouble("voice_dbfs"), rep.optDouble("noise_dbfs"), rep.optDouble("snr_db"), rep.optInt("wind_pct"),
                c.piecesKept, c.piecesUnclear, c.piecesDropped, rep.optString("verdict")), "info");
        }
        if (!isCurrent(j)) return;
        // Chat is push-to-talk: the user meant to speak. If no piece got through (a short message has no pause
        // to measure the background from), try the whole recording once when anything was clearly above the
        // mic's own hiss; the clarity check still rejects plain noise.
        byte[] filtered = text.isEmpty() && !"note".equals(mode) && pcm.length > 0 ? new Speech.HighPass(120).process(pcm, 0, pcm.length) : null;
        if (filtered != null && Speech.secondsAbove(filtered, 22) >= 0.25) {
            String t = transcribePiece(filtered, lang(), c, true);
            if (!t.isEmpty()) {
                log("stt", "short message heard on a second try: " + forLog(mode, t), "info");
                text = t;
                synchronized (c.live) { c.live.setLength(0); c.live.append(t); }
            }
            if (!isCurrent(j)) return;                       // given up in the meantime
        }
        JSONObject mt = c.recStartedAt > 0 && c.recStartedAt < micTestAt ? null : micTest;
        if (mt != null) {                                    // guided mic test: score it, don't answer it
            micTest = null;
            double acc = Text.wordAccuracy(mt.optString("text"), text);
            int pct = (int) Math.round(acc * 100);
            lastMicTest = obj("text", mt.optString("text"), "heard", text, "accuracy", pct, "report", rep,
                "label", mt.optString("label"), "ts", System.currentTimeMillis() / 1000.0);
            emit(obj("t", "mic_test", "test", lastMicTest));
            log("mic", "mic test (" + mt.optString("label") + "): " + pct + "% of words right, " + rep.optString("verdict"), "info");
            String line = "Mic test: " + pct + "% of words right. Voice " + Math.round(rep.optDouble("snr_db")) + " dB above the noise ("
                + rep.optString("verdict") + ").";
            if (real(c)) {                                  // a real keychain recording (not a replayed file)
                deviceSend("LANG:en");
                deviceSend(("chat".equals(mode) ? "REPLY:CHAT:" : "REPLY:NOTE:") + Text.oledSafe(line));
            }
            if (real(c)) setStage("reply", null, null, line, "");
            return;
        }
        log("stt", String.format(java.util.Locale.US, "%d pieces, %.0f s recorded -> %d characters", c.segCount, seconds, text.length()), "info");
        if (text.isEmpty()) {
            String why = seconds < Speech.MIN_SECONDS ? "Too short. Hold the button while you speak."
                : c.segError != null ? c.segError
                : c.totalSpeechMs < 300 ? "I only heard background noise. Speak closer to the mic."
                : "I couldn't make out the words. Speak closer to the mic.";
            String brief = c.segError != null && c.segError.contains("internet") ? "Needs internet"
                : seconds < Speech.MIN_SECONDS ? "Too short" : "Couldn't hear - speak closer";
            if (forClaude(mode)) { log("pipeline", why, "warn"); c.sendText("ERR:" + brief); }
            else fail(why, j, brief);
            return;
        }
        if (!real(c)) return;                                // a replayed file: the log shows what was heard
        final String transcript = text;
        if (forClaude(mode)) {                               // they come back sealed, as the laptop got them: "send this?"
            if (!claude.said(c, mode.substring(7), text)) c.sendText("ERR:Laptop not connected");
        } else if ("chat".equals(mode)) {
            deviceSend("HEARD:" + Text.oledSafe(Text.hasDevanagari(text) ? Text.romanize(text) : text, 200));
            worker.submit(() -> answer(transcript, "chat", "keychain", j, true, false));
        } else {
            worker.submit(() -> meetingNotes(transcript, (int) seconds, "keychain", j, true));
        }
    }

    /** Notes from text (typed or pasted in the app, or a very short recording). j = -1 when it didn't come from the keychain. */
    Llm.Result meetingNotes(String text, int durationS, String source, int j, boolean toDevice) {
        stage(!toDevice, "thinking", "note", text, null, null);
        if (toDevice) deviceSend("STAGE:notes");
        Llm.Result res = llm().meetingNotes(text, lang(), durationS, -1);
        synchronized (metrics) { try { metrics.put("llm_ms", res.latencyMs); } catch (Exception ignored) { } }
        try {
            JSONObject note = res.ok ? Notes.parse(res.text) : null;
            if (note == null) note = obj("title", text.length() > 60 ? text.substring(0, 60) + "…" : text, "key_points", new JSONArray(),
                "summary", "Notes could not be written (" + res.error + "). The text is saved below.",
                "decisions", new JSONArray(), "action_items", new JSONArray(), "language", "en", "oled", "");
            String title = note.optString("title"), oled = Notes.forScreen(note.optString("summary"), note.optString("oled"));
            meetingSaved(note.put("lang", note.optString("language", "en")).put("transcript", text).put("duration_s", durationS).put("source", source));
            stage(!toDevice, "reply", null, null, title + "\n\n" + note.optString("summary"), "");
            if (toDevice && isCurrent(j)) {
                deviceSend("LANG:" + note.optString("lang", "en"));
                deviceSend("REPLY:NOTE:" + Text.oledSafe((Text.hasDevanagari(title) ? Text.romanize(title) : title).toUpperCase(java.util.Locale.US) + "\n" + oled));
                deviceSend("SAVED");
            }
            return new Llm.Result(note.optString("summary"), true, "", res.latencyMs);
        } catch (Exception e) {
            fail("Could not save the notes: " + e.getMessage(), toDevice ? j : -1, "Could not save notes");
            return new Llm.Result("", false, String.valueOf(e.getMessage()), res.latencyMs);
        }
    }

    void meetingSaved(JSONObject note) throws Exception {
        store.addMeeting(note);
        lastNote = note.put("saved", true);
        log("notes", "meeting notes saved: '" + note.optString("title") + "' (" + note.optInt("duration_s") + " s, "
            + note.optString("transcript").length() + " characters)", "info");
        emit(obj("t", "notes_updated"));
        emit(obj("t", "last_note", "note", lastNote));
    }

    /** Ask the AI in note or chat mode; j = -1 for questions typed in the app. */
    Llm.Result answer(String question, String mode, String source, int j, boolean toDevice, boolean push) {
        if (!"chat".equals(mode)) return meetingNotes(question, 0, source, j, toDevice);
        String lang = lang();
        stage(!toDevice, "thinking", mode, question, null, null);
        if (toDevice) deviceSend("STAGE:thinking");
        Llm.Result res;
        try {
            if (mode.equals("chat")) {
                List<JSONObject> history = llmHistory(store.chatContext());
                try { store.chatAdd("user", question, source); } catch (IllegalStateException e) { log("store", e.getMessage(), "warn"); }
                emit(obj("t", "chat_updated"));
                res = llm().chat(history, question, lang, callListPrompt());
            } else {
                res = llm().note(question, lang);
            }
        } catch (Exception e) {
            res = new Llm.Result("", false, "AI request failed: " + e.getMessage(), 0);
        }
        synchronized (metrics) { try { metrics.put("llm_ms", res.latencyMs); } catch (Exception ignored) { } }
        log("llm", mode + " " + res.latencyMs + " ms ok=" + res.ok + " -> '"
            + (res.ok ? res.text : res.error).substring(0, Math.min(90, (res.ok ? res.text : res.error).length())) + "'", "info");
        if (!res.ok) {
            fail(res.error, toDevice ? j : -1, null);
            return res;
        }
        JSONObject act = mode.equals("chat") ? parseAction(res.text) : null;
        if (act == null && mode.equals("chat")) act = impliedCall(question, res.text);
        if (act != null) {
            log("phone", "chat asked for: " + act, "info");
            if ("call".equals(act.optString("action"))) {
                String said = callAction(act, j, toDevice);
                if (said == null) return new Llm.Result("(confirm the call on the keychain)", true, "", res.latencyMs);
                res = new Llm.Result("LANG: en\n" + said, true, "", res.latencyMs);
            } else {
                res = notificationsAnswer(act, question, lang, res.latencyMs);
                if (!res.ok) { fail(res.error, toDevice ? j : -1, null); return res; }
            }
        }
        String[] parts = Text.parseReply(res.text, lang);
        String reply = parts[0].isEmpty() ? res.text : parts[0], roman = parts[1], replyLang = parts[2];
        res = new Llm.Result(reply, true, "", res.latencyMs);
        try {
            if (mode.equals("chat")) {
                if (act != null) store.chatAdd("assistant", res.text, "phone", act);
                else store.chatAdd("assistant", res.text, "ai");
                emit(obj("t", "chat_updated"));
            } else {
                lastNote = obj("question", question, "answer", res.text, "saved", false, "source", source,
                    "ts", System.currentTimeMillis() / 1000.0);
                emit(obj("t", "last_note", "note", lastNote));
            }
        } catch (Exception e) {
            log("store", "could not save: " + e.getMessage(), "warn");
        }
        stage(!toDevice || !isCurrent(j), "reply", null, null, res.text, "");      // too late: a meeting may be running by now
        String oled = Text.oledSafe(roman.isEmpty() ? reply : roman);
        boolean shown = false;
        if (toDevice && isCurrent(j)) { deviceSend("LANG:" + replyLang); deviceSend("REPLY:" + mode.toUpperCase() + ":" + oled); shown = true; }
        else if (push) { deviceSend("LANG:" + replyLang); deviceSend("PUSH:" + mode.toUpperCase() + ":" + oled); shown = true; }
        return res;
    }

    private void fail(String message, int j, String shortMsg) {
        stage(j == -1 || !isCurrent(j), "error", null, null, null, message);
        log("pipeline", message, "warn");
        if (j != -1 && isCurrent(j)) deviceSend("ERR:" + Text.oledSafe(shortMsg != null ? shortMsg : message, 90));
    }

    /** Meeting notes are saved automatically; this only confirms it. @return null if there is a saved note. */
    synchronized String saveLastNote() {
        return lastNote == null ? "Nothing recorded yet" : null;
    }

    JSONObject lastNote() { return lastNote; }

    int newChatTopic() {
        try {
            int t = store.newTopic();
            log("chat", "new topic #" + t, "info");
            emit(obj("t", "chat_updated"));
            return t;
        } catch (Exception e) { return 0; }
    }

    // ------------------------------------------------------------------ app commands
    JSONObject appCommand(JSONObject msg, Client client) {
        String t = msg.optString("t");
        JSONObject offline = obj("t", "error", "msg", "Keychain is offline");
        switch (t) {
            case "ping":
                return obj("t", "pong", "id", msg.opt("id"));
            case "mirror":
                if (client != null) client.mirror = msg.optBoolean("on");
                updateMirror();
                return null;
            case "btn": {
                String b = msg.optString("b").toUpperCase(), a = msg.optString("a", "tap").toLowerCase();
                if (!(b.equals("D6") || b.equals("D7") || b.equals("D10") || b.equals("BOOT"))
                    || !java.util.Arrays.asList("tap", "long", "vlong", "down", "up").contains(a)) return obj("t", "error", "msg", "Unknown button");
                if (!deviceSend("BTN:" + b + ":" + a)) return offline;
                if (!a.equals("up")) log("app", "remote " + b + " " + a, "info");
                return null;
            }
            case "mood":
                return deviceSend("MOOD:" + (Math.abs(msg.optInt("v")) % 6)) ? null : offline;
            case "wifi_add": {
                String ssid = msg.optString("ssid").trim(), pw = msg.optString("password");
                if (ssid.isEmpty() || ssid.length() > 32 || (ssid + pw).matches("(?s).*[\\t\\r\\n].*"))
                    return obj("t", "error", "msg", "Network name must be 1-32 characters");
                if (!pw.isEmpty() && (pw.length() < 8 || pw.length() > 63)) return obj("t", "error", "msg", "Wi-Fi passwords are 8-63 characters");
                if (!deviceSend("WIFI:ADD:" + ssid + "\t" + pw)) return offline;
                log("app", "added Wi-Fi network '" + ssid + "' to the keychain", "info");   // password never logged
                return obj("t", "toast", "msg", "Sent " + ssid + " to the keychain");
            }
            case "media": {
                String a = msg.optString("a", "toggle");
                if (!MediaWatcher.control(a)) return obj("t", "error", "msg",
                    MediaWatcher.hasAccess(ctx) ? "No music app is playing" : "Allow music access first");
                return null;
            }
            case "phone_set": {
                String key = msg.optString("key");
                if (!key.equals("notif_read") && !key.equals("notif_popups")) return obj("t", "error", "msg", "Unknown setting");
                boolean on = msg.optBoolean("on");
                prefs.edit().putBoolean(key, on).apply();
                if (key.equals("notif_read") && !on) synchronized (notifs) { notifs.clear(); notifSeen.clear(); }
                log("phone", (key.equals("notif_read") ? "AI Chat reading notifications: " : "notification pop-ups on the keychain: ")
                    + (on ? "on" : "off"), "info");
                emitPhone();
                return null;
            }
            case "mic_test": {
                if (msg.optBoolean("cancel")) { endMicTest(""); return null; }
                String sentence = msg.optString("text").trim();
                if (sentence.isEmpty()) return obj("t", "error", "msg", "No test sentence");
                final JSONObject test = obj("text", sentence, "label", msg.optString("label", ""), "at", System.currentTimeMillis());
                micTestAt = System.currentTimeMillis();
                micTest = test;
                recorder.after(180, () -> { if (micTest == test) endMicTest("nobody read the sentence for 3 minutes"); });
                log("mic", "mic test armed (" + msg.optString("label") + "): read the sentence on the keychain", "info");
                emit(obj("t", "mic_test", "armed", true));
                return obj("t", "toast", "msg", "Now hold D7 on the keychain and read the sentence");
            }
            case "call_list": {
                String op = msg.optString("op");
                if (op.equals("add")) {
                    String err = callListAdd(msg.optString("name"), msg.optString("number"), msg.optString("nick"));
                    return err == null ? obj("t", "toast", "msg", "Added to the call list") : obj("t", "error", "msg", err);
                }
                if (op.equals("del") || op.equals("nick")) { callListEdit(msg.optString("number"), msg.optString("nick"), op.equals("del")); return null; }
                if (op.equals("dismiss")) { callSuggest = new java.util.ArrayList<>(); emitPhone(); return null; }
                return obj("t", "error", "msg", "Unknown call-list change");
            }
            case "notif_app": {
                String pkg = msg.optString("pkg");
                if (pkg.isEmpty()) return obj("t", "error", "msg", "No app");
                prefs.edit().putBoolean("notif_app_" + pkg, msg.optBoolean("on")).apply();
                emitPhone();
                return null;
            }
            case "kc_mode":
                setKeychainMode(msg.optString("mode"), true);
                return obj("t", "toast", "msg", "music".equals(keychainMode()) ? "Keychain: music player" : "Keychain: AI assistant");
            case "wifi_use": {
                String ssid = msg.optString("ssid").trim();
                wantedWifi = ssid;
                wantedWifiAt = System.currentTimeMillis();
                if (!deviceSend("WIFI:USE:" + ssid)) return offline;
                log("app", "keychain Wi-Fi set to " + (ssid.isEmpty() ? "automatic" : "'" + ssid + "'"), "info");
                return obj("t", "toast", "msg", ssid.isEmpty() ? "Keychain picks the strongest network" : "Keychain switching to " + ssid);
            }
            case "wifi_del": {
                String ssid = msg.optString("ssid").trim();
                if (!deviceSend("WIFI:DEL:" + ssid)) return offline;
                log("app", "removed Wi-Fi network '" + ssid + "' from the keychain", "info");
                return null;
            }
            case "ask": {
                final String text = msg.optString("text").trim();
                final String mode = "chat".equals(msg.optString("mode")) ? "chat" : "note";
                if (!text.isEmpty()) {
                    final boolean toDev = device != null && !recorder.onTab();      // never into the middle of a meeting
                    final int j = toDev ? job.incrementAndGet() : -1;
                    log("app", "test question (" + mode + "): '" + text + "'", "info");
                    worker.submit(() -> answer(text.substring(0, Math.min(300, text.length())), mode, "app", j, toDev, false));
                }
                return null;
            }
            default:
                return obj("t", "error", "msg", "Unknown command '" + t + "'");
        }
    }

    // ------------------------------------------------------------------ phone actions
    /** The model's one-line JSON action ({"action":"call"|"notifications",...}), or null for a normal reply. */
    static JSONObject parseAction(String text) {
        int a = text.indexOf('{'), z = text.lastIndexOf('}');
        if (a < 0 || z <= a) return null;
        String before = text.substring(0, a).replaceAll("(?im)^\\s*LANG:\\s*\\w+\\s*$", "").trim();
        if (!before.isEmpty()) return null;                 // braces inside an ordinary answer
        try {
            JSONObject o = new JSONObject(text.substring(a, z + 1));
            String k = o.optString("action");
            return k.equals("call") || k.equals("notifications") ? o : null;
        } catch (Exception e) {
            return null;
        }
    }

    /**
     * The AI's view of the chat. Phone turns appear as the action JSON it produced ({"action":"call",...});
     * outcomes like "Calling X..." are left out, otherwise the model learns to answer "Calling X..." in text
     * and nothing gets dialled.
     */
    static List<JSONObject> llmHistory(List<JSONObject> ctx) {
        List<JSONObject> out = new java.util.ArrayList<>();
        String lastUser = null;
        for (JSONObject m : ctx) {
            String c = m.optString("content");
            if ("phone".equals(m.optString("source"))) {
                JSONObject a = m.optJSONObject("action");
                if (a != null) out.add(obj("role", "assistant", "content", a.toString()));
                continue;
            }
            // messages saved before this was fixed
            if ("assistant".equals(m.optString("role")) && (c.startsWith("Calling ") || c.equals("Call cancelled.")
                || (c.startsWith("Call ") && c.endsWith("(confirm on the keychain)")))) continue;
            // the model introducing itself by its own name: one such answer in the history beats the "your name
            // is Mimo" instruction every time (tested 3/3), so the AI never sees those
            if ("assistant".equals(m.optString("role")) && (SELF_NAME.matcher(c).find() || (c.contains("Mimo") || c.contains("mimo"))
                && Llm.OTHER_SELF.matcher(c).find())) continue;
            // refusals ("I don't have information about...", "I'm here to help with phone tasks"): the model copies them
            if ("assistant".equals(m.optString("role")) && REFUSAL.matcher(c).find()) continue;
            // an answer in a different script from its question (English asked, Hindi answered): a bad example
            if ("assistant".equals(m.optString("role")) && lastUser != null && Text.hasDevanagari(lastUser) != Text.hasDevanagari(c)) continue;
            if ("user".equals(m.optString("role"))) lastUser = c;
            out.add(m);
        }
        return out;
    }

    private static final java.util.regex.Pattern SELF_NAME =
        java.util.regex.Pattern.compile("(?i)nemotron|developed by nvidia|an? (large )?language model (developed|created|trained|made) by"
            + "|nvidia.{0,40}(trained|developed|created|made|built|प्रशिक्षित|विकसित|बनाया)|(trained|developed|created|made|built).{0,40}nvidia");
    private static final java.util.regex.Pattern REFUSAL = java.util.regex.Pattern.compile(
        "(?i)i don'?t have (specific|detailed|any|much|enough)? ?(information|info|details|knowledge|access)|"
        + "not in my knowledge|here to help with (your )?phone tasks|i can only help with|i'?m not able to (provide|answer)|"
        + "can'?t see (pictures|images|photos)");
    private static final java.util.regex.Pattern CALL_WORDS =
        java.util.regex.Pattern.compile("(?i)\\b(call|phone|ring|dial)\\b|कॉल|फोन|फ़ोन");
    private static final java.util.regex.Pattern CALLING_REPLY =
        java.util.regex.Pattern.compile("(?is)^\\s*(?:LANG:\\s*\\w{2}\\s*)?(?:ok(?:ay)?[,.!]?\\s*)?(?:calling|dialing|phoning|ringing)\\s+(.{1,40}?)[\\s.!…]*$");

    /** The model answered "Calling Chino..." in text for a call request: treat it as the call action. */
    static JSONObject impliedCall(String question, String reply) {
        if (!CALL_WORDS.matcher(question).find()) return null;
        java.util.regex.Matcher m = CALLING_REPLY.matcher(reply);
        if (!m.matches()) return null;
        return obj("action", "call", "who", m.group(1).trim(), "alt", new JSONArray());
    }

    /**
     * "Call Rahul": find the contact and ask the keychain to confirm (D7 call, D6 next match, D10 cancel).
     * From the app (phone in hand) it opens the dialer instead. @return reply text, or null = waiting for the keychain.
     */
    private String callAction(JSONObject act, int j, boolean toDevice) {
        String who = act.optString("who").trim();
        List<String> alts = new java.util.ArrayList<>();
        JSONArray al = act.optJSONArray("alt");
        for (int i = 0; al != null && i < al.length(); i++) alts.add(al.optString(i));
        JSONArray list = callList();
        if (list.length() == 0)
            return "Your call list is empty. Add people in the AI Keychain app: Settings > Phone actions > Add from contacts.";
        if (!Phone.canCall(ctx))
            return "To call from the keychain, open the AI Keychain app, Settings > Phone actions, and allow calls.";
        List<Phone.Match> m = Phone.matchList(list, who, alts, 4);
        if (m.isEmpty()) {
            String said = who.isEmpty() ? "That person" : who;
            List<Phone.Match> found = Phone.searchContacts(ctx, who, 3);
            callSuggest = found;
            callSuggestFor = said;
            emitPhone();
            log("phone", "'" + said + "' isn't on the call list" + (found.isEmpty() ? "" : "; offering " + found.get(0).name + " from contacts"), "info");
            return found.isEmpty()
                ? said + " isn't on your call list. Add them in the app: Settings > Phone actions."
                : said + " isn't on your call list. Found " + found.get(0).name + " in your contacts: tap Add in the app to allow calls.";
        }
        StringBuilder names = new StringBuilder();
        for (Phone.Match x : m) names.append(names.length() > 0 ? ", " : "").append(x.name).append(" (").append(x.score).append(")");
        log("phone", "call '" + who + "' -> " + names, "info");

        if (!toDevice) {                                    // typed in the app: open the dialer, the user presses call
            try {
                android.content.Intent i = new android.content.Intent(android.content.Intent.ACTION_DIAL,
                    android.net.Uri.fromParts("tel", m.get(0).number, null)).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
                ctx.startActivity(i);
                return "Opening the dialer for " + m.get(0).name + ".";
            } catch (Exception e) {
                return m.get(0).name + ": " + m.get(0).number;
            }
        }
        int id = choiceSeq.incrementAndGet();
        choice = m;
        choiceId = id;
        StringBuilder sb = new StringBuilder("CHOICE:").append(id).append("|CALL");
        for (Phone.Match x : m) {
            String sub = x.name.equals(x.number) ? "" : x.number;
            sb.append('|').append(oledField(x.name, 40).replace('~', '-')).append('~').append(oledField(sub, 30).replace('~', '-'));
        }
        if (isCurrent(j)) deviceSend(sb.toString());
        try { store.chatAdd("assistant", "Call " + m.get(0).name + "? (confirm on the keychain)", "phone", act); } catch (Exception ignored) { }
        emit(obj("t", "chat_updated"));
        stage(!isCurrent(j), "reply", null, null, "Call " + m.get(0).name + "? Confirm on the keychain.", "");
        final List<Phone.Match> mine = m;
        timers.schedule(() -> { if (choice == mine) choice = null; }, 40, java.util.concurrent.TimeUnit.SECONDS);
        return null;
    }

    /** Keychain answered the call card: "<id>:<index>" or "<id>:X". */
    private void onChoice(String spec) {
        int c = spec.indexOf(':');
        if (c < 0) return;
        List<Phone.Match> m = choice;
        int id;
        try { id = Integer.parseInt(spec.substring(0, c)); } catch (Exception e) { return; }
        if (m == null || id != choiceId) return;
        choice = null;
        String pick = spec.substring(c + 1);
        String reply;
        if (pick.equals("X")) {
            reply = "Call cancelled.";
            log("phone", "call cancelled on the keychain", "info");
        } else {
            int i;
            try { i = Integer.parseInt(pick); } catch (Exception e) { return; }
            if (i < 0 || i >= m.size()) return;
            Phone.Match x = m.get(i);
            boolean ok = Phone.placeCall(ctx, x.number);
            reply = ok ? "Calling " + x.name + "..." : "Couldn't start the call. Allow calls in the app (Settings > Phone actions).";
            log("phone", ok ? "calling " + x.name : "call failed (permission?)", ok ? "info" : "warn");
        }
        try { store.chatAdd("assistant", reply, "phone", null); } catch (Exception ignored) { }
        emit(obj("t", "chat_updated"));
        deviceSend("LANG:en");
        deviceSend("REPLY:CHAT:" + Text.oledSafe(reply));
    }

    /** "Any new messages?" - answered from the notifications seen since they were switched on. */
    private Llm.Result notificationsAnswer(JSONObject act, String question, String lang, int ms) {
        if (!notifRead() || !MediaWatcher.hasAccess(ctx))
            return new Llm.Result("LANG: en\nTo read your notifications, open the AI Keychain app, Settings > Phone actions, "
                + "and turn on 'AI Chat can read notifications'.", true, "", ms);
        StringBuilder list = new StringBuilder();
        long now = System.currentTimeMillis();
        synchronized (notifs) {
            for (JSONObject n : notifs) {
                long ageMin = (now - (long) (n.optDouble("ts") * 1000)) / 60000;
                if (ageMin > 24 * 60) continue;
                list.append("- [").append(n.optString("app")).append("] ").append(n.optString("title"))
                    .append(": ").append(n.optString("text")).append(" (")
                    .append(ageMin < 1 ? "just now" : ageMin < 60 ? ageMin + " min ago" : (ageMin / 60) + " h ago").append(")\n");
            }
        }
        if (list.length() == 0) return new Llm.Result("LANG: en\nNo new notifications since you turned this on.", true, "", ms);
        try {
            Llm.Result r = llm().notifications(list.toString(), question, lang);
            return new Llm.Result(r.text, r.ok, r.error, ms + r.latencyMs);
        } catch (Exception e) {
            return new Llm.Result("", false, "AI request failed: " + e.getMessage(), ms);
        }
    }

    /** Called by MediaWatcher (UI thread) for every posted notification; does nothing unless switched on. */
    void onPhoneNotification(android.service.notification.StatusBarNotification sbn) {
        if (!notifRead() && !notifPopups()) return;
        final String[] n = Phone.readNotification(ctx, sbn);
        if (n == null) return;
        final String key = sbn.getKey();
        final long when = sbn.getPostTime();
        musicQ.execute(() -> {
            try { addNotification(key, n, when); } catch (Exception e) { log("phone", "notification: " + e, "warn"); }
        });
    }

    private void addNotification(String key, String[] n, long when) {
        String pkg = n[0], title = n[1], text = n[2], cat = n[3];
        String app = MediaWatcher.label(ctx, pkg);
        synchronized (notifs) {
            String sig = title + "|" + text;
            if (sig.equals(notifSeen.get(key))) return;     // apps re-post the same notification
            if (notifSeen.size() > 300) notifSeen.clear();
            notifSeen.put(key, sig);
            notifApps.put(pkg, new String[] { app, cat });
            if (notifRead()) {
                notifs.addFirst(obj("app", app, "pkg", pkg, "title", title, "text", text, "ts", when / 1000.0));
                while (notifs.size() > 40) notifs.removeLast();
            }
        }
        if (notifPopups() && popupFor(pkg, cat) && device != null) {
            String head = android.app.Notification.CATEGORY_CALL.equals(cat) ? "Call"
                : android.app.Notification.CATEGORY_MISSED_CALL.equals(cat) ? "Missed call" : app;
            deviceSend("NOTIF:" + oledField(head, 14) + "|" + oledField(title, 40) + "|" + oledField(text, 120));
        }
        emitPhone();
    }

    JSONObject phoneSnapshot() {
        JSONArray apps = new JSONArray();
        synchronized (notifs) {
            for (java.util.Map.Entry<String, String[]> e : notifApps.entrySet())
                apps.put(obj("pkg", e.getKey(), "app", e.getValue()[0], "on", popupFor(e.getKey(), e.getValue()[1])));
        }
        JSONArray sug = new JSONArray();
        for (Phone.Match x : callSuggest) sug.put(obj("name", x.name, "number", x.number));
        return obj("call_list", callList(), "suggest", sug, "suggest_for", callSuggestFor,
            "can_call", Phone.canCall(ctx), "can_contacts", Phone.canReadContacts(ctx),
            "notif_access", MediaWatcher.hasAccess(ctx), "notif_read", notifRead(), "notif_popups", notifPopups(),
            "apps", apps, "count", notifs.size());
    }

    void emitPhone() { emit(obj("t", "phone", "phone", phoneSnapshot())); }

    // ------------------------------------------------------------------ music
    void setKeychainMode(String mode, boolean tellKeychain) {
        mode = "music".equals(mode) ? "music" : "ai";
        prefs.edit().putString("kc_mode", mode).apply();
        if (tellKeychain) deviceSend("MODE:" + mode);
        log("music", "keychain mode: " + ("music".equals(mode) ? "music player" : "AI assistant"), "info");
        emit(obj("t", "kc_mode", "mode", mode));
    }

    JSONObject musicSnapshot() {
        try {
            return new JSONObject(music.toString()).put("access", MediaWatcher.hasAccess(ctx)).put("mode", keychainMode());
        } catch (Exception e) { return obj("active", false); }
    }

    byte[] artJpeg() { return artJpeg; }

    /** One ordered background lane for music updates: they write to the keychain socket, which Android forbids on the UI thread. */
    private final ExecutorService musicQ = Executors.newSingleThreadExecutor();

    /** Called by MediaWatcher (on the UI thread) whenever the song, its state or its position changes (null = no player). */
    void setNowPlaying(NowPlaying np) {
        musicQ.execute(() -> {
            try { applyNowPlaying(np); } catch (Exception e) { log("music", "update failed: " + e, "warn"); }
        });
    }

    private synchronized void applyNowPlaying(NowPlaying np) {
        JSONObject m;
        if (np == null || (np.title.isEmpty() && np.artist.isEmpty())) {
            m = obj("active", false);
            if (artBits != null || artJpeg != null) { artBits = null; artJpeg = null; artKey = ""; artVersion++; }
        } else {
            if (np.art == null && !np.artUri.isEmpty()) np.art = loadArt(np.artUri);
            // players often send the title first and the cover a moment later: re-check when the cover shows up
            String key = np.pkg + "|" + np.title + "|" + np.album + "|" + (np.art != null);
            if (!key.equals(artKey)) {
                artKey = key;
                if (np.art != null) {
                    artJpeg = jpeg(np.art, 320);
                    artBits = ditherCover(np.art);
                } else {
                    artJpeg = null;
                    artBits = null;
                }
                artVersion++;
                KeychainServer.Conn d = device;
                if (d != null) d.sendFrame(0x2, artBits != null ? artFrame(artBits) : new byte[] { 0x03 });  // 0x03 alone = no cover
                if (!np.title.isEmpty()) log("music", "now playing: " + np.title + (np.artist.isEmpty() ? "" : " - " + np.artist) + " (" + np.app + ")", "info");
            }
            m = obj("active", true, "title", np.title, "artist", np.artist, "album", np.album, "app", np.app,
                "playing", np.playing, "position_ms", np.positionMs, "duration_ms", np.durationMs,
                "at", System.currentTimeMillis(), "art", artJpeg != null, "art_version", artVersion);
        }
        music = m;
        emit(obj("t", "music", "music", musicSnapshot()));
        String line = npLine();
        if (!line.equals(lastNpLine)) { lastNpLine = line; deviceSend(line); }
    }

    /** NP:<playing>|<pos ms>|<duration ms>|<app>|<title>|<artist>   ("NP:" alone = nothing playing) */
    private String npLine() {
        JSONObject m = music;
        if (!m.optBoolean("active")) return "NP:";
        long pos = m.optLong("position_ms");
        if (m.optBoolean("playing")) pos += System.currentTimeMillis() - m.optLong("at");
        return "NP:" + (m.optBoolean("playing") ? 1 : 0) + "|" + (pos / 1000 * 1000) + "|" + m.optLong("duration_ms") + "|"
            + oledField(m.optString("app"), 16) + "|" + oledField(m.optString("title"), 60) + "|" + oledField(m.optString("artist"), 60);
    }

    private static String oledField(String s, int max) {
        String t = Text.oledSafe(Text.hasDevanagari(s) ? Text.romanize(s) : s, max).replace('|', '/').replace('\n', ' ');
        return t.isEmpty() && !s.isEmpty() ? "?" : t;
    }

    private static byte[] artFrame(byte[] bits) {
        byte[] f = new byte[1 + bits.length];
        f[0] = 0x03;
        System.arraycopy(bits, 0, f, 1, bits.length);
        return f;
    }

    /** Cover given as a link (content://, file://, android.resource:// or http[s]://). Runs on the music lane, never the UI thread. */
    private android.graphics.Bitmap loadArt(String uri) {
        java.io.InputStream in = null;
        try {
            android.net.Uri u = android.net.Uri.parse(uri);
            String scheme = u.getScheme() == null ? "" : u.getScheme();
            if (scheme.startsWith("http")) {
                java.net.HttpURLConnection h = (java.net.HttpURLConnection) new java.net.URL(uri).openConnection();
                h.setConnectTimeout(4000);
                h.setReadTimeout(6000);
                in = h.getInputStream();
            } else {
                in = ctx.getContentResolver().openInputStream(u);
            }
            byte[] data = readAll(in, 4 << 20);
            android.graphics.BitmapFactory.Options o = new android.graphics.BitmapFactory.Options();
            o.inJustDecodeBounds = true;
            android.graphics.BitmapFactory.decodeByteArray(data, 0, data.length, o);
            o.inSampleSize = 1;
            while (Math.min(o.outWidth, o.outHeight) / (o.inSampleSize * 2) >= 320) o.inSampleSize *= 2;
            o.inJustDecodeBounds = false;
            return android.graphics.BitmapFactory.decodeByteArray(data, 0, data.length, o);
        } catch (Throwable e) {
            log("music", "couldn't load the cover: " + e.getClass().getSimpleName(), "info");
            return null;
        } finally {
            try { if (in != null) in.close(); } catch (Exception ignored) { }
        }
    }

    private static byte[] readAll(java.io.InputStream in, int max) throws java.io.IOException {
        java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        for (int n; (n = in.read(buf)) > 0; ) {
            o.write(buf, 0, n);
            if (o.size() > max) throw new java.io.IOException("cover too big");
        }
        return o.toByteArray();
    }

    private static byte[] jpeg(android.graphics.Bitmap src, int size) {
        try {
            android.graphics.Bitmap b = android.graphics.Bitmap.createScaledBitmap(src, size, size, true);
            java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
            b.compress(android.graphics.Bitmap.CompressFormat.JPEG, 85, o);
            return o.toByteArray();
        } catch (Exception e) { return null; }
    }

    /**
     * Album cover -> 64x64 black/white for the OLED (the screen's full height).
     * Centre crop, smooth step-down scaling, contrast stretch, light sharpening, then
     * Atkinson dithering (the classic 1-bit Macintosh look): it keeps edges and dark
     * areas clean where Floyd-Steinberg turns a small cover into noise.
     * Packed MSB-first, 8 bytes per row (Adafruit drawBitmap format) = 512 bytes.
     */
    static byte[] ditherCover(android.graphics.Bitmap src) {
        final int N = 64;
        int w = src.getWidth(), h = src.getHeight(), side = Math.min(w, h);
        android.graphics.Bitmap b = android.graphics.Bitmap.createBitmap(src, (w - side) / 2, (h - side) / 2, side, side);
        while (b.getWidth() / 2 >= N * 2) b = android.graphics.Bitmap.createScaledBitmap(b, b.getWidth() / 2, b.getWidth() / 2, true);
        b = android.graphics.Bitmap.createScaledBitmap(b, N, N, true);

        float[] g = new float[N * N];
        for (int y = 0; y < N; y++) {
            for (int x = 0; x < N; x++) {
                int p = b.getPixel(x, y);
                g[y * N + x] = 0.299f * ((p >> 16) & 0xff) + 0.587f * ((p >> 8) & 0xff) + 0.114f * (p & 0xff);
            }
        }
        // sharpen: g + 1.1 * (g - blur3x3), ignoring tiny differences
        float[] s = g.clone();
        for (int y = 1; y < N - 1; y++) {
            for (int x = 1; x < N - 1; x++) {
                int i = y * N + x;
                float blur = (4 * g[i] + 2 * (g[i - 1] + g[i + 1] + g[i - N] + g[i + N])
                    + g[i - N - 1] + g[i - N + 1] + g[i + N - 1] + g[i + N + 1]) / 16f;
                float d = g[i] - blur;
                if (Math.abs(d) > 2) s[i] = g[i] + 1.1f * d;
            }
        }
        float[] sorted = s.clone();
        java.util.Arrays.sort(sorted);
        float lo = sorted[(int) (N * N * 0.02)], hi = sorted[(int) (N * N * 0.98)];
        float span = Math.max(24, hi - lo);
        for (int i = 0; i < s.length; i++) s[i] = Math.max(0, Math.min(255, (s[i] - lo) * 255f / span));

        byte[] out = new byte[N * N / 8];
        final int[][] spread = { {1, 0}, {2, 0}, {-1, 1}, {0, 1}, {1, 1}, {0, 2} };   // Atkinson: 6 x 1/8 of the error
        for (int y = 0; y < N; y++) {
            for (int x = 0; x < N; x++) {
                int i = y * N + x;
                float old = s[i];
                boolean on = old >= 128;
                if (on) out[y * (N / 8) + x / 8] |= (byte) (0x80 >> (x & 7));
                float e = (old - (on ? 255 : 0)) / 8f;
                for (int[] d : spread) {
                    int X = x + d[0], Y = y + d[1];
                    if (X >= 0 && X < N && Y < N) s[Y * N + X] += e;
                }
            }
        }
        return out;
    }

    // ------------------------------------------------------------------ replay diagnostic
    /** Feed a 16 kHz mono 16-bit recording through the live pipeline at real-time speed. */
    void replay(final byte[] pcm, final String mode) {
        worker.submit(() -> {
            KeychainServer.Conn c = new KeychainServer.Conn();
            log("app", String.format(java.util.Locale.US, "replaying %.1f s recording", pcm.length / 32000.0), "info");
            onDeviceText(c, "REC:START:" + ("chat".equals(mode) ? "CHAT" : "NOTE"));
            byte[] frame = new byte[513];
            frame[0] = 0x01;
            long t0 = System.currentTimeMillis();
            for (int off = 0, n = 0; off + 512 <= pcm.length; off += 512, n++) {
                System.arraycopy(pcm, off, frame, 1, 512);
                onDeviceBinary(c, frame);
                long due = t0 + (n + 1) * 16L;
                long wait = due - System.currentTimeMillis();
                if (wait > 0) try { Thread.sleep(wait); } catch (InterruptedException e) { return; }
            }
            onDeviceText(c, "REC:END");
        });
    }

    // ------------------------------------------------------------------ voice self-test
    JSONObject voiceTest(String lang) {
        String phrase = "hi".equals(lang) ? "नमस्ते, आज मौसम कैसा है?"
            : "mr".equals(lang) ? "नमस्कार, आज हवामान कसे आहे?" : "Hello, what is the weather like today?";
        try {
            File f = voice.synthToFile(phrase, lang, new File(ctx.getCacheDir(), "voicetest.wav"));
            byte[] wav;
            try (java.io.FileInputStream in = new java.io.FileInputStream(f)) { wav = HttpServer.readAll(in); }
            Llm.Result r = llm().transcribe(wav, lang);
            log("stt", "voice test (" + lang + "): said '" + phrase + "' heard '" + r.text + "'", r.ok ? "info" : "warn");
            return obj("ok", r.ok && !r.text.isEmpty(), "lang", lang, "spoken", phrase, "heard", r.text, "error", r.error, "latency_ms", r.latencyMs);
        } catch (Exception e) {
            return obj("ok", false, "lang", lang, "spoken", phrase, "heard", "", "error", String.valueOf(e.getMessage()));
        }
    }

    // ------------------------------------------------------------------ snapshot
    JSONObject snapshot() {
        JSONObject dev = deviceSnapshot();
        if (dev.has("last_seen")) {
            try { dev.put("age_s", Math.round(System.currentTimeMillis() / 100.0 - dev.optDouble("last_seen") * 10) / 10.0); } catch (Exception ignored) { }
        }
        JSONObject server = obj("version", VERSION, "uptime_s", (System.currentTimeMillis() - started) / 1000,
            "ws_port", WS_PORT, "http_port", HTTP_PORT, "model", model(), "api_key_set", !apiKey().isEmpty(),
            "stt", speech.status(), "engine", "phone", "lang", lang(),
            "stt_mode", cloudStt() ? "cloud" : "offline");
        JSONObject m;
        synchronized (metrics) { try { m = new JSONObject(metrics.toString()); } catch (Exception e) { m = new JSONObject(); } }
        return obj("stops", stops == null ? JSONObject.NULL : stops, "ai_name", aiName(), "mic_test", obj("armed", micTest != null, "last", lastMicTest == null ? JSONObject.NULL : lastMicTest),
            "phone", phoneSnapshot(), "music", musicSnapshot(), "server", server, "device", dev, "pipeline", pipeline, "last_note", lastNote == null ? JSONObject.NULL : lastNote,
            "meetings", recorder.open(), "mic", mic, "metrics", m, "counts", obj("notes", store.noteCount(), "chat", store.chatCount()));
    }
}
