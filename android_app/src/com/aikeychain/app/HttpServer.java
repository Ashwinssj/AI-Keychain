package com.aikeychain.app;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.TimeUnit;

/** Minimal HTTP/1.1 server: the mobile-app UI (from assets) + the same REST/SSE API as the laptop server. */
final class HttpServer {
    private final Brain brain;
    private ServerSocket server;
    private volatile boolean running;

    HttpServer(Brain brain) { this.brain = brain; }

    /** A page may run app.js and the one handler that is written in it, and talk to this server only: a text that got into it is never a program. */
    private static String rules(byte[] page) {
        String script = "script-src 'self'";
        java.util.regex.Matcher m = java.util.regex.Pattern.compile(" onerror=\"([^\"]*)\"").matcher(new String(page, StandardCharsets.UTF_8));
        try {
            while (m.find()) script += " 'unsafe-hashes' 'sha256-" + android.util.Base64.encodeToString(java.security.MessageDigest.getInstance("SHA-256")
                .digest(m.group(1).getBytes(StandardCharsets.UTF_8)), android.util.Base64.NO_WRAP) + "'";
        } catch (java.security.GeneralSecurityException ignored) { }
        return "Content-Security-Policy: default-src 'self'; " + script
            + "; style-src 'self' 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; form-action 'self'\r\n";
    }

    void start() throws IOException {
        running = true;
        server = new ServerSocket();
        server.setReuseAddress(true);
        server.bind(new InetSocketAddress(Brain.HTTP_PORT));
        new Thread(() -> {
            while (running) {
                try {
                    Socket s = server.accept();
                    new Thread(() -> serve(s), "http-conn").start();
                } catch (IOException e) {
                    if (!running) return;
                }
            }
        }, "http-accept").start();
    }

    void stop() {
        running = false;
        try { server.close(); } catch (Exception ignored) { }
    }

    // ------------------------------------------------------------------ plumbing
    static final class Req {
        String method, path, query = "";
        final Map<String, String> headers = new HashMap<>();
        byte[] body = new byte[0];
        String remote;
        boolean local;                             // from this phone itself (or through the USB cable)

        JSONObject json() {
            try { return new JSONObject(new String(body, StandardCharsets.UTF_8)); } catch (Exception e) { return new JSONObject(); }
        }
    }

    static final class Res {
        int code = 200;
        String type = "application/json";
        byte[] body = new byte[0];
        File file;                                 // sent instead of the body, without loading it into memory
        String extraHeaders = "";
        static Res json(int code, Object o) {
            Res r = new Res();
            r.code = code;
            r.body = String.valueOf(o).getBytes(StandardCharsets.UTF_8);
            return r;
        }
        static Res bytes(String type, byte[] b) { Res r = new Res(); r.type = type; r.body = b; return r; }
    }

    private static String readLine(InputStream in) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        int c;
        while ((c = in.read()) != -1 && c != '\n') {
            if (c != '\r') b.write(c);
            if (b.size() > 16384) throw new IOException("line too long");
        }
        if (c == -1 && b.size() == 0) throw new EOFException();
        return b.toString("UTF-8");
    }

    private void serve(Socket s) {
        try {
            s.setSoTimeout(30000);
            InputStream in = new BufferedInputStream(s.getInputStream());
            OutputStream out = s.getOutputStream();
            Req r = new Req();
            r.remote = s.getInetAddress().getHostAddress();
            r.local = s.getInetAddress().isLoopbackAddress();
            String[] first = readLine(in).split(" ");
            if (first.length < 2) { s.close(); return; }
            r.method = first[0];
            String target = first[1];
            int q = target.indexOf('?');
            r.path = q >= 0 ? target.substring(0, q) : target;
            if (q >= 0) r.query = target.substring(q + 1);
            for (String line; !(line = readLine(in)).isEmpty(); ) {
                int colon = line.indexOf(':');
                if (colon > 0) r.headers.put(line.substring(0, colon).trim().toLowerCase(Locale.US), line.substring(colon + 1).trim());
            }
            int len = Integer.parseInt(r.headers.getOrDefault("content-length", "0"));
            if (len > 0 && len < 5_000_000) {
                r.body = new byte[len];
                int off = 0;
                while (off < len) { int n = in.read(r.body, off, len - off); if (n < 0) break; off += n; }
            }
            if (r.method.equals("GET") && r.path.equals("/api/live")) { live(s, out, r); return; }
            Res res;
            try {
                res = route(r);
            } catch (Exception e) {
                res = Res.json(500, Brain.obj("ok", false, "error", String.valueOf(e.getMessage())));
            }
            String cache = r.path.startsWith("/api/") || r.path.equals("/") || r.path.equals("/sw.js") ? "no-store" : "no-cache";
            String head = "HTTP/1.1 " + res.code + " " + (res.code < 300 ? "OK" : res.code == 404 ? "Not Found" : "Error") + "\r\n"
                + "Content-Type: " + res.type + "\r\nContent-Length: " + (res.file != null ? res.file.length() : res.body.length) + "\r\n"
                + "Cache-Control: " + cache + "\r\n" + (res.type.startsWith("text/html") ? rules(res.body) : "") + res.extraHeaders + "Connection: close\r\n\r\n";
            out.write(head.getBytes(StandardCharsets.US_ASCII));
            if (res.file != null && !r.method.equals("HEAD")) {
                byte[] buf = new byte[65536];
                try (FileInputStream f = new FileInputStream(res.file)) { for (int n; (n = f.read(buf)) > 0; ) out.write(buf, 0, n); }
            } else if (!r.method.equals("HEAD")) out.write(res.body);
            out.flush();
        } catch (Exception ignored) {
        } finally {
            try { s.close(); } catch (Exception ignored) { }
        }
    }

    /** Server-Sent Events: the app's live channel. */
    private void live(Socket s, OutputStream out, Req r) throws Exception {
        s.setSoTimeout(0);
        Brain.Client c = brain.register();
        brain.log("app", "mobile app connected (" + r.remote + ")", "info");
        try {
            out.write(("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n"
                + "X-Accel-Buffering: no\r\nConnection: keep-alive\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
            JSONObject hello = brain.snapshot().put("t", "hello").put("cid", c.id).put("events", brain.recentEvents(150));
            out.write(("data: " + hello + "\n\n").getBytes(StandardCharsets.UTF_8));
            out.flush();
            while (running && !c.behind) {                                // behind: it connects again and gets the whole picture
                String m = c.q.poll(12, TimeUnit.SECONDS);
                out.write((m == null ? ": keep-alive\n\n" : "data: " + m + "\n\n").getBytes(StandardCharsets.UTF_8));
                out.flush();
            }
        } catch (Exception ignored) {
        } finally {
            brain.unregister(c);
            brain.log("app", "mobile app disconnected (" + r.remote + ")", "info");
        }
    }

    // ------------------------------------------------------------------ routes
    private Res route(Req r) throws Exception {
        String p = r.path, m = r.method;
        boolean get = m.equals("GET") || m.equals("HEAD"), post = m.equals("POST");

        if (get && p.equals("/")) return asset("web/index.html");
        if (get && p.equals("/sw.js")) return asset("web/static/sw.js");
        if (get && p.equals("/manifest.webmanifest")) return asset("web/static/manifest.webmanifest");
        if (get && p.startsWith("/static/") && !p.contains("..")) return asset("web" + p);

        switch (p) {
            case "/api/cmd": {
                JSONObject body = r.json();
                Brain.Client c = brain.clients.get(body.optInt("cid"));
                JSONObject reply = brain.appCommand(body, c);
                return Res.json(200, reply == null ? Brain.obj("ok", true) : reply);
            }
            case "/api/music": return Res.json(200, brain.musicSnapshot());
            case "/api/phone": return Res.json(200, brain.phoneSnapshot());
            case "/api/claude":                          // what Claude answered on the laptop: only for the page in this app
                if (!r.local || !(" " + r.headers.get("cookie") + ";").contains(" own=" + brain.pageSecret + ";"))
                    return Res.json(403, Brain.obj("ok", false, "error", "Only in the app"));
                return Res.bytes("application/json", brain.claude.page(r.query.equals("look")).getBytes(StandardCharsets.UTF_8));
            case "/api/music/art.jpg": {
                byte[] a = brain.artJpeg();
                if (a == null) return Res.json(404, Brain.obj("ok", false, "error", "no album art"));
                return Res.bytes("image/jpeg", a);
            }
            case "/api/status": {
                JSONObject s = brain.snapshot();
                s.getJSONObject("server").put("addresses", new JSONArray(Brain.addresses()));
                return Res.json(200, s);
            }
            case "/api/events": return Res.json(200, brain.recentEvents(400));
            case "/api/diag": return Res.json(200, diag());
            case "/api/diag/llm": {
                Llm.Result res = brain.llm().ping();
                return Res.json(200, Brain.obj("ok", res.ok, "latency_ms", res.latencyMs, "reply", res.text, "error", res.error, "model", brain.model()));
            }
            case "/api/diag/replay": {              // body: 16 kHz mono 16-bit WAV -> same path as keychain audio
                byte[] b = r.body;
                int data = 44;
                for (int i = 12; i + 8 < Math.min(b.length, 4096); i++) {
                    if (b[i] == 'd' && b[i + 1] == 'a' && b[i + 2] == 't' && b[i + 3] == 'a') { data = i + 8; break; }
                }
                if (b.length <= data) return Res.json(400, Brain.obj("ok", false, "error", "send a WAV file"));
                brain.replay(java.util.Arrays.copyOfRange(b, data, b.length), r.query.contains("mode=chat") ? "chat" : "note");
                return Res.json(200, Brain.obj("ok", true, "seconds", (b.length - data) / 32000.0));
            }
            case "/api/diag/voice.wav": {           // a sentence spoken by the Google voice, as audio
                String lang = r.query.replaceAll(".*lang=([a-z]+).*", "$1");
                String phrase = "hi".equals(lang) ? "नमस्ते, आज मौसम कैसा है?"
                    : "mr".equals(lang) ? "नमस्कार, आज हवामान कसे आहे?" : "Hello, what is the weather like today?";
                java.util.regex.Matcher tm = java.util.regex.Pattern.compile("(?:^|&)text=([^&]+)").matcher(r.query);
                if (tm.find()) phrase = java.net.URLDecoder.decode(tm.group(1), "UTF-8");
                File f = brain.voice.synthToFile(phrase, lang, new File(brain.ctx.getCacheDir(), "voicetest.wav"));
                try (FileInputStream in = new FileInputStream(f)) { return Res.bytes("audio/wav", readAll(in)); }
            }
            case "/api/diag/voice": {
                String lang = r.json().optString("lang", "hi");
                return Res.json(200, brain.voiceTest(lang));
            }
            case "/api/diag/stt": {
                boolean ok = brain.speech.load();
                return Res.json(200, brain.speech.status().put("ok", ok));
            }
            case "/api/audio/raw.wav": {             // last recording exactly as it arrived (for measuring)
                File f = new File(brain.dataDir, "last_raw.wav");
                if (!f.exists()) return Res.json(404, Brain.obj("ok", false, "error", "No recording yet"));
                try (FileInputStream in = new FileInputStream(f)) { return Res.bytes("audio/wav", readAll(in)); }
            }
            case "/api/audio/last.wav": {
                byte[] wav = brain.lastSound(r.local);
                return wav == null ? Res.json(404, Brain.obj("ok", false, "error", "No recording yet")) : Res.bytes("audio/wav", wav);
            }
            case "/api/notes":
                return Res.json(200, Brain.obj("notes", notes(), "meetings", brain.recorder.open(),
                    "last_note", brain.lastNote() == null ? JSONObject.NULL : brain.lastNote()));
            case "/api/meetings": {
                JSONArray a = new JSONArray();
                for (Meeting x : brain.recorder.meetings.all()) a.put(brain.recorder.describe(x));
                return Res.json(200, a);
            }
            case "/api/notes/save-last": {
                String why = brain.saveLastNote();
                return Res.json(why == null ? 200 : 409, Brain.obj("ok", why == null, "message", why == null ? "Saved" : why));
            }
            case "/api/notes/clear":
                brain.store.clearNotes();
                brain.recorder.meetings.removeAllWithNotes();
                brain.log("notes", "all notes cleared from the app", "info");
                brain.emit(Brain.obj("t", "notes_updated"));
                return Res.json(200, Brain.obj("ok", true));
            case "/api/notes/export": {
                Res res = Res.bytes("text/plain; charset=utf-8", brain.store.exportText().getBytes(StandardCharsets.UTF_8));
                res.extraHeaders = "Content-Disposition: attachment; filename=keychain_notes.txt\r\n";
                return res;
            }
            case "/api/import": {                       // bring notes/chat over from the laptop server
                JSONObject b = r.json();
                int added = b.has("notes") ? brain.store.importNotes(b.getJSONArray("notes")) : 0;
                if (b.has("chat")) brain.store.importChat(b.getJSONObject("chat"));
                brain.log("notes", "imported " + added + " notes", "info");
                brain.emit(Brain.obj("t", "notes_updated"));
                brain.emit(Brain.obj("t", "chat_updated"));
                return Res.json(200, Brain.obj("ok", true, "notes_added", added));
            }
            case "/api/ask": {
                JSONObject b = r.json();
                String text = b.optString("text").trim();
                if (text.isEmpty()) return Res.json(400, Brain.obj("ok", false, "error", "Empty question"));
                String mode = "chat".equals(b.optString("mode")) ? "chat" : "note";
                boolean push = b.optBoolean("push") && brain.device != null;
                int most = mode.equals("note") ? Recorder.LONG_TRANSCRIPT : 600;
                if (text.length() > most && mode.equals("note")) return Res.json(400, Brain.obj("ok", false, "error",
                    "This text is too long (" + text.length() + " characters). Please paste it in parts of up to " + most + " characters."));
                Llm.Result res = brain.answer(text.substring(0, Math.min(most, text.length())), mode, "app", -1, false, push);
                return Res.json(200, Brain.obj("ok", res.ok, "reply", res.text, "error", res.error, "latency_ms", res.latencyMs,
                    "last_note", brain.lastNote() == null ? JSONObject.NULL : brain.lastNote()));
            }
            case "/api/chat": {
                if (get) return Res.json(200, brain.store.chatAll());
                JSONObject b = r.json();
                String text = b.optString("message", b.optString("text")).trim();
                if (text.isEmpty()) return Res.json(400, Brain.obj("ok", false, "error", "Empty message"));
                boolean push = b.optBoolean("push", true) && brain.device != null;
                Llm.Result res = brain.answer(text.substring(0, Math.min(600, text.length())), "chat", "app", -1, false, push);
                return Res.json(200, Brain.obj("ok", res.ok, "reply", res.text, "error", res.error, "latency_ms", res.latencyMs));
            }
            case "/api/chat/reset": {
                int t = brain.newChatTopic();
                brain.deviceSend("CHAT_RESET");
                return Res.json(200, Brain.obj("ok", true, "topic", t));
            }
            case "/api/chat/clear":
                brain.store.clearChat();
                brain.log("chat", "chat history cleared from the app", "info");
                brain.emit(Brain.obj("t", "chat_updated"));
                return Res.json(200, Brain.obj("ok", true));
            case "/api/settings": {
                if (post) {
                    JSONObject b = r.json();
                    android.content.SharedPreferences.Editor e = brain.prefs.edit();
                    boolean any = false;
                    if (!b.optString("api_key").trim().isEmpty()) { e.putString("api_key", b.optString("api_key").trim()); any = true; }
                    if (!b.optString("model").trim().isEmpty()) { e.putString("model", b.optString("model").trim()); any = true; }
                    String google = b.optString("gemini_key").trim(), before = brain.geminiKey();
                    if (!google.isEmpty()) {
                        String wrong = Llm.checkGeminiKey(google);
                        if (wrong != null) return Res.json(400, Brain.obj("ok", false, "error", wrong));
                        e.putString("gemini_key", google);
                        any = true;
                    }
                    if (b.optBoolean("gemini_off")) { e.remove("gemini_key"); any = true; }
                    String lang = b.optString("language");
                    if (java.util.Arrays.asList("auto", "en", "hi", "mr").contains(lang)) { e.putString("lang", lang); any = true; }
                    if (b.optString("stt").equals("cloud") || b.optString("stt").equals("offline")) { e.putString("stt", b.optString("stt")); any = true; }
                    if (!b.optString("ai_name").trim().isEmpty() && !b.optString("ai_name").trim().equals(brain.aiName())) {
                        if (brain.setAiName(b.optString("ai_name")) == null) return Res.json(400, Brain.obj("ok", false, "error", "Use letters or numbers for the name"));
                        any = true;
                    }
                    if (b.optBoolean("stops_done")) { PhoneStops.done(e); brain.stops = null; any = true; }
                    if (b.optBoolean("stops_locked")) { PhoneStops.locked(e); brain.stops = null; any = true; }
                    if (!any) return Res.json(400, Brain.obj("ok", false, "error", "Nothing to update"));
                    e.commit();
                    if (!google.isEmpty() && !google.equals(before)) Llm.geminiNewKey();
                    brain.recorder.googleRetry();                       // waiting recordings may work now
                    if (!lang.isEmpty()) brain.deviceSend("LANG:" + brain.langTag());
                    brain.log("settings", "updated: language " + brain.lang() 
                        + ", speech " + (brain.cloudStt() ? "cloud" : "offline"), "info");
                }
                return Res.json(200, Brain.obj("ai_name", brain.aiName(), "model", brain.model(), "api_key", brain.maskedKey(), "api_key_set", !brain.apiKey().isEmpty(),
                    "vosk_model_dir", brain.speech.modelPath(), "data_dir", brain.dataDir.getAbsolutePath(),
                    "addresses", new JSONArray(Brain.addresses()), "ws_port", Brain.WS_PORT, "http_port", Brain.HTTP_PORT, "engine", "phone",
                    "language", brain.lang(), "languages", new JSONArray(java.util.Arrays.asList("auto", "en", "hi", "mr")),
                    "stt", brain.cloudStt() ? "cloud" : "offline", "stt_model", brain.sttModel(),
                    "gemini_key_set", !brain.geminiKey().isEmpty(),
                    "gemini_key", brain.geminiKey().length() > 12 ? brain.geminiKey().substring(0, 6) + "…" + brain.geminiKey().substring(brain.geminiKey().length() - 4) : "",
                    "speech_engine", brain.speechEngine(), "gemini_problem", brain.geminiKey().isEmpty() ? "" : Llm.geminiProblem()));
            }
            default:
                break;
        }
        if (m.equals("DELETE") && p.startsWith("/api/notes/")) {
            JSONObject gone = brain.store.deleteNote(p.substring("/api/notes/".length()));
            if (gone != null) brain.recorder.meetings.remove(gone.optString("recording"));       // the recording goes with it
            brain.emit(Brain.obj("t", "notes_updated"));
            return Res.json(gone != null ? 200 : 404, Brain.obj("ok", gone != null));
        }
        if (p.startsWith("/api/meetings/")) {
            String[] part = p.substring("/api/meetings/".length()).split("/");
            Meeting x = brain.recorder.meetings.find(part[0]);
            if (x == null) return Res.json(404, Brain.obj("ok", false, "error", "The recording is no longer on this phone"));
            if (part.length == 1 && get) return Res.json(200, brain.recorder.details(x));
            if (part.length == 1 && m.equals("DELETE")) return Res.json(200, Brain.obj("ok", brain.recorder.meetings.remove(part[0])));
            if (part.length == 2 && part[1].equals("again") && post) {
                String lang = r.json().optString("lang", brain.lang());
                String why = brain.recorder.meetings.again(part[0], java.util.Arrays.asList("auto", "en", "hi", "mr").contains(lang) ? lang : "auto");
                return Res.json(why == null ? 200 : 409, Brain.obj("ok", why == null, "error", why == null ? "" : why));
            }
            if (part.length == 2 && part[1].equals("audio.wav") && get) {
                // for measuring over the USB cable only: other devices on the Wi-Fi never get the recording itself
                if (!r.local) return Res.json(403, Brain.obj("ok", false, "error", "Only on this phone"));
                Res res = Res.bytes("audio/wav", new byte[0]);
                res.file = x.wav;
                return res;
            }
        }
        return Res.json(404, Brain.obj("ok", false, "error", "not found"));
    }

    /** The notes with what can still be done with them. Notes that older versions saved as raw code are made readable. */
    private JSONArray notes() throws Exception {
        JSONArray a = brain.store.notesNewestFirst();
        for (int i = 0; i < a.length(); i++) {
            JSONObject n = a.getJSONObject(i);
            if (brain.recorder.meetings.hasAudio(n.optString("recording"))) n.put("has_recording", true);
            Notes.repair(n);
        }
        return a;
    }

    private JSONObject diag() throws Exception {
        JSONObject dev = brain.deviceSnapshot();
        boolean devOk = dev.optBoolean("connected");
        JSONArray checks = new JSONArray()
            .put(Brain.obj("id", "server", "label", "Brain running on this phone", "ok", true,
                "detail", "keychain :" + Brain.WS_PORT + " · app :" + Brain.HTTP_PORT + " · " + android.text.TextUtils.join(", ", Brain.addresses())))
            .put(Brain.obj("id", "key", "label", "NVIDIA API key", "ok", !brain.apiKey().isEmpty(),
                "detail", brain.apiKey().isEmpty() ? "not set — add it in Settings" : brain.maskedKey()))
            .put(Brain.obj("id", "stt", "label", "Speech model (Vosk, offline)", "ok", brain.speech.present() || brain.speech.loaded(),
                "detail", brain.speech.loaded() ? "loaded" : brain.speech.status().optString("state")
                    + (brain.speech.error().isEmpty() ? "" : " — " + brain.speech.error())))
            .put(Brain.obj("id", "sttmode", "label", "Speech recognition", "ok", !brain.cloudStt() || !brain.apiKey().isEmpty(),
                "detail", brain.cloudStt() ? "cloud: " + brain.speechEngine() + " (English, Hindi, Marathi; offline English fallback)"
                    : "offline Vosk (English only)"))
            .put(Brain.obj("id", "data", "label", "Data folder writable", "ok", brain.dataDir.canWrite(), "detail", brain.dataDir.getAbsolutePath()))
            .put(Brain.obj("id", "device", "label", "Keychain connected", "ok", devOk,
                "detail", devOk ? dev.optString("ip") + " · fw " + dev.optString("fw", "?") + " · " + dev.optString("rssi", "?") + " dBm" : "not connected"));
        JSONObject snap = brain.snapshot();
        return Brain.obj("checks", checks, "mic", snap.getJSONObject("mic"), "metrics", snap.getJSONObject("metrics"));
    }

    private Res asset(String path) {
        try (InputStream in = brain.ctx.getAssets().open(path)) {
            return Res.bytes(mime(path), readAll(in));
        } catch (IOException e) {
            return Res.json(404, Brain.obj("ok", false, "error", "not found"));
        }
    }

    private static String mime(String p) {
        if (p.endsWith(".html")) return "text/html; charset=utf-8";
        if (p.endsWith(".css")) return "text/css; charset=utf-8";
        if (p.endsWith(".js")) return "application/javascript; charset=utf-8";
        if (p.endsWith(".png")) return "image/png";
        if (p.endsWith(".webmanifest")) return "application/manifest+json";
        return "application/octet-stream";
    }

    static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        int n;
        while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
        return b.toByteArray();
    }
}
