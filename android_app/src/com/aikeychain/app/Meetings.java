package com.aikeychain.app;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.TimeUnit;

/**
 * Background transcription of recorded meetings. It works from the files, window by window, two at a time, and
 * keeps going until every window has a result: while the meeting is still running, after it has ended, and
 * after the app was restarted. Nothing the user does elsewhere (a question to the assistant, a new recording,
 * the keychain giving up waiting) cancels it.
 */
final class Meetings {
    /** What a meeting needs from the rest of the app. */
    interface Host {
        /** The longest stretch that goes into one request. Whole windows only, so at least one of them. */
        int maxSeconds(Meeting m);
        /**
         * Transcribe some windows in a row, one result for each (null = that one again, on its own). Throws Retry when all
         * of it should be tried again later (no internet, service busy).
         */
        List<Heard> hear(byte[] pcm, Meeting m, List<Meeting.Window> ws) throws Exception;
        /** Every window has a result and the recording is over: write and save the notes. Throws Retry to be called again (tries = failures so far). */
        void finish(Meeting m, int tries) throws Exception;
        /** Something changed (a window done, waiting for the internet, finished): update the screens. */
        void progress(Meeting m);
        /** The link was lost at "since" and the time to come back is over. */
        void notBack(Meeting m, long since);
        /** Are there notes of this meeting already? */
        boolean hasNote(Meeting m);
        void log(String src, String msg, String level);
    }

    static final class Heard {
        final String text, result, engine;       // result: see Meeting.Window
        Heard(String text, String result, String engine) { this.text = text; this.result = result; this.engine = engine; }
    }

    static final class Retry extends Exception {
        final long afterMs;                      // 0 = usual back-off
        final boolean patient;                   // no internet / busy / key problem: wait as long as it takes
        Retry(String why, long afterMs, boolean patient) { super(why); this.afterMs = afterMs; this.patient = patient; }
    }

    private static final int PARALLEL = 2, GIVE_UP_AFTER = 6;
    private static final int PATIENCE = 12;                                    // tries in a row (about ten minutes); after that the phone may sleep in between
    private static final long[] BACKOFF_MS = {3000, 8000, 20000, 40000, 60000};
    private static final long KEEP_BYTES = 1L << 30, MIN_FREE = 500L << 20;    // up to 1 GB of recordings (about 9 hours) ...
    private static final int KEEP_COUNT = 20;                                  // ... of at most 20 meetings
    private static final long LAST_FREE = 40L << 20;                           // stop while there is still room to write everything down
    static final long RESUME_WINDOW_MS = 150_000;                              // the keychain tries for 100 s to come back and continue

    private final Host host;
    private final File root;
    private final ExecutorService pool = Executors.newFixedThreadPool(PARALLEL);
    private final ExecutorService finisher = Executors.newSingleThreadExecutor();
    private final ScheduledExecutorService clock = Executors.newSingleThreadScheduledExecutor();
    private final List<Meeting> open = new ArrayList<>();         // not finished yet, oldest first
    private final List<String> finishing = new ArrayList<>();
    private ScheduledFuture<?> wake;
    private int busy, failures;
    private final java.util.Set<Meeting.Window> failing = new java.util.HashSet<>();     // different stretches the service refused in a row
    private long failingSince;
    private long holdUntil, holdSince;                            // the service or the internet is down: everybody waits

    Meetings(Host host, File root) {
        this.host = host;
        this.root = root;
        root.mkdirs();
    }

    // ------------------------------------------------------------------ recording
    synchronized Meeting start(String lang, boolean test) throws IOException {
        prune();
        if (freeBytes() < LAST_FREE) throw new IOException("only " + (freeBytes() >> 20) + " MB left");
        Meeting m = Meeting.create(root, lang, test);
        open.add(m);
        return m;
    }

    void append(Meeting m, byte[] pcm, int off, int len) throws IOException {
        if (m.append(pcm, off, len).isEmpty()) return;
        host.progress(m);
        pump();
        if (freeBytes() < LAST_FREE) throw new IOException("only " + (freeBytes() >> 20) + " MB left");
    }

    void pause(Meeting m) throws IOException { if (!m.breakHere().isEmpty()) pump(); }

    void stop(Meeting m) throws IOException {
        try { m.stop(); } finally { pump(); }
    }

    /** The user threw this recording away on purpose. */
    void discard(Meeting m) {
        synchronized (this) { open.remove(m); }
        m.finished = true;
        try { m.stop(); } catch (IOException ignored) { }
        delete(m.dir);
        host.progress(m);
    }

    /** The recording that was cut off (link lost, app restarted) and can be continued from this connection. */
    synchronized Meeting interrupted(KeychainServer.Conn c) {
        for (int i = open.size() - 1; i >= 0; i--) {
            Meeting m = open.get(i);
            KeychainServer.Conn from = m.link;
            if (m.recording && m.test == c.bench && from != c && (from == null || from.closed)) return m;
        }
        return null;
    }

    /** The link is gone. Keep the recording open for a while: the keychain goes on recording and comes back. */
    void detach(final Meeting m) {
        m.link = null;
        m.detachedAt = System.currentTimeMillis();
        try { pause(m); } catch (IOException ignored) { }
        m.save(true);
        closeUnlessBack(m, RESUME_WINDOW_MS);
    }

    /** The recording is over unless the keychain is back by then. */
    private void closeUnlessBack(final Meeting m, long ms) {
        final long since = m.detachedAt;
        Awake.hold(ms + 5000);
        clock.schedule(() -> host.notBack(m, since), ms, TimeUnit.MILLISECONDS);
    }

    // ------------------------------------------------------------------ after a restart / again
    /** Pick up every meeting that was not finished when the app stopped. Call before the keychain can connect. */
    void resumeAll() {
        File[] dirs = root.listFiles();
        if (dirs == null) return;
        Arrays.sort(dirs);
        for (File d : dirs) {
            Meeting m = d.isDirectory() ? Meeting.load(d) : null;
            if (m == null || m.finished) continue;
            if (m.rescued) {
                host.log("notes", "the description of the recording " + m.id + " was damaged - starting over from its sound", "warn");
                if (host.hasNote(m)) {                            // it was finished: the sound is only kept for "Transcribe again"
                    m.recording = false;
                    m.finished = true;
                    m.save(true);
                    continue;
                }
            }
            synchronized (this) { open.add(m); }
            host.log("notes", "picking up the meeting of " + m.id + " (" + Meeting.clock((long) m.seconds()) + " long, " + m.percent() + "% transcribed)", "info");
            if (m.recording) {                                    // the keychain may reconnect and continue it
                m.detachedAt = m.lastAudioAt;
                closeUnlessBack(m, RESUME_WINDOW_MS);
            }
        }
        pump();
    }

    /** Transcribe a saved recording again. @return null if it started, else why not. */
    String again(String id, String lang) {
        if (isOpen(id)) return "This meeting is still being transcribed";
        Meeting m = hasAudio(id) ? Meeting.load(new File(root, id)) : null;
        if (m == null) return "The recording is no longer on this phone";
        try {
            if (m.windows().isEmpty()) m.recut();
        } catch (IOException e) {
            return "The recording can't be read";
        }
        synchronized (this) {
            if (isOpen(id)) return "This meeting is still being transcribed";
            m.recording = false;
            m.reset(lang);
            open.add(m);
        }
        host.progress(m);
        pump();
        return null;
    }

    synchronized Meeting find(String id) {
        for (Meeting m : open) if (m.id.equals(id)) return m;
        return validId(id) && new File(root, id).isDirectory() ? Meeting.load(new File(root, id)) : null;
    }

    synchronized List<Meeting> open() { return new ArrayList<>(open); }
    private synchronized boolean isOpen(String id) { for (Meeting m : open) if (m.id.equals(id)) return true; return false; }
    synchronized boolean recording() { for (Meeting m : open) if (m.recording) return true; return false; }
    /** Something was recorded and is not written down yet. */
    synchronized boolean unwritten() { for (Meeting m : open) if (!m.recording) return true; return false; }

    /** Every meeting that is still on the phone, oldest first. */
    List<Meeting> all() {
        List<Meeting> out = new ArrayList<>();
        File[] dirs = root.listFiles();
        if (dirs != null) Arrays.sort(dirs);
        for (File d : dirs == null ? new File[0] : dirs) { Meeting m = find(d.getName()); if (m != null) out.add(m); }
        return out;
    }

    private static boolean validId(String id) { return id != null && id.matches("[0-9]{8}-[0-9]{6}(-[0-9]+)?"); }
    boolean hasAudio(String id) { return validId(id) && new File(new File(root, id), "audio.wav").length() > Meeting.HEADER; }

    /** Its note was deleted: the recording goes too, also while it is being transcribed again. A meeting that is still going on stays. */
    boolean remove(String id) {
        if (!validId(id)) return false;
        Meeting m = null;
        synchronized (this) {
            for (Meeting x : open) if (x.id.equals(id)) m = x;
            if (m == null) delete(new File(root, id));
        }
        if (m != null && m.recording) return false;
        if (m != null) discard(m);
        return true;
    }

    /** All notes were deleted. Meetings that have no notes yet are not touched. */
    void removeAllWithNotes() {
        for (Meeting m : all()) if (m.finished || !m.recording && !m.noteId.isEmpty()) remove(m.id);
    }

    /** Try waiting windows right now (new API key, the internet is back). */
    void retryNow() {
        synchronized (this) { holdUntil = 0; failures = 0; }
        pump();
    }

    // ------------------------------------------------------------------ the queue
    private void pump() {
        synchronized (this) {
            long now = System.currentTimeMillis();
            if (now < holdSince) { holdUntil -= holdSince - now; holdSince = now; }      // the phone's clock was set back
            boolean waiting = false;
            for (Meeting m : new ArrayList<>(open)) {
                if (m.finished) continue;
                List<Meeting.Window> next;
                while (busy < PARALLEL && now >= holdUntil && !(next = pick(m)).isEmpty()) {
                    final List<Meeting.Window> ws = next;
                    for (Meeting.Window w : ws) w.busy = true;
                    busy++;
                    pool.submit(() -> work(m, ws));
                }
                waiting |= now < holdUntil && !pick(m).isEmpty();
                if (!m.recording && m.allDone() && !finishing.contains(m.id)) {
                    finishing.add(m.id);
                    finisher.submit(() -> finish(m, 0, 0));
                }
            }
            if (waiting) {
                if (failures <= PATIENCE) Awake.hold(Math.min(holdUntil - now, 60_000) + 5000);
                if (wake != null) wake.cancel(false);
                wake = clock.schedule(this::pump, holdUntil - now + 20, TimeUnit.MILLISECONDS);
            }
        }
    }

    /**
     * The next stretch to transcribe: windows in a row, as many as fit into one request. What failed before comes
     * last and on its own, so one difficult window can't hold up or spoil the rest.
     */
    private List<Meeting.Window> pick(Meeting m) {
        List<Meeting.Window> group = new ArrayList<>();
        int tries = Integer.MAX_VALUE;
        for (Meeting.Window w : m.windows()) if (!w.done() && !w.busy) tries = Math.min(tries, w.tries);
        double most = host.maxSeconds(m), length = 0;
        boolean full = false;
        for (Meeting.Window w : m.windows()) {
            if (w.done() || w.busy || w.tries != tries) {
                if (group.isEmpty()) continue;
                full = true;
                break;
            }
            if (!group.isEmpty() && (tries > 0 || length + w.seconds() > most)) { full = true; break; }
            group.add(w);
            length += w.seconds();
        }
        // While the meeting goes on, wait until a request is worth it: Google's free plan counts requests.
        if (m.recording && !full && tries == 0 && length + WindowCutter.MIN_FRAMES * WindowCutter.FRAME / (double) Meeting.RATE <= most) group.clear();
        return group;
    }

    private void work(Meeting m, List<Meeting.Window> ws) {
        Meeting.Window first = ws.get(0);
        Awake.hold(120_000);
        try {
            List<Heard> h = host.hear(m.read(first.from, ws.get(ws.size() - 1).to), m, ws);
            for (int i = 0; i < ws.size(); i++) {
                Heard x = h.get(i);
                if (x == null) again(m, ws.get(i));
                else m.result(ws.get(i), x.text, x.result, x.engine);
            }
            m.waiting = "";
            waiting("");
            synchronized (this) { failures = 0; failing.clear(); }
        } catch (Throwable t) {
            boolean retry = t instanceof Retry, patient = retry && (((Retry) t).patient || ws.size() == 1 && refusesAll(first));
            String why = t.getMessage() == null ? t.toString() : t.getMessage();
            if (!retry && !m.finished) host.log("stt", "the part at " + Meeting.clock(first.from / Meeting.RATE) + " failed: " + t, "warn");
            if (patient) waiting(why);                            // waiting for the internet has no limit
            else for (Meeting.Window w : ws) again(m, w);
            synchronized (this) {
                long pause = retry && ((Retry) t).afterMs > 0 ? ((Retry) t).afterMs : BACKOFF_MS[Math.min(failures, BACKOFF_MS.length - 1)];
                if (patient || !retry) failures++;
                holdSince = System.currentTimeMillis();
                holdUntil = Math.max(holdUntil, holdSince + pause);
            }
        } finally {
            synchronized (this) { for (Meeting.Window w : ws) w.busy = false; busy--; }
            if (!m.finished) {
                m.save(false);
                try { host.progress(m); } catch (Throwable ignored) { }
            }
            pump();
        }
    }

    /** What the speech service is waiting for concerns every meeting that still has something to transcribe. */
    private synchronized void waiting(String why) { for (Meeting m : open) if (!m.allDone()) m.waiting = why; }

    /** Four different stretches refused in a row can't be the recording's fault: go on trying, for half a day at most. */
    private synchronized boolean refusesAll(Meeting.Window w) {
        if (failing.isEmpty()) failingSince = System.currentTimeMillis();
        failing.add(w);
        return failing.size() >= 4 && System.currentTimeMillis() - failingSince < 43_200_000;
    }

    private static void again(Meeting m, Meeting.Window w) {
        if (++w.tries < GIVE_UP_AFTER) return;
        boolean words = w.heard != null && !w.heard.isEmpty();
        m.result(w, words ? w.heard : "", words ? "unsure" : "unclear", words ? Hearing.GOOGLE : "");
    }

    private void finish(Meeting m, int tries, int waits) {
        if (m.finished) return;
        Awake.hold(60_000);
        try {
            m.waiting = "";
            host.finish(m, tries);
            m.sleptAfter = Awake.slept();
            m.finished = true;
            m.save(true);
            synchronized (this) { open.remove(m); finishing.remove(m.id); }
        } catch (Throwable t) {
            if (!(t instanceof Retry)) host.log("notes", "writing the notes failed: " + t, "warn");
            m.waiting = t.getMessage() == null ? "a problem" : t.getMessage();
            boolean patient = t instanceof Retry && ((Retry) t).patient;
            long wait = t instanceof Retry && ((Retry) t).afterMs > 0 ? ((Retry) t).afterMs : BACKOFF_MS[Math.min(waits, BACKOFF_MS.length - 1)];
            if (waits <= PATIENCE) Awake.hold(Math.min(wait, 60_000) + 5000);
            clock.schedule(() -> finisher.submit(() -> finish(m, patient ? tries : tries + 1, waits + 1)), wait, TimeUnit.MILLISECONDS);
        }
        try { host.progress(m); } catch (Throwable ignored) { }
    }

    // ------------------------------------------------------------------ disk space
    long freeBytes() { return root.getUsableSpace(); }

    /** Drop the oldest finished recordings when there are many or the phone is nearly full; notes and transcripts stay. */
    private void prune() {
        File[] dirs = root.listFiles(File::isDirectory);
        if (dirs == null) return;
        Arrays.sort(dirs);
        long total = 0;
        int count = 0;
        for (int i = dirs.length - 1; i >= 0; i--) {
            total += new File(dirs[i], "audio.wav").length();
            count++;
            boolean inUse = false;
            for (Meeting m : open) inUse |= m.id.equals(dirs[i].getName());
            boolean tight = count > 2 && freeBytes() < MIN_FREE;
            if (!inUse && (count > KEEP_COUNT || total > KEEP_BYTES || tight)) {
                host.log("notes", "making room: removed the recording of " + dirs[i].getName() + " (its notes stay)", "info");
                delete(dirs[i]);
            }
        }
    }

    /** Only ever removes the three files a meeting folder holds. */
    private static void delete(File dir) {
        for (String f : new String[] {"audio.wav", "meeting.json", "meeting.json.tmp"}) new File(dir, f).delete();
        dir.delete();
    }
}
