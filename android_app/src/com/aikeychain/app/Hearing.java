package com.aikeychain.app;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Turns stretches of a recorded meeting into text. It picks the speech service, checks what comes back
 * (LoopGuard) and tries again another way when that can't be what was said. "Busy" and "no internet" are
 * reported as Retry: the audio is on disk, so the same stretch is simply done later.
 */
final class Hearing {
    static final String GOOGLE = "Google", NVIDIA = "NVIDIA", OFFLINE = "offline";
    // one request holds this much audio. More context means fewer mistakes, and Google's free plan counts requests.
    private static final int GOOGLE_LIVE_S = 75, GOOGLE_MAX_S = 170, LONG_MEETING_S = 45 * 60;

    interface Setup {
        Llm llm();
        boolean cloud();
        String offline(byte[] pcm) throws Exception;      // the English-only engine on the phone
        void log(String msg, String level);
    }

    // of the 300 free requests a day: from the first number on, more audio goes into each one; from the second on, nothing is asked twice
    private static final int SPARING = 180, NOT_TWICE = 260;

    private final Setup setup;

    Hearing(Setup setup) { this.setup = setup; }

    /** Which service would do the work right now: Google | NVIDIA | offline */
    String engine() {
        if (!setup.cloud()) return OFFLINE;
        return setup.llm().geminiReady() ? GOOGLE : NVIDIA;
    }

    /** How much of a meeting goes into one request; 0 = one window at a time, as soon as it is complete. */
    int maxSeconds(Meeting m) {
        if (!engine().equals(GOOGLE)) return 0;
        return m.recording && m.seconds() < LONG_MEETING_S && Llm.geminiToday() < SPARING ? GOOGLE_LIVE_S : GOOGLE_MAX_S;
    }

    /**
     * One stretch of a meeting: one or more windows in a row.
     * @return a result for each window; null = this one should be done again, on its own
     */
    List<Meetings.Heard> hear(byte[] raw, List<Meeting.Window> ws, String lang) throws Exception {
        byte[] pcm = new Speech.HighPass(120).process(raw, 0, raw.length);
        double talk = Speech.talkSeconds(pcm), seconds = pcm.length / 32000.0;
        byte[] level = Speech.level(pcm);
        if (level == null || talk >= 0 && talk < 0.3) return all(ws, "", "silent", "");
        Llm llm = setup.llm();
        Meeting.Window w = ws.get(0);
        boolean google = setup.cloud() && llm.geminiReady();
        if (google && w.asked < 2) {
            // Google heard nothing here, but something was louder than the background: a voice or a noise?
            if (ws.size() == 1 && "".equals(w.heard) && "NONE".equals(llm.clarity(wav(pcm), Gate.MEETING))) return all(ws, "", "silent", GOOGLE);
            List<Meetings.Heard> h = google(llm, pcm, talk, seconds, ws, lang);
            if (h != null) return h;
        }
        if (ws.size() > 1) throw new Meetings.Retry("", 100, true);                         // the others get the windows one by one
        String few = w.heard == null ? "" : w.heard;                                        // what Google understood of it, but wasn't enough
        if (!few.isEmpty()) {
            if (!setup.cloud() || !llm.hasNvidia() || w.swing < 6 || !little(w, few)) return all(ws, few, "unsure", GOOGLE);
            List<Meetings.Heard> n = nvidia(llm, pcm, talk, seconds, ws, lang);             // far too few words for the talking: a second opinion
            boolean more = !n.get(0).result.equals("unsure") && LoopGuard.spoken(n.get(0).text) > LoopGuard.spoken(few);
            return more ? n : all(ws, few, "unsure", GOOGLE);
        }
        if (w.speechMs < 250 || w.swing < 6) return all(ws, "", "silent", "");              // they make words up where there are none
        if (!setup.cloud()) return all(ws, setup.offline(level), "ok", OFFLINE);
        if (!llm.hasNvidia() && !llm.geminiKey.isEmpty()) {
            if (w.asked < 2) throw new Meetings.Retry(Llm.geminiProblem(), 30_000, true);   // Google is all there is: wait for it
            return all(ws, "", "unclear", GOOGLE);
        }
        return nvidia(llm, pcm, talk, seconds, ws, lang);
    }

    private static List<Meetings.Heard> all(List<Meeting.Window> ws, String text, String result, String engine) {
        List<Meetings.Heard> out = new ArrayList<>();
        for (int i = 0; i < ws.size(); i++)
            out.add(i == 0 ? new Meetings.Heard(text, text.isEmpty() && result.equals("ok") ? "silent" : result, engine)
                : new Meetings.Heard("", text.isEmpty() ? "silent" : "joined", engine));
        return out;
    }

    /** Clearly more talking than words: something is missing. Real speech has 5 to 7 syllables per second of talking (measured). */
    private static boolean little(Meeting.Window w, String text) {
        double talk = w.speechMs / 1000.0;
        int said = LoopGuard.spoken(text);
        return said == 0 ? talk >= 1.2 : talk >= 2 && said < 2.5 * talk;
    }

    private static byte[] wav(byte[] pcm) throws Exception {
        byte[] v = Speech.level(pcm);
        return Speech.wavBytes(v == null ? pcm : v);
    }

    /** Do it again later. Only when the service can't take this piece of audio the tries are counted: anything else is not the recording's fault. */
    private static Meetings.Retry later(Llm.Result r) {
        return new Meetings.Retry(r.error, r.retryAfterMs, r.later() || r.code == 402 || r.code == 404 || r.code == 410);
    }

    // ------------------------------------------------------------------ Google
    // A very good listener, but its answers can be empty, stop early, leave out a passage or get stuck, all without an
    // error. So the talking measured in every window is compared with the words that came back for it; where they
    // don't fit, that window is sent once more on its own, and if that brings nothing either, NVIDIA has a look.
    /** @return a result for each window (null = again, on its own), or null = use the other service */
    private List<Meetings.Heard> google(Llm llm, byte[] pcm, double talk, double seconds, List<Meeting.Window> ws, String lang) throws Exception {
        List<Llm.Word> words = new ArrayList<>();
        Llm.Result r = llm.gemini(wav(pcm), lang, "", Gate.MEETING, words);
        boolean alone = ws.size() == 1;
        if (r.refused || r.dayLimit) {
            setup.log(r.error + " - using the NVIDIA speech model for now (weak in Hindi and Marathi)", "warn");
            return null;
        }
        if (r.later()) {                                              // 500, 504 and no answer at all can mean "too much at once"
            boolean smaller = !alone && (r.code == 500 || r.code == 504 || r.code == Llm.TIMEOUT);
            throw new Meetings.Retry(r.error, r.retryAfterMs, !smaller);
        }
        for (Meeting.Window w : ws) w.asked++;
        LoopGuard g = LoopGuard.check(r.ok ? Llm.tidy(r).text : "", talk, seconds);
        String text = g.state == LoopGuard.BAD ? "" : g.text;
        boolean stuck = !r.ok || r.cut || !r.text.isEmpty() && g.state != LoopGuard.OK && !g.why.equals(LoopGuard.MARKS);
        if (stuck) {
            setup.log("speech check: " + (!r.ok ? r.error : r.cut ? "the answer was cut off" : g.why) + " (" + Math.round(seconds) + " s)", "info");
            if (!alone) throw new Meetings.Retry("trying a difficult part again", 300, false);
        }
        String[] tok = text.trim().isEmpty() ? new String[0] : text.trim().split("\\s+");
        double from = ws.get(0).from;
        double[] end = new double[ws.size()], at;                     // when each window ends and each word was said, in seconds
        for (int k = 0; k < end.length; k++) end[k] = (ws.get(k).to - from) / Meeting.RATE;
        at = times(tok, words, ws, end);
        boolean[] hole = holes(pcm, at, end);
        List<Meetings.Heard> out = new ArrayList<>();
        if (alone) {
            Meeting.Window w = ws.get(0);
            if (!stuck && !little(w, text) && !hole[0]) return all(ws, text, "ok", GOOGLE);
            String before = w.heard == null ? "" : w.heard, best = LoopGuard.spoken(before) > LoopGuard.spoken(text) ? before : text;
            if (w.asked < 2) { w.heard = text; out.add(null); return out; }
            boolean same = !stuck && !best.isEmpty() && LoopGuard.agreement(before, text) >= SURE;    // that is all that was said
            if (best.isEmpty() || !same && little(w, best)) { w.heard = best; return null; }
            return all(ws, best, same ? "ok" : !r.cut && g.state == LoopGuard.REPAIRED && !g.thin && !best.equals(before) ? "repaired" : "unsure", GOOGLE);
        }
        if (at == null) {                                             // no times came with it
            double talking = 0;
            for (Meeting.Window w : ws) talking += w.speechMs / 1000.0;
            if (LoopGuard.spoken(text) < 2.5 * talking) throw new Meetings.Retry("trying a difficult part again", 300, false);
            return all(ws, text, "ok", GOOGLE);
        }
        for (int k = 0, i = 0; k < ws.size(); k++) {                  // every window gets its own words, so every line has its time
            Meeting.Window w = ws.get(k);
            int first = i;
            while (i < tok.length && (at[i] < end[k] || k + 1 == ws.size())) i++;
            String t = android.text.TextUtils.join(" ", Arrays.copyOfRange(tok, first, i));
            boolean again = little(w, t) || hole[k];
            if (again && !t.isEmpty() && Llm.geminiToday() >= NOT_TWICE) out.add(new Meetings.Heard(t, little(w, t) ? "unsure" : "ok", GOOGLE));
            else if (again) { w.heard = t; out.add(null); }
            else out.add(new Meetings.Heard(t, t.isEmpty() ? "silent" : "ok", GOOGLE));
        }
        return out;
    }

    /**
     * Passages that were left out: at least 4 s without a word although somebody talks there for 2.5 s or more.
     * @return for every window whether it holds a good part of one
     */
    private static boolean[] holes(byte[] pcm, double[] at, double[] end) {
        boolean[] out = new boolean[end.length];
        if (at == null || end[end.length - 1] < 4) return out;
        float[] db = Speech.loudness(pcm);
        boolean[] loud = new boolean[db.length];
        int[] last = new int[end.length];                             // the last frame of every window
        for (int k = 0, a = 0; k < end.length; a = last[k++]) {
            last[k] = k + 1 == end.length ? db.length : Math.max(a, Math.min(db.length, (int) (end[k] / 0.016)));
            float[] s = Arrays.copyOfRange(db, a, last[k]);
            Arrays.sort(s);
            for (int f = a; f < last[k]; f++) loud[f] = db[f] > s[s.length / 10] + 8;
        }
        for (int i = 0; i <= at.length; i++) {                        // before the first word, between two words, after the last one
            double x = i == 0 ? 0 : at[i - 1] + 0.6, y = i == at.length ? end[end.length - 1] : at[i];
            if (y - x < 4) continue;
            int[] talk = new int[end.length];
            int sum = 0, most = 0;
            for (int f = (int) (x / 0.016), k = 0; f < Math.min(db.length, (int) (y / 0.016)); f++) {
                while (k + 1 < end.length && f >= last[k]) k++;
                if (loud[f]) { talk[k]++; sum++; most = Math.max(most, talk[k]); }
            }
            if (sum * 0.016 >= 2.5) for (int k = 0; k < end.length; k++) out[k] |= talk[k] * 0.016 >= 1 || talk[k] == most;
        }
        return out;
    }

    /**
     * When every word of the text was said. The text is the master; the list with the times may have gaps or end
     * early, and a time in it can be far off. @return seconds from the start, never going back; null = no times at all
     */
    private static double[] times(String[] tok, List<Llm.Word> words, List<Meeting.Window> ws, double[] end) {
        int n = tok.length, m = words.size();
        String[] x = new String[n], y = new String[m];
        for (int i = 0; i < n; i++) x[i] = LoopGuard.letters(tok[i]);
        for (int j = 0; j < m; j++) y[j] = LoopGuard.letters(words.get(j).text);
        int[][] same = new int[n + 1][m + 1];                         // the longest row of words that both have, from here on
        for (int i = n - 1; i >= 0; i--) for (int j = m - 1; j >= 0; j--)
            same[i][j] = !x[i].isEmpty() && x[i].equals(y[j]) ? same[i + 1][j + 1] + 1 : Math.max(same[i + 1][j], same[i][j + 1]);
        double[] at = new double[n];
        Arrays.fill(at, -1);
        for (int i = 0, j = 0; i < n && j < m; ) {
            if (!x[i].isEmpty() && x[i].equals(y[j])) { at[i++] = words.get(j).at <= end[end.length - 1] + 1 ? words.get(j).at : -1; j++; }
            else if (same[i + 1][j] >= same[i][j + 1]) i++;
            else j++;
        }
        inOrder(at);
        int last = n - 1;
        while (last >= 0 && at[last] < 0) last--;
        if (last < 0 && n > 0) return null;
        double talkEnds = 0;                                          // words without a time: spread them between their neighbours
        for (int k = 0; k < end.length; k++) if (ws.get(k).speechMs >= 1200) talkEnds = end[k];
        for (int i = 0, known = -1; i < n; i++) {
            if (at[i] >= 0) { known = i; continue; }
            if (i > last) { at[i] = at[last] + (i - last) * Math.max(0.1, Math.min(0.6, (talkEnds - at[last]) / (n - last))); continue; }
            int next = i;
            while (at[next] < 0) next++;
            at[i] = known < 0 ? Math.max(0, at[next] - 0.4 * (next - i)) : at[known] + (at[next] - at[known]) * (i - known) / (next - known);
        }
        return at;
    }

    /** Keep the longest run of times that never goes back; the others were wrong (-1 = unknown). */
    private static void inOrder(double[] at) {
        int n = at.length, best = -1;
        int[] len = new int[n], prev = new int[n];
        for (int i = 0; i < n; i++) {
            if (at[i] < 0) continue;
            len[i] = 1;
            prev[i] = -1;
            for (int j = Math.max(0, i - 400); j < i; j++) if (at[j] >= 0 && at[j] <= at[i] && len[j] + 1 > len[i]) { len[i] = len[j] + 1; prev[i] = j; }
            if (best < 0 || len[i] > len[best]) best = i;
        }
        boolean[] keep = new boolean[n];
        for (int i = best; i >= 0; i = prev[i]) keep[i] = true;
        for (int i = 0; i < n; i++) if (!keep[i]) at[i] = -1;
    }

    // ------------------------------------------------------------------ NVIDIA
    // This model is made for English. Hindi and Marathi come out right only close to the mic; from further away it
    // makes words up. Real words come out the same on a second, slightly different try, made-up ones don't:
    // so everything is transcribed twice, and what differs too much is marked as unsure.
    // The repeat penalty breaks most of this model's loops (measured: 1.1 also brings back the words after a loop).
    private static final double[] TEMPERATURE = {0, 0.4, 0.2}, PENALTY = {1.1, 1.15, 1.25};
    private static final double SURE = 0.6;

    private List<Meetings.Heard> nvidia(Llm llm, byte[] pcm, double talk, double seconds, List<Meeting.Window> ws, String lang) throws Exception {
        byte[] wav = wav(pcm);
        List<LoopGuard> good = new ArrayList<>();
        LoopGuard best = null;
        double same = 0;                                                                          // how much the two best tries agree
        for (int i = 0; i < TEMPERATURE.length; i++) {
            LoopGuard g = once(llm, wav, talk, seconds, lang, i);
            if (g.state == LoopGuard.BAD || g.text.isEmpty()) {
                if (i == 1 && good.isEmpty() && talk >= 0 && talk < 3) break;                     // hardly any talking: nothing to find
                continue;
            }
            for (LoopGuard o : good) {
                double x = LoopGuard.agreement(o.text, g.text);
                if (best == null || x > same) { best = whole(o) ? o : LoopGuard.better(o, g); same = x; }
            }
            good.add(g);
            // a third try only if one of the two was damaged (stuck, or far too little text)
            if (best != null && (same >= SURE || whole(good.get(0)) && whole(g))) break;
        }
        if (good.isEmpty() && seconds > 12 && (talk < 0 || talk > 3)) {                           // still stuck: each half on its own
            int cut = Speech.quietMiddle(pcm);
            StringBuilder both = new StringBuilder();
            for (byte[] half : new byte[][] {Arrays.copyOfRange(pcm, 0, cut), Arrays.copyOfRange(pcm, cut, pcm.length)}) {
                LoopGuard g = once(llm, wav(half), Speech.talkSeconds(half), half.length / 32000.0, lang, 0);
                if (g.state != LoopGuard.BAD && !g.text.isEmpty()) both.append(both.length() > 0 ? " " : "").append(g.text);
            }
            if (both.length() > 0) return all(ws, both.toString(), "unsure", NVIDIA);
        }
        if (good.isEmpty()) return all(ws, "", talk >= 0 && talk < 2 ? "silent" : "unclear", NVIDIA);
        // a door, a cough, a chair: ask whether anybody spoke at all before believing a few words
        if (talk < 2 && "NONE".equals(llm.clarity(wav, Gate.MEETING))) return all(ws, "", "silent", NVIDIA);
        boolean sure = best != null && same >= SURE && !best.thin;
        if (!sure && ws.get(0).asked > 1) return all(ws, "", "unclear", NVIDIA);                  // Google heard nothing there: these words are made up
        return all(ws, (best == null ? good.get(0) : best).text, !sure ? "unsure" : best.state == LoopGuard.OK ? "ok" : "repaired", NVIDIA);
    }

    private static boolean whole(LoopGuard g) { return g.state == LoopGuard.OK && !g.thin; }

    private LoopGuard once(Llm llm, byte[] wav, double talk, double seconds, String lang, int i) throws Exception {
        Llm.Result r = llm.listen(wav, lang, "", Gate.MEETING, TEMPERATURE[i], PENALTY[i], 2);
        if (!r.ok) throw later(r);
        LoopGuard g = LoopGuard.check(r.text, talk, seconds);
        if (g.state != LoopGuard.OK) setup.log("speech check: " + g.why + " (" + Math.round(seconds) + " s, try " + (i + 1) + ")", "info");
        return g;
    }
}
