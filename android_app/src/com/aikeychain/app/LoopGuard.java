package com.aikeychain.app;

import java.text.Normalizer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Looks at the text a speech model returned for a stretch of audio: can somebody have said this? On unclear or
 * distant speech these models get stuck ("काही काही काही ...", 145 times in a real meeting), talk about the audio
 * instead of writing it down, or answer in a language nobody spoke. A loop is cut down to its first copy and the
 * good text around it is kept; text that can't be speech is refused, so the audio is tried again another way.
 */
final class LoopGuard {
    static final int OK = 0, REPAIRED = 1, BAD = 2;
    static final String MARKS = "marks removed";       // the only thing wrong was formatting

    final int state, syllables;
    final String text, why;          // what can be used ("" when BAD); what was wrong
    final boolean thin;              // very little text for this much speech: another try may hear more

    private LoopGuard(int state, String text, String why, int syllables, boolean thin) {
        this.state = state; this.text = text; this.why = why; this.syllables = syllables; this.thin = thin;
    }

    private static LoopGuard bad(String why) { return new LoopGuard(BAD, "", why, 0, true); }

    /** The better of two attempts at the same audio. */
    static LoopGuard better(LoopGuard a, LoopGuard b) {
        if (a == null || a.state == BAD) return b == null ? a : b;
        if (b == null || b.state == BAD) return a;
        if (a.state == b.state) return b.syllables > a.syllables ? b : a;
        LoopGuard ok = a.state == OK ? a : b, fixed = ok == a ? b : a;
        return ok.syllables >= 0.7 * fixed.syllables ? ok : fixed;
    }

    /** @param speech seconds of talking in the audio (Speech.talkSeconds), seconds = its length; -1 = unknown */
    static LoopGuard check(String raw, double speech, double seconds) {
        String t = raw == null ? "" : raw.length() > 12000 ? raw.substring(0, 12000) : raw;
        List<String> notes = new ArrayList<>();

        if (speech > 4 && Text.isPromptEcho(t) || Text.isStockInvention(t, speech >= 0 && speech < 1.5)) return bad("a sentence the model makes up");
        String plain = markup(t);
        if (!plain.equals(t)) notes.add(MARKS);
        Words w = new Words(plain);
        if (w.n == 0) return notes.isEmpty() && speech < 6 ? new LoopGuard(OK, "", "", 0, false) : bad("no words");

        // letters of a language nobody speaks here
        int letters = 0, foreign = 0;
        boolean[] gone = new boolean[w.n];
        boolean aboutVideos = aboutVideos(w);
        for (int i = 0; i < w.n; i++) {
            for (int x = w.from[i]; x < w.to[i]; x++) {
                char c = w.t.charAt(x);
                if (!Character.isLetter(c)) continue;
                letters++;
                Character.UnicodeScript s = Character.UnicodeScript.of(c);
                if (s != Character.UnicodeScript.LATIN && s != Character.UnicodeScript.DEVANAGARI && s != Character.UnicodeScript.COMMON) { foreign++; gone[i] = true; }
            }
        }
        if (foreign >= 0.3 * letters && foreign > 0) return bad("another script");
        if (foreign > 0) { w = w.without(gone); notes.add("another script"); }

        // the model talking about the audio, repeating its instructions, video endings
        gone = new boolean[w.n];
        boolean[] maybe = new boolean[w.n];
        int flagged = 0, perhaps = 0;
        for (int a = 0; a < w.n; ) {
            int b = a + 1;
            while (b < w.n && !w.start[b]) b++;
            int own = madeUp(w, a, b);
            if (own == 2 || !aboutVideos && videoEnding(w, a, b)) { Arrays.fill(gone, a, b, true); flagged += b - a; }
            else if (own == 1) { Arrays.fill(maybe, a, b, true); perhaps += b - a; }
            a = b;
        }
        if (perhaps > 0 && (speech >= 0 || t.indexOf('?') < 0) && (flagged + perhaps) * 2 >= w.n) {      // in the chat "Can you transcribe the audio?" is a question
            for (int i = 0; i < w.n; i++) gone[i] |= maybe[i];
            flagged += perhaps;
        }
        if (flagged > 0) {
            if (flagged * 2 >= w.n || w.n - flagged < 3) return bad("talk about the audio");
            w = w.without(gone);
            notes.add("talk about the audio");
        }
        if (otherLanguage(w)) return bad("another language");

        // loops: inside a word, the same words again and again, phrases that change a little each time
        String squeezed = squeeze(w);
        if (!squeezed.equals(w.t)) {
            notes.add("letters repeated");
            w = new Words(squeezed);
            if (w.n == 0) return bad("only repeated letters");
        }
        gone = new boolean[w.n];
        boolean[] inLoop = new boolean[w.n];
        int biggest = exactLoops(w, gone, inLoop);
        boolean near = nearLoops(w, gone, inLoop, speech), looped = biggest > 0 || near;
        if (looped) {
            int outside = 0, left = 0;
            for (int i = 0; i < w.n; i++) { if (!inLoop[i]) outside++; if (!gone[i]) left += syllables(w.key[i]); }
            notes.add("repeats");
            // nothing but the loop: the repeated words themselves are not to be trusted, unless it was a whole sentence
            boolean sentence = !near && biggest >= SENTENCE && w.n <= 4.5 * biggest;
            if (outside < 4 && !sentence && !(speech > 0 && left >= 1.5 * speech)) return bad("only a repeat");
            w = w.without(gone);
        }
        Set<String> different = new HashSet<>(Arrays.asList(w.key));
        boolean numbers = true;
        for (boolean x : w.num) numbers &= x;
        if (w.n >= (speech < 0 ? 8 : 4) && different.size() == 1 && !(numbers && w.n <= 12) && !(speech >= 0 && speech <= 0.8 * w.n)) return bad("one word only");
        if (!numbers && (w.n >= 12 && different.size() < 0.24 * w.n || w.n >= 60 && different.size() < 0.30 * w.n)) return bad("hardly any different words");

        // more, or far less, than anybody can say in that time
        int syl = 0;
        for (String k : w.key) syl += syllables(k);
        if (speech >= 0 && speech < 0.1) return bad("nobody spoke");
        if (speech >= 0 && syl > 14 * (speech + 1) || seconds > 0 && syl > 10 * seconds) return bad("too much text");
        if (speech >= 6 && syl < 0.3 * speech) return bad("too little text");
        boolean thin = speech >= 6 && syl < (looped ? 3 : 1.5) * speech;
        String out = w.t.replaceAll("[ \\t\\u00a0]+", " ").replaceAll(" +([,.?!;:।])", "$1").replaceAll("\\s*\\n\\s*", "\n").trim();
        return new LoopGuard(notes.isEmpty() ? OK : REPAIRED, out, android.text.TextUtils.join(", ", notes), syl, thin);
    }

    // ------------------------------------------------------------------ do two tries say the same?
    /** 0..1: how many words two transcripts of the same audio share. What was really said comes out the same again, made-up text doesn't. */
    static double agreement(String a, String b) {
        String[][] x = sounds(a), y = sounds(b);
        if (x.length == 0 || y.length == 0) return 0;
        int[] before = new int[y.length + 1];
        for (String[] w : x) {
            int[] now = new int[y.length + 1];
            for (int j = 0; j < y.length; j++) now[j + 1] = Math.max(Math.max(before[j + 1], now[j]), before[j] + (alike(w, y[j]) ? 1 : 0));
            before = now;
        }
        return before[y.length] / (double) Math.max(x.length, y.length);
    }

    private static String[][] sounds(String t) {
        Words w = new Words(t);
        String[][] out = new String[w.n][];
        for (int i = 0; i < w.n; i++) out[i] = sound(w.key[i]);
        return out;
    }

    /** How a word sounds, roughly: {consonants, all}. The same for "machine" and "मशीन", for हफ़्ते and हफ्ते. */
    private static String[] sound(String key) {
        String w = (Text.hasDevanagari(key) ? Text.romanize(key) : key).replace("tion", "sn").replace("sch", "sk").replace("sh", "s");
        boolean ch = w.contains("ch");
        w = w.replace("chi", "si").replace("ch", "c").replace("ck", "k").replace("ph", "f").replace("th", "t").replace("wh", "v").replace("w", "v")
            .replace("x", "ks").replace("qu", "kv").replace("q", "k").replace("z", "j").replace("ee", "i").replace("oo", "u").replace("gh", "g")
            .replaceAll("c(?=[eiy])", "s");
        if (!ch) w = w.replace("c", "k");
        w = w.replaceAll("(.)\\1+", "$1");
        return new String[] {(w.isEmpty() ? "" : w.charAt(0) + w.substring(1).replaceAll("[aeiouyh]", "")).replaceAll("(.)\\1+", "$1"), w};
    }

    private static boolean alike(String[] a, String[] b) {
        return a[1].equals(b[1]) || a[0].length() > 1 && a[0].equals(b[0]) || Phone.similarity(a[1], b[1]) >= 0.75;
    }

    // ------------------------------------------------------------------ words
    private static final Pattern WORD = Pattern.compile("[\\p{L}\\p{M}\\p{N}][\\p{L}\\p{M}\\p{N}'’\\u200c\\u200d]*");

    private static final class Words {
        final String t;
        final int n;
        final int[] from, to;
        final String[] key;             // one spelling per word for comparing
        final boolean[] start, num;     // begins a sentence; is a number

        Words(String t) {
            this.t = t;
            List<int[]> at = new ArrayList<>();
            Matcher m = WORD.matcher(t);
            while (m.find()) at.add(new int[] {m.start(), m.end()});
            n = at.size();
            from = new int[n]; to = new int[n]; key = new String[n]; start = new boolean[n]; num = new boolean[n];
            for (int i = 0; i < n; i++) {
                from[i] = at.get(i)[0];
                to[i] = at.get(i)[1];
                key[i] = key(t.substring(from[i], to[i]));
                num[i] = key[i].matches("[0-9]+") || NUMBERS.contains(key[i]);
                start[i] = i == 0 || SENTENCE_END.matcher(t.substring(to[i - 1], from[i])).find();
            }
        }

        Words without(boolean[] gone) {
            StringBuilder o = new StringBuilder();
            int pos = 0;
            for (int i = 0; i < n; i++) {
                if (!gone[i]) continue;
                o.append(t, pos, from[i]);
                while (i + 1 < n && gone[i + 1]) i++;
                pos = i + 1 < n ? from[i + 1] : t.length();
                if (pos == t.length() && o.length() > 0) {               // the end is gone: close the sentence
                    while (o.length() > 0 && " ,;:-\n".indexOf(o.charAt(o.length() - 1)) >= 0) o.setLength(o.length() - 1);
                }
            }
            return new Words(o.append(t.substring(pos)).toString());
        }
    }

    private static final Pattern SENTENCE_END = Pattern.compile("[.?!।॥\\n]");

    /** Lower case, no accents, no nukta, one kind of nasal dot, 0-9 for ०-९. */
    private static String key(String word) {
        String s = Normalizer.normalize(word.toLowerCase(Locale.ROOT), Normalizer.Form.NFD);
        StringBuilder o = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c >= 0x0300 && c <= 0x036f || c == 0x093c || c == 0x200c || c == 0x200d || c == '\'' || c == '’') continue;
            o.append(c == 0x0901 ? (char) 0x0902 : c >= 0x0966 && c <= 0x096f ? (char) ('0' + c - 0x0966) : c);
        }
        return o.toString();
    }

    private static Set<String> set(String words) { return new HashSet<>(Arrays.asList(words.split("[ |]+"))); }

    /** The spoken syllables of a whole text. */
    static int spoken(String text) {
        int n = 0;
        for (String k : new Words(text == null ? "" : text).key) n += syllables(k);
        return n;
    }

    /** A word without case, accents and punctuation. */
    static String letters(String word) {
        StringBuilder o = new StringBuilder();
        for (String k : new Words(word).key) o.append(k);
        return o.toString();
    }

    /** Spoken syllables: vowel groups in Latin letters, sounded consonants and vowels in Devanagari. */
    static int syllables(String key) {
        int n = 0, digits = 0;
        boolean vowel = false, bare = false;
        for (int i = 0; i < key.length(); i++) {
            char c = key.charAt(i);
            if (c >= '0' && c <= '9') { digits++; continue; }
            if (c < 0x0900) {
                boolean v = "aeiouy".indexOf(c) >= 0;
                if (v && !vowel) n++;
                vowel = v;
                bare = false;
                continue;
            }
            vowel = false;
            if (c >= 0x0905 && c <= 0x0914) { n++; bare = false; }
            else if (c >= 0x0915 && c <= 0x0939) { n++; bare = true; }
            else if (c == 0x094d) { if (bare) n--; bare = false; }
            else bare = false;
        }
        if (bare && n > 1) n--;                                              // कमल = ka-mal
        return Math.max(n, key.length() > digits ? 1 : 0) + digits;
    }

    // ------------------------------------------------------------------ loops
    private static final int MAX_PERIOD = 120, SENTENCE = 6;

    /** The same 1..120 words again and again. Everything after the first copy is marked. @return words in the longest loop's unit, 0 = none */
    private static int exactLoops(Words w, boolean[] gone, boolean[] inLoop) {
        String[] k = w.key;
        int n = w.n, unit = 0, longest = 0;
        for (int p = 1; p <= MAX_PERIOD && p < n; p++) {
            int i = 0;
            while (i + p < n) {
                if (!k[i].equals(k[i + p])) { i++; continue; }
                int j = i;
                while (j + p < n && k[j].equals(k[j + p])) j++;
                int end = j + p;
                boolean done = true;
                for (int x = i; x < end && done; x++) done = inLoop[x];
                if (!done && isLoop(w, i, end, p)) {
                    int c = i + p;                                           // the cut: a sentence start inside the second copy, if there is one
                    for (int x = i + p; x < Math.min(i + 2 * p, end); x++) if (w.start[x]) { c = x; break; }
                    int stop = brokenOff(w, end, p) ? n : c + (end - c) / p * p;
                    Arrays.fill(gone, c, stop, true);
                    Arrays.fill(inLoop, i, Math.max(end, stop), true);
                    if (end - i > longest) { longest = end - i; unit = p; }
                }
                i = j + 1;
            }
        }
        return unit;
    }

    /** How often may this be said in a row? A plain word 4 times, yes / no / ok 6 times, a phrase 4 times, a sentence twice. */
    private static boolean isLoop(Words w, int a, int end, int p) {
        int size = end - a;
        for (int q = 1; q < p; q++) {                                        // "ok ok" was already judged as "ok"
            boolean same = p % q == 0;
            for (int x = a; x < a + p - q && same; x++) same = w.key[x].equals(w.key[x + q]);
            if (same) return false;
        }
        boolean numbers = true, cut = brokenOff(w, end, p);
        for (int x = a; x < a + p; x++) numbers &= w.num[x];
        if (numbers) return size > 12 && (p < 4 || size >= 3 * p);           // phone numbers are read out twice
        if (p == 1) return size > (CHATTER.contains(w.key[a]) ? 6 : 4);
        if (p < SENTENCE) return size / p > 4 || size > 4 * p && cut;
        return size >= (p >= 20 ? 1.9 : cut ? 2.5 : 3) * p;
    }

    /** The loop runs to the end of the text, except for one last word that was cut in the middle. */
    private static boolean brokenOff(Words w, int end, int p) {
        return end == w.n || end == w.n - 1 && end >= p && w.key[end - p].startsWith(w.key[end]);
    }

    /** "I'll go to Pune tomorrow, I'll go to Mumbai tomorrow, I'll go to ...": the same groups of three words keep coming back. */
    private static boolean nearLoops(Words w, boolean[] gone, boolean[] inLoop, double speech) {
        int syl = 0;
        for (String x : w.key) syl += syllables(x);
        boolean calm = speech > 0 && syl <= 8 * speech;                      // no more than people can say in that time
        boolean found = false;
        while (true) {
            int m = 0;
            int[] live = new int[w.n];
            for (int i = 0; i < w.n; i++) if (!gone[i]) live[m++] = i;
            if (m < 18) return found;
            String[] k = new String[m];
            for (int x = 0; x < m; x++) k[x] = w.num[live[x]] ? "#" : w.key[live[x]];
            boolean[] seen = new boolean[m];
            int[] dist = new int[m];
            Map<String, Integer> last = new HashMap<>();
            for (int x = 0; x + 2 < m; x++) {
                String g = k[x] + ' ' + k[x + 1] + ' ' + k[x + 2];
                if (g.equals("# # #")) continue;
                Integer before = last.put(g, x);
                if (before != null && x - before <= 40) { seen[x] = seen[x + 1] = seen[x + 2] = true; dist[x] = x - before; }
            }
            int best = 0, cur = 0, a = 0, from = 0, to = 0;                  // the stretch with the most words that were there before
            for (int x = 0; x < m; x++) {
                cur += seen[x] ? 1 : -2;
                if (cur <= 0) { cur = 0; a = x + 1; }
                else if (cur > best) { best = cur; from = a; to = x + 1; }
            }
            if (to - from < 18) return found;
            int[] d = Arrays.copyOfRange(dist, from, to);
            Arrays.sort(d);
            int zero = 0;
            while (zero < d.length && d[zero] == 0) zero++;
            if (zero == d.length) return found;
            int period = d[zero + (d.length - zero) / 2];
            while (from > period && (from - 1 == period || k[from - 1].equals(k[from - 1 - period]) || k[from - 2].equals(k[from - 2 - period]))) from--;
            int size = to - from, fresh = 0, counts = 0, numbers = 0;
            Set<String> before = new HashSet<>();
            for (int x = 0; x < to; x++) {
                boolean first = before.add(w.key[live[x]]);
                if (x < from) continue;
                if (first) { if (w.num[live[x]]) counts++; else fresh++; }
                if (w.num[live[x]]) numbers++;
            }
            if (numbers * 2 >= size) return found;
            // "test case 1 pass, test case 2 pass, test case 3 fail, ...", "flat 101 paid, flat 102 not paid, ...": read from a sheet
            int differs = 0;
            for (int x = from + period; x < to; x++) if (!k[x].equals("#") && !k[x].equals(k[x - period])) differs++;
            if (counts >= 0.05 * size && (differs >= 2 || calm && counts >= 0.8 * size / period)) return found;
            // a real list ("one copy to Rahul, one copy to Priya ...") brings a new word each time
            double least = fresh >= 0.2 * size ? 12 : fresh >= 0.05 * size ? 7 : counts >= 0.05 * size ? 12 : 5;
            if (1 + (double) size / period < least) return found;
            int c = from;
            for (int x = from; x < Math.min(from + period, to); x++) if (w.start[live[x]]) { c = x; break; }
            for (int x = c; x < to; x++) gone[live[x]] = true;
            for (int x = Math.max(0, from - period); x < to; x++) inLoop[live[x]] = true;
            found = true;
        }
    }

    private static final Pattern IN_WORD = Pattern.compile("(.{1,12}?)\\1{4,}");

    /** "hahahahahaha", "soooooooo", "0000000000000": loops inside a word. */
    private static String squeeze(Words w) {
        StringBuilder o = new StringBuilder();
        int pos = 0;
        for (int i = 0; i < w.n; i++) {
            if (w.to[i] - w.from[i] < 8) continue;
            String s = w.t.substring(w.from[i], w.to[i]);
            Matcher m = IN_WORD.matcher(s.length() > 300 ? s.substring(0, 300) : s);
            int need = 10;
            while (m.find()) {
                String unit = m.group(1);
                need = unit.length() > 1 ? 10 : Character.isDigit(unit.charAt(0)) ? 12 : 8;
                if (m.end() - m.start() < need) continue;
                o.append(w.t, pos, w.from[i]);
                if (m.end() - m.start() < 0.8 * s.length() || unit.length() == 1 && m.start() > 0)
                    o.append(s, 0, m.start()).append(unit).append(s.length() > 300 ? "" : s.substring(m.end()));
                pos = w.to[i];
                break;
            }
        }
        return pos == 0 ? w.t : o.append(w.t.substring(pos)).toString();
    }

    // ------------------------------------------------------------------ things nobody said
    private static final Pattern TAG = Pattern.compile("<[^<>]{1,40}>|\\[([^\\[\\]]{1,40})\\]|\\(([^()]{1,40})\\)|\\*([^*]{1,40})\\*");

    /** Special tokens, [Music], (inaudible), notes, long rows of dots. */
    private static String markup(String t) {
        Matcher m = TAG.matcher(t);
        StringBuffer o = new StringBuffer();
        while (m.find()) {
            String in = m.group(1) != null ? m.group(1) : m.group(2) != null ? m.group(2) : m.group(3);
            boolean tag = true;
            if (in != null && !TIMES.matcher(in).matches()) {
                Matcher x = WORD.matcher(in);
                while (x.find()) tag &= TAGS.contains(key(x.group()));
            }
            m.appendReplacement(o, tag ? " " : Matcher.quoteReplacement(m.group()));
        }
        String s = CODES.matcher(m.appendTail(o).toString()).replaceAll(" ").replaceAll("(?i)(^|[\\s.])speaker ?\\d{1,2} ?:", "$1 ").replace("&nbsp;", " ").replaceAll("[♩♪♫♬\\ufffd]", " ").replaceAll("(?:[.,!?_=*~…।-] ?){8,}", ". ");
        return PREFACE.matcher(s).replaceFirst("");
    }

    private static final Pattern TIMES = Pattern.compile("[\\d\\s:.,>-]*\\d:\\d[\\d\\s:.,>-]*"),            // [00:00 - 00:05]
        CODES = Pattern.compile("\\d{1,2}:\\d{2}(?::\\d{2})?(?:[.,]\\d{3})?\\s*-->\\s*\\d{1,2}:\\d{2}(?::\\d{2})?(?:[.,]\\d{3})?|(?:\\b\\d{1,2}:\\d{2}\\s+){6,}(?:\\d{1,2}:\\d{2})?");
    private static final Pattern PREFACE = Pattern.compile("(?i)^\\W*(?:(?:sure|okay|ok|of course)\\W+)?(?:here(?:'s|’s| is) )?(?:the |a )?"
        + "(?:exact |audio )?(?:transcri(?:pt|ption|bed)|प्रतिलेखन?|ट्रा(?:ं|न्)सक्रिप्ट|ट्रा(?:ं|न्)सक्रिप्शन|लिप्यंतरण)[^:\\n]{0,40}[:\\n]\\s*");

    /** 2 = the model talks about the audio or repeats its instructions, 1 = it may, but people say such things too, 0 = no. */
    private static int madeUp(Words w, int a, int b) {
        StringBuilder sb = new StringBuilder(" ");
        for (int i = a; i < b; i++) sb.append(w.key[i]).append(' ');
        String s = sb.toString();
        for (String p : NEVER_SAID) if (s.contains(" " + p + " ")) return 2;
        if (b - a <= 25 && DESCRIBES.matcher(s).find() || (a == 0 || b == w.n) && b - a < w.n && ABOUT_SPEAKER.matcher(s).find()) return 2;
        for (String p : AT_START) if (s.startsWith(" " + p + " ")) return a == 0 ? 2 : 1;
        if (b - a > 15) return 0;                                            // a long text without full stops: somebody talks about something
        if (b - a <= 8) for (String p : NOTHING) if (s.contains(" " + p + " ")) return 1;
        for (String p : MAY_BE_SAID) if (s.contains(" " + p + " ")) return 1;
        for (String p : MAY_START) if (s.startsWith(" " + p + " ")) return 1;
        return 0;
    }

    private static String[] list(String s) {
        String[] a = s.split("\\|");
        for (int i = 0; i < a.length; i++) {
            StringBuilder o = new StringBuilder();
            for (String x : a[i].trim().split(" +")) o.append(o.length() > 0 ? " " : "").append(key(x));
            a[i] = o.toString();
        }
        return a;
    }

    private static final String[] NEVER_SAID = list("you are a speech to text engine|समुदाय द्वारा उपशीर्षक|as an ai language model|as an ai i|as an ai assistant i|i am an ai language|im an ai language|i am an ai model|im an ai model|i am an ai assistant and|im an ai assistant and|i am an ai and i|im an ai and i|i am an ai and cannot|im an ai and cannot|i am an ai i|im an ai i|ai language model i|language model i cannot|"
        + "the audio you provided|the provided audio|please provide the audio|please provide an audio|please upload the audio|"
        + "the user wants me to|the user is asking me to|the user asked me to transcribe|the user has provided an audio|the user has provided the audio|the user has provided a recording|"
        + "output only the exact|english words may stay in english|names the speaker may say|spell it exactly like that|never write a name that|"
        + "नमस्ते आप कैसे हैं नमस्कार तुम्ही कसे आहात");
    /** "The audio contains a conversation between two men": a description, not a transcript. "The audio contains wind noise" can be said. */
    private static final Pattern DESCRIBES = Pattern.compile(" (?:the|this) (?:audio|recording|clip|audio clip|audio file|audio recording) (?:contains|features|consists of|includes|has|is) "
        + "(?:(?:a|an|the|only|just|some|one|two|three|several|multiple|short|brief|long|single|male|female|clear|human|spoken|hindi|marathi|english|indian) )*"
        + "(?:(?:conversation|discussion|speech|dialogue|monologue|voice|voices|recording|clip|mix|mixture) |(?:silence|silent) (?:$|and |with |or )"
        // not "the recording has a man near the gate at two in the night"
        + "|(?:person|persons|man|men|woman|women|speaker|speakers|people|someone) (?:$|(?:\\S+ ){0,3}(?:speaking|talking|saying|discussing|describing|explaining|conversing|having|in hindi|in marathi|in english) ))"
        + "|ऑडियो में (?:एक |दो |कुछ )*(?:व्यक्ति|पुरुष|महिला|आदमी|लोग|बातचीत) |ऑडिओमध्ये (?:एक |दोन |काही )*(?:व्यक्ती|पुरुष|महिला|माणूस|लोक|संभाषण) ");
    /** As the first or the last sentence: the model's remark about what it wrote down. */
    private static final Pattern ABOUT_SPEAKER = Pattern.compile("^ (?:the speakers?|a (?:male|female) speaker) (?:is|are) (?:speaking|talking) (?:in|about) ");
    private static final String[] AT_START = list("the audio does not contain|the audio doesnt contain|let me transcribe|okay let me transcribe|we need to transcribe the audio|उपशीर्षक|subtitles by|captions by|transcribed by|translated by|यह ऑडियो एक");
    // In a real meeting about an app or a video call these are normal sentences. They count only when hardly anything else was heard.
    private static final String[] MAY_BE_SAID = list("cannot transcribe|cant transcribe|unable to transcribe|not able to transcribe|transcribe this audio|transcribe the audio|cannot process audio|"
        + "transcription of the audio|transcript of the audio|no speech detected|no clear speech|no discernible speech|no intelligible speech|no audible speech|"
        + "no spoken words|cannot understand the audio|unable to understand the audio|speech to text engine|audio is in a language|language that i cannot|language i cannot|output nothing|"
        + "in latin letters|devanagari script|to transcribe the audio|too quiet to transcribe|no transcription available|provide a transcript|hear any speech|the audio appears to be|the audio seems to be|"
        + "background noise in the audio|the audio is unclear|the audio is in hindi|the audio is in marathi|the audio is in english|cant assist with that|cannot assist with that|cant help with that|"
        + "ऑडियो को समझ नहीं|ऑडियो में कोई आवाज़|ऑडिओमध्ये कोणताही|"
        + "ऑडियो को ट्रांसक्राइब|ऑडियो ट्रांसक्राइब|ट्रांसक्राइब नहीं कर|ट्रांसक्राइब करने में असमर्थ|ऑडियो में कोई स्पष्ट|ऑडियो में कोई भाषण|कोई स्पष्ट भाषण|"
        + "ऑडियो फ़ाइल को सुन|ऑडियो सुन नहीं सकता|वक्ता कह रहा है|वक्ता कह रही है|वक्ता बोल रहा है|"
        + "ऑडिओ ट्रान्सक्राइब|ऑडिओ ट्रांसक्राइब|ट्रान्सक्राइब करू शकत|ऑडिओमध्ये कोणतेही|ऑडिओमध्ये स्पष्ट|स्पष्ट भाषण नाही|ऑडिओ ऐकू शकत नाही|वक्ता म्हणत आहे|वक्ता सांगत आहे|वक्ता बोलत आहे");
    /** Only as a short sentence: "There is no speech from the chairman this time, only the prize distribution" is news. */
    private static final String[] NOTHING = list("there is no speech|no speech|कोई भाषण नहीं|कोणतेही भाषण नाही");
    private static final String[] MAY_START = list("the speaker is speaking|the speaker is talking|the speaker is saying|the speaker says|"
        + "the speaker talks|the speaker mentions|the speaker discusses|a man is speaking|a man is talking|a woman is speaking|a woman is talking|a person is speaking|a person is talking|"
        + "a male speaker|a female speaker|a male voice|a female voice|two people are talking|two people are speaking|multiple people are talking|multiple people are speaking|multiple speakers|"
        + "the speech is in|the conversation is about|the conversation is in|एक व्यक्ति बोल रहा है|एक व्यक्ति हिंदी में|एक आदमी बोल रहा है|एक महिला बोल रही है|एक पुरुष बोल रहा है|"
        + "एक व्यक्ती बोलत आहे|एक व्यक्ती मराठीत|एक पुरुष बोलत आहे|एक महिला बोलत आहे");
    /** The endings of internet videos these models were trained on ("thank you for watching", "चैनल को सब्सक्राइब करें"). */
    private static boolean videoEnding(Words w, int a, int b) {
        String ideas = "";
        for (int i = a; i < b; i++) {
            String d = idea(w.key[i]);
            if (d.isEmpty() && !FILL.contains(w.key[i])) return false;       // it says something else as well
            ideas += d;
        }
        return ideas.contains("W") && ideas.contains("T") || ideas.contains("S") || ideas.contains("V") && ideas.contains("N")
            || ideas.contains("L") && (ideas.contains("H") || ideas.contains("B"));
    }

    /** Do the people really talk about videos or a channel? Then "subscribe to our channel" was said. */
    private static boolean aboutVideos(Words w) {
        for (int a = 0; a < w.n; ) {
            int b = a + 1;
            while (b < w.n && !w.start[b]) b++;
            if (!videoEnding(w, a, b)) for (int i = a; i < b; i++) if ("SCV".contains(idea(w.key[i])) && !idea(w.key[i]).isEmpty()) return true;
            a = b;
        }
        return false;
    }

    private static final Pattern[] IDEAS = {Pattern.compile("subscrib.*|सब.*क्र[ाी]?इब.*|सब.*क्राईब.*"), Pattern.compile("channels?|(चैनल|चॅनल|चॅनेल|चैनेल|चेनल).*"),
        Pattern.compile("videos?|(वीडियो|विडियो|विडिओ|व्हिडिओ|व्हिडीओ|वीडिओ).*"), Pattern.compile("watching|देखने|पाहिल्याबद्दल|बघितल्याबद्दल"),
        Pattern.compile("thanks?|धन्यवाद|शुक्रिया|आभारी?"), Pattern.compile("like|लाइक|लाईक"), Pattern.compile("share|शेयर|शेअर"), Pattern.compile("bell|बेल"),
        Pattern.compile("next|अगले|अगली|पुढच्या|पुढील")};
    private static String idea(String k) {
        for (int i = 0; i < IDEAS.length; i++) if (IDEAS[i].matcher(k).matches()) return "SCVWTLHBN".substring(i, i + 1);
        return "";
    }
    private static final Set<String> FILL = set("you for and to my our the this please kindly dont do not forget hit press click icon button so much very see ill i will we well in one until till then all if "
        + "enjoyed it more guys friends everyone hope again time bye on up your support be sure make also a notification notifications turn everybody meet have day great "
        + "के लिए को करें करे कीजिए कर दें दीजिए और मेरे मेरी हमारे अपने इस यह ये हमारी आप सभी का की बहुत मिलते हैं है में तब तक फिर न ना भूलें भूले करना मत भूलना भूलिए "
        + "जरूर आइकन बटन दबाएं दबा दोस्तों आपका पसंद आया हो तो अगर नोटिफिकेशन अभी पर से "
        + "आमच्या माझ्या करा करायला विसरू नका आणि व हा या तुमचे तुमचा आपले आपला सर्वांचे खूप भेटू भेटूया आवडला आवडल्यास असेल तर नक्की मनापासून सगळ्यांचे मित्रांनो पुन्हा");
    private static final Set<String> TAGS = set("music applause laughter laughs laughing noise silence silent inaudible unintelligible indistinct unclear background crosstalk blank pause sigh cough coughing "
        + "speaking speaks speech talking chatter foreign language hindi marathi english in a the of no person man woman people beep static sound audio end start "
        + "संगीत तालियां तालिया हंसी मौन अस्पष्ट शोर टाळ्या हशा शांतता");
    private static final Set<String> CHATTER = set("yes yeah yep ya no nope ok okay right hello hey bye hmm hm mm mhm uh um oh ah ha haha la wow please sorry thanks good nice sure done come go wait stop "
        + "haan han haa nahi nahin na ji are arey accha achha acha theek thik bas chalo ho nako bara baru bar hoy "
        + "हां हा हं हम्म नहीं ना न जी अरे अच्छा ठीक बस चलो चला हो होय नाही नको अहो बर बरं वा वाह हैलो हॅलो हेलो ओके अं सही रुको थांबा");
    private static final Set<String> NUMBERS = set("zero one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty thirty "
        + "forty fifty sixty seventy eighty ninety hundred thousand lakh crore double triple "
        + "शून्य जीरो झिरो एक दो तीन चार पांच छह छः छे सात आठ नौ दस ग्यारह बारह तेरह चौदह पंद्रह सोलह सत्रह अठारह उन्नीस बीस डबल ट्रिपल "
        + "दोन पाच सहा नऊ दहा अकरा बारा तेरा चौदा पंधरा सोळा सतरा अठरा एकोणीस वीस वन टू थ्री फोर फाइव फाईव सिक्स सेवन एट नाइन नाईन सौ हजार लाख करोड शंभर शे कोटी "
        + "ek do teen char paanch panch chhe chhah saat sat aath nau das don paach saha daha");
    // small words of languages nobody speaks here. None of them may be a word, a name or a short form that is used here, also not in
    // Latin letters: EST, IST, nos (numbers), Uma, Dan, sono(graphy), kami (less), anda (egg), der (late), मलाई, हामी had to go
    private static final Set<String> ELSEWHERE = set("los las pero porque gracias muy este vemos nosotros usted ustedes tambien cuando donde entonces proxima olviden "
        + "vous nous dans avec une mais tres merci etre cette sont alors votre notre leur suis comme remercie bientot | ich nicht und dem eine einen wir auch aber haben werden danke vielen "
        + "nao voce voces isso muito obrigado obrigada entao mais fazer gente foi | questo questa della delle grazie perche anche molto quando allora "
        + "yang tidak dengan untuk adalah akan terima kasih juga karena dalam mereka atau sudah menonton jumpa berikutnya | icin cok degil evet tesekkur ederim gibi | het een niet zijn voor ook wij hebben bedankt deze "
        + "asante kwa kwenye kutazama tafadhali tutaonana | छन् छौं हुन्छ हुनुहुन्छ सक्नुहुन्छ थियो गर्नुहोस् गर्न गर्नु गर्नेछौं भएको तपाईं तपाईंको तपाईंले पनि गरेको भने आफ्नो");

    private static boolean otherLanguage(Words w) {
        int hits = 0, words = 0;
        for (int i = 0; i < w.n; i++) if (!w.num[i]) { words++; if (ELSEWHERE.contains(w.key[i])) hits++; }
        return hits >= 3 && hits >= 0.2 * words;
    }
}
