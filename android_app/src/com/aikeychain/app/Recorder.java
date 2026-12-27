package com.aikeychain.app;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.IOException;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Meeting notes, from the first second to the saved note. The keychain's audio goes to a file (Meeting), the
 * file is transcribed in the background (Meetings, Hearing), and when the last part is done the AI writes the notes.
 * The keychain only waits a little for that; if it takes longer the notes pop up on it later.
 */
final class Recorder implements Meetings.Host {
    static final int LONG_TRANSCRIPT = 24000, PART = 12000;       // characters the notes AI gets at once
    private static final long INTERIM_MS = 150_000;                       // the keychain stops waiting after 180 s

    private final Brain brain;
    private final Hearing hearing;
    final Meetings meetings;
    private final ScheduledExecutorService clock = Executors.newSingleThreadScheduledExecutor();
    private final ExecutorService captions = Executors.newSingleThreadExecutor();
    private final AtomicInteger captionsWaiting = new AtomicInteger();
    private volatile Meeting waitingFor;                                  // the keychain shows "thinking" until these notes come
    private volatile Meeting onScreen;                                    // the app's Device tab follows this one
    private final Object links = new Object();                            // which connection records which meeting: changed only under this lock

    Recorder(final Brain brain) {
        this.brain = brain;
        this.hearing = new Hearing(new Hearing.Setup() {
            @Override public Llm llm() { return brain.llm(); }
            @Override public boolean cloud() { return brain.cloudStt(); }
            @Override public String offline(byte[] pcm) throws Exception { return brain.speech.recognizeOffline(pcm); }
            @Override public void log(String msg, String level) { brain.log("stt", msg, level); }
        });
        this.meetings = new Meetings(this, new File(brain.dataDir, "meetings"));
    }

    void after(int seconds, Runnable r) { clock.schedule(r, seconds, TimeUnit.SECONDS); }

    void googleRetry() { Llm.geminiRetry(); meetings.retryNow(); }

    // ------------------------------------------------------------------ the keychain records
    /** @return false if the recording can't be stored. */
    boolean start(KeychainServer.Conn c) {
        try {
            Meeting m;
            synchronized (links) {
                m = meetings.start(brain.lang(), c.bench);
                m.link = c;
                if (c.bench) m.bench = c;
                c.meeting = m;
            }
            if (!c.bench) brain.setStage("listening", "note", null, null, "");
            progress(m);
            Watchdog.next(brain.ctx);                                     // from now on more often
            return true;
        } catch (IOException e) {
            log("notes", "can't store the recording: " + e.getMessage(), "error");
            full(c, "The phone's storage is full: the meeting can't be recorded.");
            return false;
        }
    }

    private void full(KeychainServer.Conn c, String why) {
        c.blockedUntil = System.currentTimeMillis() + 120_000;
        if (!c.bench) brain.setStage("error", "note", null, null, why);
        c.sendText("ERR:Phone storage is full");
    }

    void audio(KeychainServer.Conn c, Meeting m, byte[] data, int off, int len) {
        if (!m.recording) {                                               // closed in the meantime, but the keychain goes on: keep the rest as well
            synchronized (links) { if (c.meeting == m) c.meeting = null; }
            c.recording = start(c);
            m = c.meeting;
            if (m == null) return;
        }
        try {
            boolean paused = m.pausedAt > 0;
            meetings.append(m, data, off, len);
            if (paused && !c.bench) brain.setStage("listening", "note", null, null, null);
        } catch (IOException e) {
            synchronized (links) { c.meeting = null; }
            c.recording = false;
            m.error = "The phone's storage ran full after " + Meeting.clock((long) m.seconds()) + ": the rest was not recorded.";
            log("notes", m.error + " (" + e.getMessage() + ")", "error");
            full(c, m.error);
            close(m);
            progress(m);
        }
    }

    void pause(KeychainServer.Conn c, boolean on) {
        Meeting m = c.meeting;
        if (m == null || on == m.pausedAt > 0) return;                    // after a reconnect the keychain repeats what it is doing
        m.pause(on);
        try { if (on) meetings.pause(m); } catch (IOException ignored) { }
        m.save(false);
        if (!c.bench) brain.setStage(on ? "paused" : "listening", "note", null, null, null);
        progress(m);
    }

    /** The keychain is back after the link dropped (or the app restarted) and goes on with the same meeting. */
    boolean resume(KeychainServer.Conn c) {
        Meeting m;
        synchronized (links) {
            if (c.meeting != null && c.meeting.recording) return true;    // it does already
            m = orphan(c);
            if (m == null) return false;
            m.link = c;
            if (c.bench) m.bench = c;
            c.meeting = m;
        }
        log("notes", "the meeting goes on after a reconnect (" + Meeting.clock((long) m.seconds()) + " so far)", "info");
        if (!c.bench) brain.setStage(m.pausedAt > 0 ? "paused" : "listening", "note", null, null, null);
        show(m);
        progress(m);
        return true;
    }

    /** The meeting whose link is gone, if there is one. Only under the lock. */
    private Meeting orphan(KeychainServer.Conn c) {
        Meeting m = meetings.interrupted(c);
        if (m != null && m.link != null) {                                // that connection is dead, the phone just hasn't noticed yet
            m.link.meeting = null;
            m.link.recording = false;
            m.link = null;
            m.detachedAt = m.lastAudioAt;
            try { meetings.pause(m); } catch (IOException ignored) { }
        }
        return m;
    }

    /** The user finished the meeting. */
    void end(KeychainServer.Conn c) {
        Meeting m = take(c);
        if (m != null) end(m, INTERIM_MS);
    }

    private void end(final Meeting m, long patience) {
        waitingFor = m;
        if (!m.test) { onScreen = m; brain.setStage("transcribing", "note", null, null, null); }
        tell(m, "STAGE:transcribing");
        close(m);
        progress(m);
        clock.schedule(() -> {
            if (waitingFor != m || m.finished) return;
            waitingFor = null;                                            // before the keychain gives up by itself
            tell(m, "LANG:en");
            tell(m, "REPLY:NOTE:MEETING SAVED\n" + Meeting.clock((long) m.seconds()) + " recorded. " + (m.waiting.isEmpty()
                ? "Writing it down takes a little longer." : "Waiting: " + Text.oledSafe(m.waiting, 80)) + " The notes will pop up here and in the app.");
        }, patience, TimeUnit.MILLISECONDS);
    }

    /** From now on this connection has nothing to do with its meeting. */
    private Meeting take(KeychainServer.Conn c) {
        synchronized (links) {
            Meeting m = c.meeting;
            c.meeting = null;
            return m;
        }
    }

    /** Something else starts on the keychain although the meeting was never finished: its notes are written in the background. */
    void leave(KeychainServer.Conn c) {
        Meeting m = take(c);
        if (m != null) { close(m); follow(m); progress(m); }
        cutOff(c, "the interrupted meeting was not continued");
    }

    /** The meeting whose link was lost doesn't go on: write the notes from what was recorded. */
    private void cutOff(KeychainServer.Conn c, String why) {
        Meeting m;
        synchronized (links) {
            m = orphan(c);
            if (m == null) return;
            missing(m, why);
            close(m);
        }
        follow(m);
        progress(m);
    }

    /** It ended without the button on the keychain: the Device tab must not go on saying "listening". */
    private void follow(Meeting m) {
        if (m.test || !brain.showsRecording()) return;
        onScreen = m;
        brain.setStage("transcribing", "note", null, null, null);
    }

    /** The Device tab belongs to a meeting right now: it is being recorded, or its notes are on the way. */
    boolean onTab() {
        if (onScreen != null) return true;
        for (Meeting m : meetings.open()) if (m.recording && !m.test) return true;
        return false;
    }

    private void missing(Meeting m, String why) {
        log("notes", why + " - writing the notes from what was recorded", "warn");
        if (m.error.isEmpty()) m.error = "The keychain lost its link to the phone after " + Meeting.clock((long) m.seconds()) + ". What was said after that is missing.";
    }

    private void close(Meeting m) {
        try { meetings.stop(m); } catch (Exception e) { log("notes", "could not close the recording: " + e.getMessage(), "error"); }
        synchronized (links) { if (!m.recording) m.link = null; }         // its words don't belong on the live screens any more
    }

    /** "Discard" on the keychain (D10 held for 3 seconds), or shorter than a second and a half. */
    void discard(KeychainServer.Conn c) {
        Meeting m = take(c);
        if (m == null) return;
        log("notes", "the recording was discarded on the keychain", "info");
        meetings.discard(m);
    }

    /** The keychain stopped waiting for the notes, or does something else now. They are still written. */
    void stopWaiting(KeychainServer.Conn c) {
        Meeting m = waitingFor;
        if (m != null && m.test == c.bench) waitingFor = null;
        if (!c.bench) onScreen = null;
    }

    void linkLost(KeychainServer.Conn c) {
        Meeting m;
        synchronized (links) {
            m = take(c);
            if (m == null || m.link != c) return;
            log("notes", "the keychain's link dropped during a meeting - waiting for it to come back", "warn");
            meetings.detach(m);
        }
        progress(m);
    }

    @Override public void notBack(Meeting m, long since) {
        synchronized (links) {
            if (!m.recording || m.link != null || m.detachedAt != since) return;
            missing(m, "the keychain did not continue the meeting");
            close(m);
        }
        follow(m);
        progress(m);
    }

    /** A keychain that reconnects during a meeting continues it at once. If it doesn't, it was restarted: finish the meeting. */
    void hello(final KeychainServer.Conn c) {
        clock.schedule(() -> {
            if (!c.closed && c.meeting == null) cutOff(c, "the keychain was restarted during the meeting");
        }, 12, TimeUnit.SECONDS);
    }

    /**
     * The keychain reports its screen every 2 seconds. When that doesn't fit twice in a row, a button press got lost
     * on a weak link: catch up, so that no recording runs on for ever and nothing the keychain still records is missed.
     */
    void screen(KeychainServer.Conn c, String screen) {
        long now = System.currentTimeMillis();
        Meeting m = c.meeting;
        String odd = "";
        if (m != null) {                                                  // while sound still arrives, "REC:END" is on its way behind it
            if (!screen.isEmpty() && !screen.equals("REC") && now - m.lastAudioAt > 3000) odd = screen.equals("THINKING") ? "end" : "leave";
        } else if (screen.equals("REC")) {
            if (now > c.blockedUntil) odd = "record";
        } else if (screen.equals("THINKING") && meetings.interrupted(c) != null) {
            odd = "late";                                                 // the user finished it while the link was down
        }
        boolean twice = !odd.isEmpty() && odd.equals(c.odd);
        c.odd = twice ? "" : odd;
        if (!twice) return;
        if (odd.equals("record")) {
            log("notes", "the keychain is recording, but its start got lost on the way - recording from here", "warn");
            brain.onDeviceText(c, "REC:CONTINUE:NOTE");
        } else if (odd.equals("late")) {
            synchronized (links) {
                m = orphan(c);
                if (m == null) return;
                missing(m, "the meeting was finished while the keychain was out of reach");
            }
            end(m, Math.max(5000, INTERIM_MS - (now - m.detachedAt)));
        } else {
            log("notes", "the keychain has finished the meeting, but that got lost on the way - writing the notes", "warn");
            c.endedAt = now;
            c.recording = false;
            if (odd.equals("end")) end(c); else leave(c);
        }
    }

    // ------------------------------------------------------------------ live text
    /** Quick words for the screens, seconds after they were said. The transcript itself is made from longer stretches. */
    void caption(final KeychainServer.Conn c, final Meeting m, final byte[] piece) {
        if (captionsWaiting.get() >= 3) return;                           // behind: skip it, the transcript has it anyway
        captionsWaiting.incrementAndGet();
        final long at = m.samples() - piece.length / 2;
        captions.submit(() -> {
            try {
                if (!m.recording || m.link != c) return;
                byte[] clean = Speech.level(piece);
                if (clean == null) return;
                String t;
                if (brain.cloudStt()) {
                    Llm.Result r = brain.llm().transcribe(Speech.wavBytes(clean), m.lang, "", Gate.CAPTION);
                    if (!r.ok) return;
                    t = r.text;
                } else {
                    t = brain.speech.recognizeOffline(clean);
                }
                LoopGuard g = LoopGuard.check(t, Speech.talkSeconds(piece), piece.length / 32000.0);
                if (g.state == LoopGuard.BAD || g.text.isEmpty()) return;
                m.caption(at, g.text);
                show(m);
            } catch (Throwable e) {
                log("stt", "caption: " + e, "info");
            } finally {
                captionsWaiting.decrementAndGet();
            }
        });
    }

    private void show(Meeting m) {
        String t = m.liveText(600);
        if (t.isEmpty() || (m.recording ? m.link == null : waitingFor != m)) return;
        String tail = t.length() > 300 ? t.substring(t.length() - 300) : t;
        String latin = Text.oledSafe(Text.hasDevanagari(tail) ? Text.romanize(tail) : tail, 2000);
        tell(m, "PARTIAL:" + (latin.length() <= 190 ? latin : latin.substring(latin.length() - 190).replaceFirst("^\\S*\\s", "")));
        if (!m.test) brain.setLiveHeard(t);
    }

    private void tell(Meeting m, String line) {
        KeychainServer.Conn b = m.bench;
        if (b != null) b.sendText(line);
        else if (!m.test) brain.deviceSend(line);
    }

    // ------------------------------------------------------------------ Meetings.Host
    @Override public int maxSeconds(Meeting m) { return hearing.maxSeconds(m); }
    @Override public List<Meetings.Heard> hear(byte[] pcm, Meeting m, List<Meeting.Window> ws) throws Exception { return hearing.hear(pcm, ws, m.lang); }
    @Override public void log(String src, String msg, String level) { brain.log(src, msg, level); }
    @Override public boolean hasNote(Meeting m) {
        try { return brain.store.meetingNote(noteId(m)) != null; } catch (IllegalStateException e) { return false; }
    }

    @Override public void progress(Meeting m) {
        if (!m.recording && !m.finished) {
            if (waitingFor == m && !m.allDone()) tell(m, "STAGE:Transcribing " + m.percent() + "%");
            if (onScreen == m) brain.setProgress(m.percent(), m.waiting);
        }
        if (!m.finished) show(m);
        brain.emit(Brain.obj("t", "meetings", "meetings", open()));
        if (m.finished && !m.test) brain.emit(Brain.obj("t", "notes_updated"));
        brain.serviceStatus();
    }

    @Override public void finish(Meeting m, int tries) throws Exception {
        int seconds = (int) Math.round(m.seconds()), speech = m.speechSeconds(), understood = m.understoodPct();
        JSONObject old = m.test ? null : brain.store.meetingNote(noteId(m));                       // it is being transcribed again
        // Only a short recording in which nobody spoke is thrown away. If somebody did, it is kept, understood or not.
        if (!m.hasWords() && old == null && (seconds < 5 || understood < 0 && seconds < 60 || m.test && speech < 3)) {
            nothingHeard(m, seconds);
            return;
        }
        JSONObject note = new JSONObject(), ai = null;
        String transcript = m.transcript(), problem = "";
        if (old != null) {
            int before = old.optString("transcript").length();
            if (!m.hasWords() || transcript.length() < 0.6 * before && understood <= old.optInt("understood_pct", -1)) {
                log("notes", "transcribing the meeting again gave " + (m.hasWords() ? "less text than before" : "no words") + " - keeping the old notes", "warn");
                brain.emit(Brain.obj("t", "toast", "msg", "The second try understood less than the first: your notes stay as they were."));
                return;
            }
        }
        if (m.hasWords()) {
            if (waitingFor == m) tell(m, "STAGE:notes");
            if (onScreen == m) brain.setStage("thinking", "note", m.liveText(100_000), null, null);
            brain.serviceStatus();
            Llm.Result r = brain.llm().meetingNotes(shorten(m, transcript, tries), m.lang, seconds, understood);
            if (!r.ok) {
                if (r.later()) throw new Meetings.Retry(r.error, r.retryAfterMs, true);
                if (tries < 3) throw new Meetings.Retry(r.error, 0, false);
                problem = r.error;
            }
            ai = Notes.parse(r.text);
            if (ai == null && old != null && list(old, "key_points").length() > 0) {
                log("notes", "the notes could not be written again (" + problem + ") - keeping the old ones", "warn");
                brain.emit(Brain.obj("t", "toast", "msg", "The AI could not write the notes again: your notes stay as they were."));
                return;
            }
        }
        // hardly any talking: less than a tenth of a short recording, less than 20 s of a long one
        boolean quiet = speech < Math.min(20, seconds / 10);
        String title = ai == null ? "" : ai.optString("title");
        if (title.isEmpty()) title = m.hasWords() ? "Meeting" : quiet ? "Nobody could be heard" : "This meeting could not be understood";
        String summary = ai != null ? ai.optString("summary")
            : m.hasWords() ? "The AI could not write notes for this meeting" + (problem.isEmpty() ? "" : " (" + problem + ")") + ". The transcript is saved below."
            : quiet ? "The recording is " + Meeting.clock(seconds) + " long, but almost nothing in it was louder than the background. Keep the keychain on the table, with its mic hole towards the people."
            : "People were talking, but too far away or too quietly for the speech recognition. The recording is kept: you can transcribe it again.";
        String oled = Notes.forScreen(summary, ai == null ? "" : ai.optString("oled"));
        note.put("title", title).put("summary", summary)
            .put("key_points", list(ai, "key_points")).put("decisions", list(ai, "decisions")).put("action_items", list(ai, "action_items"))
            .put("lang", ai == null ? "en" : ai.optString("language", "en")).put("transcript", transcript).put("duration_s", seconds)
            .put("source", "keychain").put("recording", m.id).put("engine", m.engine().isEmpty() ? hearing.engine() : m.engine()).put("received_pct", m.receivedPct).put("oled", oled);
        if (understood >= 0) note.put("understood_pct", understood);
        if (!m.error.isEmpty()) note.put("problem", m.error);
        log("notes", "meeting of " + Meeting.clock(seconds) + ": " + (understood < 0 ? 0 : understood) + "% of the talking understood ("
            + m.count("ok") + " parts fine, " + m.count("repaired") + " repaired, " + m.count("unsure") + " unsure, " + m.count("unclear") + " unclear, "
            + m.count("silent") + " silent), " + m.receivedPct + "% of the audio arrived, " + m.engine(), "info");
        if (m.finished) return;                                           // deleted in the meantime
        if (m.test) {
            m.testNote = note;
        } else {
            brain.meetingSaved(note.put("id", noteId(m)).put("ts", Store.stamp(m.startedAt)));
            m.noteId = note.getString("id");
            report(m);
        }
        deliver(m, note, title, oled);
        m.condensed.clear();
    }

    private static JSONArray list(JSONObject ai, String key) {
        JSONArray a = ai == null ? null : ai.optJSONArray(key);
        return a == null ? new JSONArray() : a;
    }

    /** The same id after a restart or a second transcription: one meeting, one note. */
    private static String noteId(Meeting m) { return "m" + m.id.replace("-", ""); }

    private void nothingHeard(Meeting m, int seconds) {
        boolean waiting = waitingFor == m, shown = onScreen == m;
        if (waiting) waitingFor = null;
        if (shown) onScreen = null;
        boolean spoke = m.soundSeconds() >= 1;
        String why = seconds < 2 ? "Too short: nothing was recorded." : spoke ? "I could not understand that. Please say it again, closer to the keychain."
            : "I only heard background noise. Put the keychain closer to the people who talk.";
        log("notes", why, "warn");
        if (waiting) tell(m, "ERR:" + (seconds < 2 ? "Too short" : spoke ? "Not understood, please say it again" : "Only background noise"));
        if (shown) brain.setStage("error", "note", null, null, why);
        if (!m.test) meetings.discard(m);
    }

    /** Show the finished notes on the keychain: at once if it is waiting or idle, as a pop-up if it is busy with something else. */
    private void deliver(Meeting m, JSONObject note, String title, String oled) {
        boolean waiting = waitingFor == m;
        if (waiting) waitingFor = null;
        String screen = brain.deviceSnapshot().optString("screen");
        KeychainServer.Conn c = brain.device;
        // it waits for notes, but the app doesn't know of which meeting (a message got lost): it can only be this one
        boolean stuck = waitingFor == null && screen.equals("THINKING") && c != null && !c.mode.equals("chat");
        String head = Text.oledSafe(Text.hasDevanagari(title) ? Text.romanize(title) : title, 60);
        if (waiting || !m.test && (stuck || screen.equals("HOME") || screen.equals("SLEEP") || screen.equals("INFO"))) {
            tell(m, "LANG:" + note.optString("lang", "en"));
            tell(m, "REPLY:NOTE:" + Text.oledSafe(head.toUpperCase(java.util.Locale.US) + "\n" + oled));
            if (waiting) tell(m, "SAVED");
        } else {
            tell(m, "NOTIF:Notes ready|" + head.replace('|', '/') + "|" + Text.oledSafe(oled, 110).replace('|', '/').replace('\n', ' '));
        }
        if (onScreen == m) {
            onScreen = null;
            brain.setStage("reply", "note", null, title + "\n\n" + note.optString("summary"), "");
        }
    }

    /** The transcript as the notes AI gets it: very long ones are first reduced to their facts, part by part. */
    private String shorten(Meeting m, String transcript, int tries) throws Exception {
        if (transcript.length() <= LONG_TRANSCRIPT) return transcript;
        List<String> parts = new java.util.ArrayList<>();
        for (int from = 0; from < transcript.length(); ) {
            int to = Math.min(transcript.length(), from + PART);
            int line = transcript.lastIndexOf('\n', to);
            if (to < transcript.length() && line > from) to = line + 1;
            parts.add(transcript.substring(from, to));
            from = to;
        }
        while (m.condensed.size() < parts.size()) {
            int i = m.condensed.size();
            Llm.Result r = brain.llm().condense(parts.get(i), i + 1, parts.size());
            if (!r.ok && r.later()) throw new Meetings.Retry(r.error, r.retryAfterMs, true);
            if (!r.ok && tries < 3) throw new Meetings.Retry(r.error, 0, false);
            m.condensed.add(r.ok ? r.text : parts.get(i).substring(0, Math.min(3000, parts.get(i).length())));
        }
        return android.text.TextUtils.join("\n", m.condensed);
    }

    /** How good the sound was, for the microphone card. */
    private void report(Meeting m) {
        try {
            JSONObject rep = Speech.report(m.sample());
            rep.put("seconds", Math.round(m.seconds())).put("received_pct", m.receivedPct).put("mode", "note").put("recording", m.id)
                .put("words", m.transcript().split("\\s+").length).put("understood_pct", m.understoodPct());
            if (m.receivedPct < 95) rep.getJSONArray("tips").put("Only " + m.receivedPct + "% of the audio arrived: the Wi-Fi link is weak here.");
            brain.micReport(rep);
        } catch (Exception ignored) { }
    }

    // ------------------------------------------------------------------ for the app
    /** What is being recorded, transcribed or written right now. */
    JSONArray open() {
        JSONArray a = new JSONArray();
        for (Meeting m : meetings.open()) if (!m.test && !m.finished) a.put(describe(m));
        return a;
    }

    JSONObject describe(Meeting m) {
        String state = m.finished ? "finished" : m.recording ? m.link == null ? "link_lost" : m.pausedAt > 0 ? "paused" : "recording"
            : m.allDone() ? "writing" : "transcribing";
        return Brain.obj("id", m.id, "state", state, "seconds", (int) m.seconds(), "started_at", m.startedAt / 1000, "percent", m.percent(),
            "waiting", m.waiting, "understood_pct", m.understoodPct(), "engine", m.engine().isEmpty() ? hearing.engine() : m.engine(),
            "note_id", noteId(m), "test", m.test);
    }

    /** Everything about one meeting, for checking how it went. */
    JSONObject details(Meeting m) throws Exception {
        JSONArray w = new JSONArray();
        for (Meeting.Window x : m.windows()) w.put(Brain.obj("at", x.from / Meeting.RATE, "s", Math.round(x.seconds() * 10) / 10.0,
            "speech_s", x.speechMs / 1000.0, "swing", Math.round(x.swing), "result", x.result, "engine", x.engine, "tries", x.tries, "chars", x.text.length()));
        return describe(m).put("transcript", m.transcript()).put("received_pct", m.receivedPct).put("phone_slept_s", m.sleptSeconds()).put("error", m.error).put("windows", w)
            .put("note", m.testNote == null ? JSONObject.NULL : m.testNote);
    }
}
