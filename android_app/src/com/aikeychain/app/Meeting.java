package com.aikeychain.app;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * One recorded meeting, kept on disk: audio.wav (exactly what the keychain sent) and meeting.json (the
 * windows it was cut into and the text of each). The audio is written as it arrives and the text as soon as a
 * window is done, so a cloud error, a new question to the assistant or a restart of the app can't lose anything:
 * whatever is missing is simply transcribed later from the file.
 */
final class Meeting {
    static final int RATE = 16000, HEADER = 44;

    /** A stretch of the recording that is transcribed in one go. */
    static final class Window {
        final long from, to;            // samples
        final int speechMs;
        final float swing;
        String text = "";
        String result = "";             // "" = still to do; ok | repaired | unsure | silent | unclear | joined (its words are in the window before)
        String engine = "";
        int tries;
        int asked;                      // how often Google has answered for it, and what it heard (null = nothing to go by)
        String heard;
        boolean busy;

        Window(long from, long to, int speechMs, float swing) { this.from = from; this.to = to; this.speechMs = speechMs; this.swing = swing; }
        boolean done() { return !result.isEmpty(); }
        boolean understood() { return result.equals("ok") || result.equals("repaired") || result.equals("joined"); }
        double seconds() { return (to - from) / (double) RATE; }
    }

    final String id;
    final File dir, wav;
    private final File meta;
    private final Object saving = new Object();
    private final List<Window> windows = new ArrayList<>();
    private BufferedOutputStream out;
    private WindowCutter cutter;
    private long samples, sinceFlush;

    volatile boolean recording;         // the keychain is still sending audio (or may come back)
    volatile KeychainServer.Conn link;  // where the audio comes from; null = the link dropped, or the app was restarted
    volatile long detachedAt;           // since when
    volatile KeychainServer.Conn bench; // a test client that wants to see the answers
    volatile boolean finished;          // notes written (or nothing to write)
    boolean rescued;                    // meeting.json could not be read: only the sound is left
    boolean test;                       // a diagnostic recording: never saved as a note
    JSONObject testNote;                // ... its notes stay in here
    long startedAt;                     // wall clock, ms
    volatile long lastAudioAt;
    long pausedMs, pausedAt;            // pauses pressed by the user: total, and since when (0 = not paused)
    int receivedPct = 100;              // share of the recording that made it over the Wi-Fi link
    private long sleptBefore;           // how long the phone had slept when this began, and when its notes were written (see Awake)
    long sleptAfter;
    String lang = "auto", noteId = "", error = "";
    volatile String waiting = "";       // why it is not moving right now ("no internet"); not stored
    final List<String> condensed = new java.util.concurrent.CopyOnWriteArrayList<>();   // parts of a long transcript, ready for the notes; not stored

    private Meeting(File dir) {
        this.dir = dir;
        this.id = dir.getName();
        this.wav = new File(dir, "audio.wav");
        this.meta = new File(dir, "meeting.json");
    }

    // ------------------------------------------------------------------ create / reopen
    static Meeting create(File root, String lang, boolean test) throws IOException {
        String base = new java.text.SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new java.util.Date());
        File dir = new File(root, base);
        for (int i = 2; dir.exists(); i++) dir = new File(root, base + "-" + i);
        if (!dir.mkdirs()) throw new IOException("can't create " + dir);
        Meeting m = new Meeting(dir);
        m.lang = lang;
        m.test = test;
        m.recording = true;
        m.startedAt = m.lastAudioAt = System.currentTimeMillis();
        m.sleptBefore = Awake.slept();
        m.out = new BufferedOutputStream(new FileOutputStream(m.wav), 32768);
        m.out.write(header(0));
        m.cutter = new WindowCutter(0);
        m.save(false);
        return m;
    }

    /** A meeting found on disk. @return null if there is no recording in this folder. */
    static Meeting load(File dir) {
        Meeting m = new Meeting(dir);
        try {
            byte[] b = new byte[(int) m.meta.length()];
            try (FileInputStream in = new FileInputStream(m.meta)) {
                for (int off = 0, n; off < b.length && (n = in.read(b, off, b.length - off)) > 0; ) off += n;
            }
            JSONObject o = new JSONObject(new String(b, StandardCharsets.UTF_8));
            m.lang = o.optString("lang", "auto");
            m.recording = o.optBoolean("recording");
            m.finished = o.optBoolean("finished");
            m.test = o.optBoolean("test");
            m.startedAt = o.optLong("started_at");
            m.lastAudioAt = Math.max(o.optLong("last_audio_at"), m.wav.lastModified());
            m.receivedPct = o.optInt("received_pct", 100);
            m.sleptBefore = o.optLong("slept_before");
            m.sleptAfter = o.optLong("slept_after");
            m.pausedMs = o.optLong("paused_ms");
            m.pausedAt = o.optLong("paused_at");
            m.testNote = o.optJSONObject("test_note");
            m.noteId = o.optString("note_id");
            m.error = o.optString("error");
            m.samples = Math.max(0, (m.wav.length() - HEADER) / 2);
            JSONArray a = o.optJSONArray("windows");
            long end = 0;
            for (int i = 0; a != null && i < a.length(); i++) {
                JSONObject w = a.getJSONObject(i);
                Window x = new Window(w.getLong("from"), Math.min(w.getLong("to"), m.samples), w.optInt("speech_ms"), (float) w.optDouble("swing"));
                if (x.to <= x.from || x.from < end) continue;
                end = x.to;
                x.text = w.optString("text");
                x.result = w.optString("result");
                x.engine = w.optString("engine");
                m.windows.add(x);
            }
            return m;
        } catch (Exception e) {                                           // the phone went off while it was being written: the sound is still there
            if (m.wav.length() <= HEADER) return null;
            m = new Meeting(dir);
            m.rescued = m.recording = true;
            m.samples = (m.wav.length() - HEADER) / 2;
            m.lastAudioAt = m.wav.lastModified();
            try {
                m.startedAt = new java.text.SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).parse(m.id).getTime();
            } catch (Exception x) {
                m.startedAt = m.lastAudioAt - m.samples * 1000 / RATE;
            }
            return m;
        }
    }

    // ------------------------------------------------------------------ recording
    /** Append audio from the keychain. @return windows that are now complete. */
    synchronized List<Window> append(byte[] pcm, int off, int len) throws IOException {
        List<Window> added = new ArrayList<>();
        if (!recording) return added;                                      // closed in the meantime
        if (pausedAt > 0) pause(false);                                    // it goes on: "resume" got lost with the link
        if (out == null) added.addAll(reopen());
        len &= ~1;
        out.write(pcm, off, len);
        samples += len / 2;
        sinceFlush += len / 2;
        lastAudioAt = System.currentTimeMillis();
        if (sinceFlush >= RATE) { out.flush(); sinceFlush = 0; }          // at most one second at risk
        List<WindowCutter.Cut> cuts = new ArrayList<>();
        cutter.feed(pcm, off, len, cuts);
        added.addAll(add(cuts));
        return added;
    }

    /** Continue the file after a restart: cut whatever was recorded after the last window first. */
    private List<Window> reopen() throws IOException {
        if (wav.length() < HEADER) {                                      // killed before the first second was written
            try (FileOutputStream f = new FileOutputStream(wav)) { f.write(header(0)); }
        }
        List<Window> added = rest();
        if ((wav.length() - HEADER) % 2 != 0) try (RandomAccessFile f = new RandomAccessFile(wav, "rw")) { f.setLength(f.length() - 1); }   // half a sample
        out = new BufferedOutputStream(new FileOutputStream(wav, true), 32768);
        recording = true;
        return added;
    }

    /** The file is what counts: cut whatever it holds after the last window. */
    private List<Window> rest() throws IOException {
        samples = Math.max(0, (wav.length() - HEADER) / 2);
        while (!windows.isEmpty() && windows.get(windows.size() - 1).to > samples) windows.remove(windows.size() - 1);
        long next = windows.isEmpty() ? 0 : windows.get(windows.size() - 1).to;
        cutter = new WindowCutter(next);
        List<WindowCutter.Cut> cuts = new ArrayList<>();
        for (long at = next; at < samples; at += RATE) {
            byte[] b = read(at, Math.min(samples, at + RATE));
            cutter.feed(b, 0, b.length, cuts);
        }
        cutter.flush(cuts);
        cutter = new WindowCutter(samples);
        return add(cuts);
    }

    /** Only the sound is left of a finished recording: cut all of it into windows again. */
    synchronized void recut() throws IOException {
        recording = true;
        detachedAt = lastAudioAt;
        stop();
    }

    synchronized void pause(boolean on) {
        long now = System.currentTimeMillis();
        if (on && pausedAt == 0) pausedAt = now;
        if (!on && pausedAt > 0) { pausedMs += Math.max(0, now - pausedAt); pausedAt = 0; }
    }

    /** The user paused, or the link dropped: don't glue two sentences together. */
    synchronized List<Window> breakHere() throws IOException {
        List<WindowCutter.Cut> cuts = new ArrayList<>();
        if (cutter != null) cutter.flush(cuts);
        if (out != null) out.flush();
        return add(cuts);
    }

    /** No more audio: close the file and the last window. */
    synchronized List<Window> stop() throws IOException {
        List<Window> last = new ArrayList<>();
        if (!recording && out == null) return last;                       // it is closed already
        boolean whole = false;
        try {
            if (out == null) last.addAll(reopen());
            last.addAll(breakHere());
            whole = true;
        } catch (IOException full) {
            android.util.Log.w("AIKC", "[notes] the last second could not be written: " + full);
        }
        try { if (out != null) out.close(); } catch (IOException ignored) { }
        out = null;
        recording = false;                                                // over in any case, also when the storage is full
        if (!whole) last.addAll(rest());
        long now = System.currentTimeMillis(), wall = (pausedAt > 0 ? pausedAt : now) - startedAt - pausedMs;
        if (link == null && detachedAt > 0) wall -= Math.max(0, now - Math.max(detachedAt, pausedAt));      // it never came back
        receivedPct = wall < 3000 ? 100 : (int) Math.min(100, Math.round(100.0 * samples * 1000 / RATE / wall));
        try (RandomAccessFile f = new RandomAccessFile(wav, "rw")) { f.write(header(samples * 2)); }
        save(true);
        return last;
    }

    private List<Window> add(List<WindowCutter.Cut> cuts) throws IOException {
        List<Window> added = new ArrayList<>();
        for (WindowCutter.Cut c : cuts) {
            Window w = new Window(c.from, c.to, c.speechMs, c.swing);
            if (flat(w)) w.result = "silent";
            windows.add(w);
            added.add(w);
        }
        if (!added.isEmpty()) {
            if (out != null) { out.flush(); sinceFlush = 0; }
            save(false);
        }
        return added;
    }

    /** Nothing but steady background for the whole window: there is nothing to transcribe. */
    private static boolean flat(Window w) { return w.swing < 3; }

    /** Part of the audio, read back from the file. */
    byte[] read(long from, long to) throws IOException {
        byte[] b = new byte[(int) ((to - from) * 2)];
        try (RandomAccessFile f = new RandomAccessFile(wav, "r")) {
            f.seek(HEADER + from * 2);
            f.readFully(b);
        }
        return b;
    }

    /** Up to a minute from the middle of the meeting, for measuring the sound. */
    byte[] sample() throws IOException {
        long n = samples, len = Math.min(n, 60L * RATE), from = (n - len) / 2;
        return read(from, from + len);
    }

    // ------------------------------------------------------------------ results
    synchronized List<Window> windows() { return new ArrayList<>(windows); }
    synchronized double seconds() { return samples / (double) RATE; }
    /** How long the phone slept from the start of the recording until its notes were written. Should be next to nothing. -1 = not known. */
    long sleptSeconds() { return sleptBefore == 0 ? -1 : Math.max(0, (finished ? sleptAfter : Awake.slept()) - sleptBefore) / 1000; }

    synchronized void result(Window w, String text, String result, String engine) {
        w.text = text == null ? "" : text;
        w.engine = engine;
        w.result = result;
        while (!captions.isEmpty() && captions.get(0).at < doneTo()) captions.remove(0);
    }

    /** What the live screens show until the real transcript of a stretch is ready. */
    private static final class Caption {
        final long at;
        final String text;
        Caption(long at, String text) { this.at = at; this.text = text; }
    }
    private final List<Caption> captions = new ArrayList<>();
    synchronized void caption(long at, String text) { if (at >= doneTo()) captions.add(new Caption(at, text)); }
    synchronized long samples() { return samples; }

    /** Everything before this sample has its final text. */
    private long doneTo() {
        long to = 0;
        for (Window w : windows) { if (!w.done()) break; to = w.to; }
        return to;
    }

    /** The last words so far: the transcript, then the quick captions of what is not transcribed yet. */
    synchronized String liveText(int max) {
        StringBuilder sb = new StringBuilder();
        for (Caption c : captions) sb.append(c.text).append(' ');
        long to = doneTo();
        for (int i = windows.size() - 1; i >= 0 && sb.length() < max; i--) {
            Window w = windows.get(i);
            if (w.to <= to && !w.text.isEmpty()) sb.insert(0, w.text + ' ');
        }
        String s = sb.toString().replace('\n', ' ').trim();
        return s.length() <= max ? s : s.substring(s.length() - max).replaceFirst("^\\S*\\s", "");
    }

    synchronized boolean allDone() {
        for (Window w : windows) if (!w.done()) return false;
        return true;
    }

    /** 0..100, by length of audio. */
    synchronized int percent() {
        long all = 0, done = 0;
        for (Window w : windows) { all += w.to - w.from; if (w.done()) done += w.to - w.from; }
        return all == 0 ? 0 : (int) (done * 100 / all);
    }

    /** How much of the talking was understood: 0..100 of the windows' speech time (-1 = nobody spoke). */
    synchronized int understoodPct() {
        long all = 0, ok = 0;
        for (Window w : windows) {
            if (!w.done() || w.result.equals("silent")) continue;
            all += w.speechMs;
            if (w.understood()) ok += w.speechMs;
        }
        return all == 0 ? -1 : (int) (ok * 100 / all);
    }

    synchronized int speechSeconds() {
        long ms = 0;
        for (Window w : windows) if (!w.result.equals("silent")) ms += w.speechMs;
        return (int) (ms / 1000);
    }

    /** Seconds with something clearly louder than the background, also where no words were found. */
    synchronized int soundSeconds() {
        long ms = 0;
        for (Window w : windows) if (w.swing >= 6) ms += w.speechMs;
        return (int) (ms / 1000);
    }

    synchronized int count(String result) {
        int n = 0;
        for (Window w : windows) if (w.result.equals(result)) n++;
        return n;
    }

    /** The engine that did most of the work. */
    synchronized String engine() {
        java.util.HashMap<String, Integer> n = new java.util.HashMap<>();
        String best = "";
        for (Window w : windows) {
            if (w.engine.isEmpty() || w.text.isEmpty()) continue;
            int k = n.containsKey(w.engine) ? n.get(w.engine) + 1 : 1;
            n.put(w.engine, k);
            if (best.isEmpty() || k > n.get(best)) best = w.engine;
        }
        return best;
    }

    /** One line per window with the time it was said: "[03:20] ...". "(?)" marks words that are probably wrong. */
    synchronized String transcript() {
        StringBuilder sb = new StringBuilder();
        boolean unclear = false;
        String before = "";
        for (Window w : windows) {
            if (w.text.isEmpty()) {
                if (!w.result.equals("unclear") || unclear) continue;     // several unclear parts in a row: say it once
                unclear = true;
            } else {
                if (w.text.equals(before)) continue;                      // the same line again: made up, not said
                unclear = false;
                before = w.text;
            }
            if (sb.length() > 0) sb.append('\n');
            sb.append('[').append(clock(w.from / RATE)).append("] ").append(w.text.isEmpty() ? "(unclear)" : w.text.replace('\n', ' '));
            if (w.result.equals("unsure")) sb.append(" (?)");
        }
        return sb.toString();
    }

    synchronized boolean hasWords() {
        for (Window w : windows) if (!w.text.isEmpty()) return true;
        return false;
    }

    static String clock(long s) {
        return s >= 3600 ? String.format(Locale.US, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60) : String.format(Locale.US, "%02d:%02d", s / 60, s % 60);
    }

    /** Transcribe everything again (another engine or language). */
    synchronized void reset(String lang) {
        this.lang = lang;
        for (Window w : windows) {
            w.result = flat(w) ? "silent" : "";
            w.text = "";
            w.engine = "";
            w.tries = w.asked = 0;
            w.heard = null;
        }
        captions.clear();
        condensed.clear();
        finished = false;
        waiting = "";
        sleptBefore = Awake.slept();
        save(false);
    }

    void save(boolean sync) {
        String json;
        synchronized (this) {
            try {
                JSONArray a = new JSONArray();
                for (Window w : windows) a.put(new JSONObject().put("from", w.from).put("to", w.to).put("speech_ms", w.speechMs)
                    .put("swing", Math.round(w.swing * 10) / 10.0).put("text", w.text).put("result", w.result).put("engine", w.engine));
                json = new JSONObject().put("id", id).put("lang", lang).put("recording", recording).put("finished", finished)
                    .put("test", test).put("paused_ms", pausedMs).put("paused_at", pausedAt).put("started_at", startedAt).put("last_audio_at", lastAudioAt).put("received_pct", receivedPct)
                    .put("slept_before", sleptBefore).put("slept_after", sleptAfter)
                    .put("note_id", noteId).put("error", error).put("windows", a).putOpt("test_note", testNote).toString();
            } catch (Exception e) {
                return;
            }
        }
        synchronized (saving) {                                           // the audio keeps flowing while this is written
            try {
                File tmp = new File(dir, "meeting.json.tmp");
                try (FileOutputStream f = new FileOutputStream(tmp)) {
                    f.write(json.getBytes(StandardCharsets.UTF_8));
                    if (sync) f.getFD().sync();
                }
                if (!tmp.renameTo(meta)) throw new IOException("rename failed");
            } catch (Exception e) {
                android.util.Log.w("AIKC", "[notes] could not save the meeting state: " + e);
            }
        }
    }

    static byte[] header(long dataLen) {
        byte[] h = new byte[HEADER];
        java.nio.ByteBuffer b = java.nio.ByteBuffer.wrap(h).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        b.put("RIFF".getBytes(StandardCharsets.US_ASCII)).putInt((int) (36 + dataLen)).put("WAVEfmt ".getBytes(StandardCharsets.US_ASCII));
        b.putInt(16).putShort((short) 1).putShort((short) 1).putInt(RATE).putInt(RATE * 2).putShort((short) 2).putShort((short) 16);
        b.put("data".getBytes(StandardCharsets.US_ASCII)).putInt((int) dataLen);
        return h;
    }
}
