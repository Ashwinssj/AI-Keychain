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
    static final String VERSION = "2.1.0-phone";
    static final int WS_PORT = 8765, HTTP_PORT = 5000, DISCOVERY_PORT = 8766;
    private static final String TAG = "AIKC";
    private static Brain instance;

    static synchronized Brain get(Context c) {
        if (instance == null) instance = new Brain(c.getApplicationContext());
        return instance;
    }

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
    // a meeting whose keychain connection dropped: kept for a while so it can continue
    private volatile KeychainServer.Conn pendingMeeting;
    private volatile java.util.concurrent.ScheduledFuture<?> pendingTimer;
    private final java.util.concurrent.ScheduledExecutorService timers = Executors.newSingleThreadScheduledExecutor();
    private static final int RESUME_WINDOW_S = 120;
    // the Wi-Fi choice last requested from the app (null = none pending)
    private volatile String wantedWifi;
    private volatile long wantedWifiAt;
    private volatile boolean mirrorOn;

    // app clients (Server-Sent Events)
    static final class Client {
        final int id;
        final LinkedBlockingQueue<String> q = new LinkedBlockingQueue<>(400);
        volatile boolean mirror;
        Client(int id) { this.id = id; }
    }
    final Map<Integer, Client> clients = new ConcurrentHashMap<>();
    private final AtomicInteger clientIds = new AtomicInteger();

    private KeychainServer keychainServer;
    private HttpServer httpServer;
    private volatile boolean running;

    private Brain(Context ctx) {
        this.ctx = ctx;
        this.prefs = ctx.getSharedPreferences("aikc_brain", Context.MODE_PRIVATE);
        this.dataDir = new File(ctx.getFilesDir(), "data");
        this.store = new Store(dataDir);
        this.speech = new Speech(ctx);
        this.voice = new Voice(ctx, this);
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
        if (running) return;
        running = true;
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
        worker.submit(() -> {
            try {
                File f = liveFile();
                if (f.exists() && f.length() > 40) {
                    String t;
                    try (java.io.FileInputStream in = new java.io.FileInputStream(f)) { t = Llm.read(in).trim(); }
                    log("notes", "recovering an unfinished meeting (" + t.length() + " characters)", "warn");
                    meetingNotes(t, 0, "recovered", -1, false);
                }
            } catch (Exception ignored) { }
        });
        worker.submit(() -> {                      // unpack + load the speech model in the background
            if (speech.load()) log("stt", "speech model ready", "info");
            else log("stt", speech.error(), "warn");
        });
    }

    synchronized void stop() {
        running = false;
        if (keychainServer != null) keychainServer.stop();
        if (httpServer != null) httpServer.stop();
    }

    boolean isRunning() { return running; }

    String apiKey() { return prefs.getString("api_key", ""); }
    String model() { return prefs.getString("model", Llm.DEFAULT_MODEL); }
    String sttModel() { return prefs.getString("stt_model", Llm.DEFAULT_STT_MODEL); }
    /** auto | en | hi | mr */
    String lang() { return prefs.getString("lang", "auto"); }
    boolean cloudStt() { return !"offline".equals(prefs.getString("stt", "cloud")); }
    String geminiKey() { return prefs.getString("gemini_key", ""); }
    String speechEngine() { return geminiKey().isEmpty() ? "NVIDIA " + sttModel().replaceAll(".*/", "") : "Google gemini-flash-latest"; }
    Llm llm() {
        Llm l = new Llm(apiKey(), model(), sttModel());
        l.geminiKey = geminiKey();
        return l;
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
        for (Client c : clients.values()) c.q.offer(s);
    }

    private void emitMirror(String s) {
        for (Client c : clients.values()) if (c.mirror) c.q.offer(s);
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

    void onDeviceConnected(KeychainServer.Conn c) {
        KeychainServer.Conn old = device;
        device = c;
        if (old != null && old != c) { log("keychain", "new connection replaces the previous one", "warn"); old.close(); }
        setDeviceInfo(obj("connected", true, "ip", c.peer, "server_ip", c.local, "connected_at", System.currentTimeMillis() / 1000.0));
        log("keychain", "connected from " + c.peer, "info");
        c.sendText("WELCOME " + obj("server", VERSION, "time", System.currentTimeMillis() / 1000));
        c.sendText("LANG:" + langTag());
        updateMirror();
    }

    void onDeviceClosed(KeychainServer.Conn c) {
        if (c.recording && "note".equals(c.mode)) {
            c.recording = false;
            cutSegment(c);
            pendingMeeting = c;
            final int j = job.get();
            log("notes", "keychain dropped during a meeting - waiting " + RESUME_WINDOW_S + " s for it to come back", "warn");
            pendingTimer = timers.schedule(() -> {
                if (pendingMeeting != c) return;
                pendingMeeting = null;
                log("notes", "keychain did not return - writing notes from what was recorded", "warn");
                sttQueue.submit(() -> finishUtterance(c, new byte[0], "note", j));
            }, RESUME_WINDOW_S, java.util.concurrent.TimeUnit.SECONDS);
        }
        if (device == c) {
            device = null;
            setDeviceInfo(obj("connected", false, "disconnected_at", System.currentTimeMillis() / 1000.0));
            log("keychain", "disconnected", "warn");
        }
    }

    /** Per-connection recording state lives on the connection. */
    void onDeviceBinary(KeychainServer.Conn c, byte[] data) {
        if (data.length == 0) return;
        int kind = data[0] & 0xff;
        if (kind == 0x01) {
            if (c.recording && c.audio.size() < 16000 * 2 * 90) {
                c.audio.write(data, 1, data.length - 1);
                segmentFeed(c, data, 1, data.length - 1);
            }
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
            if (text.startsWith("STAT ")) { setDeviceInfo(new JSONObject(text.substring(5))); return; }
            if (text.equals("PING")) { c.sendText("PONG"); return; }
            if (text.startsWith("EVT ")) { log("keychain", text.substring(4), "info"); return; }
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
                setDeviceInfo(new JSONObject(text.substring(6)));
            } else if (text.startsWith("REC:START")) {
                c.mode = text.endsWith("CHAT") ? "chat" : "note";
                c.audio.reset();
                c.seg.reset();
                c.segMs = c.segSpeechMs = c.segSilenceMs = c.segCount = c.totalSpeechMs = c.segFrames = 0;
                c.audioMs = 0;
                c.lastPiece = "";
                c.noise = 400;
                c.histPos = c.histN = 0;
                c.floorDb = 40;
                clearLiveFile();
                synchronized (c.live) { c.live.setLength(0); }
                c.segError = null;
                c.recording = true;
                job.incrementAndGet();
                setStage("listening", c.mode, null, null, null);
            } else if (text.startsWith("REC:CONTINUE")) {
                KeychainServer.Conn old = pendingMeeting;
                if (old != null) {
                    pendingMeeting = null;
                    if (pendingTimer != null) pendingTimer.cancel(false);
                    c.adopt(old);
                    c.seg.reset();
                    c.segMs = c.segSpeechMs = c.segSilenceMs = c.segFrames = 0;
                    log("notes", "meeting continues after reconnect (" + c.audioMs / 1000 + " s so far)", "info");
                    setStage("listening", "note", null, null, null);
                    String all;
                    synchronized (c.live) { all = c.live.toString(); }
                    if (!all.isEmpty()) c.sendText("PARTIAL:" + Text.oledSafe(Text.hasDevanagari(all) ? Text.romanize(all) : all, 190));
                } else {
                    onDeviceText(c, "REC:START:NOTE");       // nothing to continue: start fresh
                }
            } else if (text.equals("REC:PAUSE") || text.equals("REC:RESUME")) {
                if (text.endsWith("PAUSE")) cutSegment(c);       // words so far appear right away
                setStage(text.endsWith("PAUSE") ? "paused" : "listening", c.mode, null, null, null);
            } else if (text.equals("REC:END")) {
                c.recording = false;
                cutSegment(c);
                final byte[] pcm = c.audio.toByteArray();
                c.audio.reset();
                final int j = job.get();
                final String mode = c.mode;
                setStage("transcribing", mode, null, null, null);
                deviceSend("STAGE:transcribing");
                sttQueue.submit(() -> finishUtterance(c, pcm, mode, j));   // runs after the pieces
            } else if (text.equals("REC:CANCEL") || text.equals("CANCEL")) {
                c.recording = false;
                c.audio.reset();
                job.incrementAndGet();
                setStage("idle", null, null, null, null);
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
            pipeline = p;
            emit(obj("t", "pipeline", "pipeline", p));
        } catch (Exception ignored) { }
    }

    boolean isCurrent(int j) { return j == job.get(); }

    // ------------------------------------------------------------------ piece-by-piece speech
    /** Energy-based pause detection on the live audio; each phrase is transcribed as soon as it ends. */
    private void segmentFeed(KeychainServer.Conn c, byte[] data, int off, int len) {
        c.seg.write(data, off, len);
        int n = len / 2;
        if (n == 0) return;
        double acc = 0;
        for (int i = 0; i < n; i++) {
            int v = (short) ((data[off + 2 * i] & 0xff) | (data[off + 2 * i + 1] << 8));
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
        boolean speech = db > Math.max(c.floorDb + 9, 41.6f);         // 9 dB above the room, and not near-silence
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
        if (speechMs < 250 || swing < 16) return;        // nothing that looks like speech: never sent
        final boolean borderline = swing < 22;           // maybe faint speech: ask the model before trusting it
        final int j = job.get(), idx = ++c.segCount;
        final String lang = lang();
        sttQueue.submit(() -> {
            if (j != job.get()) return;                                      // cancelled / new recording
            String prior;
            synchronized (c.live) { prior = c.live.toString(); }
            String t = transcribePiece(piece, lang, prior, c, borderline);
            if (j != job.get() || t.isEmpty()) return;
            String all;
            synchronized (c.live) {
                if (c.live.length() > 0) c.live.append(' ');
                c.live.append(t);
                all = c.live.toString();
            }
            appendLiveFile(t);
            log("stt", String.format(java.util.Locale.US, "piece %d (%.1fs, swing %.0f dB): '%s'", idx, pieceMs / 1000.0, swing, t), "info");
            String tail = all.length() > 400 ? all.substring(all.length() - 400) : all;
            deviceSend("PARTIAL:" + Text.oledSafe(Text.hasDevanagari(tail) ? Text.romanize(tail) : tail, 190));
            setLiveHeard(all);
        });
    }

    /** Cloud speech for every language, offline Vosk as the English fallback. */
    private String transcribePiece(byte[] raw, String lang, String prior, KeychainServer.Conn c, boolean borderline) {
        JSONObject[] st = new JSONObject[1];
        byte[] clean = Speech.condition(raw, st);
        if (st[0].optBoolean("silent")) return "";
        if (cloudStt() && !apiKey().isEmpty()) {
            try {
                byte[] wav = Speech.wavBytes(clean);
                if (borderline) {
                    String verdict = llm().clarity(wav);
                    if (!"CLEAR".equals(verdict)) {
                        log("stt", "skipped an unclear piece (" + verdict.toLowerCase(java.util.Locale.US) + " speech)", "info");
                        return "";
                    }
                }
                Llm.Result r = llm().transcribe(wav, lang, prior);
                if (r.ok) {
                    String t = r.text;
                    if (Text.isPromptEcho(t) || Text.isStockInvention(t, borderline) || t.equalsIgnoreCase(c.lastPiece)) {
                        log("stt", "dropped a suspicious piece: '" + t + "'", "info");
                        return "";
                    }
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

    // the transcript of a recording in progress is also kept on disk, so a crash can't lose a meeting
    private File liveFile() { return new File(dataDir, "meeting_live.txt"); }
    private void clearLiveFile() { liveFile().delete(); }
    private void appendLiveFile(String t) {
        try (java.io.FileWriter w = new java.io.FileWriter(liveFile(), true)) { w.write(t + " "); } catch (Exception ignored) { }
    }

    private synchronized void setLiveHeard(String text) {
        try {
            JSONObject p = new JSONObject(pipeline.toString()).put("heard", text);
            pipeline = p;
            emit(obj("t", "pipeline", "pipeline", p));
        } catch (Exception ignored) { }
    }

    /** Runs on sttQueue after every piece of this recording has been transcribed. */
    private void finishUtterance(KeychainServer.Conn c, byte[] pcm, String mode, int j) {
        bump("utterances", 1);
        JSONObject[] stOut = new JSONObject[1];
        byte[] clean = Speech.condition(pcm, stOut);
        JSONObject st = stOut[0];
        if (pcm.length > 0) {
            speech.lastStats = st;
            try {
                if (clean.length > 0) Speech.writeWav(new File(dataDir, "last_utterance.wav"), clean);
                mic.put("last", st);
            } catch (Exception ignored) { }
            emit(obj("t", "mic", "mic", mic));
        }
        if (!isCurrent(j)) return;
        String text;
        synchronized (c.live) { text = c.live.toString().trim(); }
        double seconds = c.audioMs / 1000.0;
        log("stt", String.format(java.util.Locale.US, "%d pieces, %.0f s recorded -> %d characters", c.segCount, seconds, text.length()), "info");
        if (text.isEmpty()) {
            String why = seconds < Speech.MIN_SECONDS ? "Too short. Hold the button while you speak."
                : c.segError != null ? c.segError
                : c.totalSpeechMs < 300 ? "I only heard background noise. Speak closer to the mic."
                : "I couldn't make out the words. Speak closer to the mic.";
            fail(why, j, c.segError != null && c.segError.contains("internet") ? "Needs internet"
                : seconds < Speech.MIN_SECONDS ? "Too short" : "Couldn't hear - speak closer");
            clearLiveFile();
            return;
        }
        final String transcript = text;
        if ("chat".equals(mode)) {
            deviceSend("HEARD:" + Text.oledSafe(Text.hasDevanagari(text) ? Text.romanize(text) : text, 200));
            worker.submit(() -> answer(transcript, "chat", "keychain", j, true, false));
        } else {
            worker.submit(() -> meetingNotes(transcript, (int) seconds, "keychain", j, true));
        }
    }

    /** Turn a transcript into saved meeting notes. j = -1 when it didn't come from the keychain. */
    Llm.Result meetingNotes(String transcript, int durationS, String source, int j, boolean toDevice) {
        setStage("thinking", "note", transcript, null, null);
        if (toDevice) deviceSend("STAGE:notes");
        String lang = lang();
        Llm.Result res;
        try {
            String input = transcript;
            if (input.length() > 24000) {                       // very long meeting: condense in parts first
                StringBuilder parts = new StringBuilder();
                for (int i = 0; i < input.length(); i += 12000) {
                    Llm.Result part = llm().condense(input.substring(i, Math.min(input.length(), i + 12000)));
                    parts.append(part.ok ? part.text : input.substring(i, Math.min(input.length(), i + 3000))).append("\n");
                }
                input = parts.toString();
            }
            res = llm().meetingNotes(input, lang);
        } catch (Exception e) {
            res = new Llm.Result("", false, "AI request failed: " + e.getMessage(), 0);
        }
        synchronized (metrics) { try { metrics.put("llm_ms", res.latencyMs); } catch (Exception ignored) { } }

        JSONObject note = new JSONObject();
        try {
            JSONObject parsed = null;
            if (res.ok) {
                int a = res.text.indexOf('{'), b = res.text.lastIndexOf('}');
                if (a >= 0 && b > a) { try { parsed = new JSONObject(res.text.substring(a, b + 1)); } catch (Exception ignored) { } }
            }
            String first = transcript.length() > 60 ? transcript.substring(0, 60) + "…" : transcript;
            note.put("title", parsed != null ? parsed.optString("title", first) : first)
                .put("summary", parsed != null ? parsed.optString("summary") : (res.ok ? res.text : "Notes could not be written (" + res.error + "). The transcript is saved below."))
                .put("key_points", parsed != null && parsed.optJSONArray("key_points") != null ? parsed.optJSONArray("key_points") : new JSONArray())
                .put("decisions", parsed != null && parsed.optJSONArray("decisions") != null ? parsed.optJSONArray("decisions") : new JSONArray())
                .put("action_items", parsed != null && parsed.optJSONArray("action_items") != null ? parsed.optJSONArray("action_items") : new JSONArray())
                .put("lang", parsed != null ? parsed.optString("language", "en") : "en")
                .put("transcript", transcript).put("duration_s", durationS).put("source", source);
            String oled = parsed != null ? parsed.optString("oled") : "";
            if (oled.isEmpty()) { String sm = note.optString("summary"); oled = Text.hasDevanagari(sm) ? Text.romanize(sm) : sm; }

            store.addMeeting(note);                              // always saved, even if the AI call failed
            clearLiveFile();
            lastNote = note.put("saved", true);
            log("notes", "meeting notes saved: '" + note.optString("title") + "' (" + durationS + " s, "
                + transcript.length() + " chars, AI " + res.latencyMs + " ms)", res.ok ? "info" : "warn");
            emit(obj("t", "notes_updated"));
            emit(obj("t", "last_note", "note", lastNote));
            setStage("reply", null, null, note.optString("title") + "\n\n" + note.optString("summary"), "");
            if (toDevice && isCurrent(j)) {
                String rl = note.optString("lang", "en");
                deviceSend("LANG:" + rl);
                deviceSend("REPLY:NOTE:" + Text.oledSafe(note.optString("title").toUpperCase(java.util.Locale.US).replaceAll("[^\\x20-\\x7e]", "").trim()
                    + "\n" + oled));
                deviceSend("SAVED");
            }
            return new Llm.Result(note.optString("summary"), true, "", res.latencyMs);
        } catch (Exception e) {
            fail("Could not save the notes: " + e.getMessage(), toDevice ? j : -1, "Could not save notes");
            return new Llm.Result("", false, String.valueOf(e.getMessage()), res.latencyMs);
        }
    }

    /** Ask the AI in note or chat mode; j = -1 for questions typed in the app. */
    Llm.Result answer(String question, String mode, String source, int j, boolean toDevice, boolean push) {
        if (!"chat".equals(mode)) return meetingNotes(question, 0, source, j, toDevice);
        String lang = lang();
        setStage("thinking", mode, question, null, null);
        if (toDevice) deviceSend("STAGE:thinking");
        Llm.Result res;
        try {
            if (mode.equals("chat")) {
                List<JSONObject> history = store.chatContext();
                store.chatAdd("user", question, source);
                emit(obj("t", "chat_updated"));
                res = llm().chat(history, question, lang);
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
        String[] parts = Text.parseReply(res.text, lang);
        String reply = parts[0].isEmpty() ? res.text : parts[0], roman = parts[1], replyLang = parts[2];
        res = new Llm.Result(reply, true, "", res.latencyMs);
        try {
            if (mode.equals("chat")) {
                store.chatAdd("assistant", res.text, "ai");
                emit(obj("t", "chat_updated"));
            } else {
                lastNote = obj("question", question, "answer", res.text, "saved", false, "source", source,
                    "ts", System.currentTimeMillis() / 1000.0);
                emit(obj("t", "last_note", "note", lastNote));
            }
        } catch (Exception e) {
            log("store", "could not save: " + e.getMessage(), "warn");
        }
        setStage("reply", null, null, res.text, "");
        String oled = Text.oledSafe(roman.isEmpty() ? reply : roman);
        boolean shown = false;
        if (toDevice && isCurrent(j)) { deviceSend("LANG:" + replyLang); deviceSend("REPLY:" + mode.toUpperCase() + ":" + oled); shown = true; }
        else if (push) { deviceSend("LANG:" + replyLang); deviceSend("PUSH:" + mode.toUpperCase() + ":" + oled); shown = true; }
        return res;
    }

    private void fail(String message, int j, String shortMsg) {
        setStage("error", null, null, null, message);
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
                if (!(b.equals("D6") || b.equals("D7") || b.equals("D10"))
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
                    final boolean toDev = device != null;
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
        return obj("server", server, "device", dev, "pipeline", pipeline, "last_note", lastNote == null ? JSONObject.NULL : lastNote,
            "mic", mic, "metrics", m, "counts", obj("notes", store.notesRaw().length(), "chat", store.chatCount()));
    }
}
