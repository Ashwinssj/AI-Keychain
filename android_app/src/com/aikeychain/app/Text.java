package com.aikeychain.app;

import java.text.Normalizer;
import java.util.regex.Pattern;

/** Reply cleanup shared by the phone brain (port of phone_server/keychain/llm.py). */
final class Text {
    private Text() { }

    private static final Pattern THINK = Pattern.compile("(?is)<think>.*?</think>");
    private static final Pattern[] MD = {
        Pattern.compile("(?s)```.*?```"),
        Pattern.compile("\\*\\*(.+?)\\*\\*"),
        Pattern.compile("__(.+?)__"),
        Pattern.compile("(?<!\\w)\\*(?!\\s)(.+?)(?<!\\s)\\*(?!\\w)"),
        Pattern.compile("`([^`]*)`"),
        Pattern.compile("(?m)^\\s{0,3}#{1,6}\\s*"),
        Pattern.compile("(?m)^\\s*[*•]\\s+"),
        Pattern.compile("\\[(.+?)\\]\\((.+?)\\)"),
    };
    private static final String[] MD_REPL = {"", "$1", "$1", "$1", "$1", "", "- ", "$1"};

    static String cleanReply(String text) {
        String t = THINK.matcher(text == null ? "" : text).replaceAll("");
        for (int i = 0; i < MD.length; i++) t = MD[i].matcher(t).replaceAll(MD_REPL[i]);
        t = t.replaceAll("[ \\t]+", " ").replaceAll("\\n{3,}", "\n\n");
        return t.trim();
    }

    private static final String[][] ASCII = {
        {"‘", "'"}, {"’", "'"}, {"“", "\""}, {"”", "\""}, {"–", "-"}, {"—", "-"},
        {"…", "..."}, {"°", " deg"}, {"×", "x"}, {"→", "->"}, {"•", "-"}, {" ", " "},
        {"₹", "Rs "}, {"€", "EUR "}, {"£", "GBP "},
    };

    /** ASCII-only text for the OLED's built-in font. */
    static String oledSafe(String text, int limit) {
        String t = text == null ? "" : text;
        for (String[] m : ASCII) t = t.replace(m[0], m[1]);
        t = Normalizer.normalize(t, Normalizer.Form.NFKD).replaceAll("[^\\x20-\\x7e\\n]", "");
        t = t.replaceAll("\\n{2,}", "\n").trim();
        if (t.length() > limit) {
            String cut = t.substring(0, limit);
            int sp = cut.lastIndexOf(' ');
            if (sp > 0) cut = cut.substring(0, sp);
            t = cut.replaceAll("[,;:]+$", "") + "...";
        }
        return t;
    }

    static String oledSafe(String text) { return oledSafe(text, 700); }

    /** The speech model sometimes echoes the example sentences from its instructions on unclear audio. */
    static boolean isPromptEcho(String t) {
        String n = t == null ? "" : t.replaceAll("[\\s\\p{Punct}।?]+", "");
        return n.equals("नमस्तेआपकैसेहैं") || n.equals("नमस्कारतुम्हीकसेआहात") || n.equals("नमस्तेआपकैसेहैंनमस्कारतुम्हीकसेआहात");
    }

    /** Sentences the speech model is known to make up when it can't hear real words. */
    static boolean isStockInvention(String t, boolean borderlineAudio) {
        String n = (t == null ? "" : t).toLowerCase(java.util.Locale.US).replaceAll("[^\\p{L}\\p{M}\\p{N} ]", "").trim();     // "मंजूर है, okay" and "500, okay" are answers
        if (n.equals("the last thing that we need to do is to make a decision")) return true;
        if (!borderlineAudio) return false;
        return n.equals("thank you") || n.equals("thanks for watching") || n.equals("thank you for watching")
            || n.equals("thank you very much") || n.equals("okay") || n.equals("bye");
    }

    /** Share of the reference words heard correctly (1 - word error rate), 0..1. */
    static double wordAccuracy(String ref, String hyp) {
        String[] r = words(ref), h = words(hyp);
        if (r.length == 0) return 0;
        int[] d = new int[h.length + 1];
        for (int j = 0; j <= h.length; j++) d[j] = j;
        for (int i = 1; i <= r.length; i++) {
            int prev = d[0];
            d[0] = i;
            for (int j = 1; j <= h.length; j++) {
                int cur = Math.min(Math.min(d[j] + 1, d[j - 1] + 1), prev + (r[i - 1].equals(h[j - 1]) ? 0 : 1));
                prev = d[j];
                d[j] = cur;
            }
        }
        return Math.max(0, 1 - (double) d[h.length] / r.length);
    }

    private static String[] words(String t) {
        String n = (t == null ? "" : t).toLowerCase(java.util.Locale.ROOT)
            .replaceAll("[\\u0964\\u0965]", " ").replaceAll("[^\\p{L}\\p{M}\\p{N}\\s]", " ").trim();
        return n.isEmpty() ? new String[0] : n.split("\\s+");
    }

    // ------------------------------------------------------------------ languages
    static boolean hasDevanagari(String s) {
        if (s == null) return false;
        for (int i = 0; i < s.length(); i++) { char c = s.charAt(i); if (c >= 0x0900 && c <= 0x097F) return true; }
        return false;
    }

    /** Split an AI reply into {text, roman, lang}. Understands "LANG: hi" and "ROMAN: ..." lines. */
    static String[] parseReply(String raw, String fallbackLang) {
        String lang = null, roman = null;
        StringBuilder body = new StringBuilder();
        for (String line : (raw == null ? "" : raw).split("\n")) {
            String t = line.trim();
            // "LANG: en" on its own line, or glued to the answer ("LANG: enParis is...")
            java.util.regex.Matcher m = Pattern.compile("^(?i:lang(?:uage)?)\\s*[:=-]\\s*(?i:(en|hi|mr))(?=$|[^a-z])(.*)$").matcher(t);
            if (m.matches()) {
                lang = m.group(1).toLowerCase(java.util.Locale.US);
                String rest = m.group(2).replaceFirst("^[\\s.:-]+", "");
                if (rest.isEmpty()) continue;
                line = rest;
                t = rest;
            }
            if (t.toUpperCase(java.util.Locale.US).startsWith("ROMAN:")) { roman = t.substring(6).trim(); continue; }
            if (body.length() > 0) body.append('\n');
            body.append(line);
        }
        String text = body.toString().trim();
        if (lang == null) lang = hasDevanagari(text) ? ("mr".equals(fallbackLang) ? "mr" : "hi") : "en";
        if ((roman == null || roman.isEmpty()) && hasDevanagari(text)) roman = romanize(text);
        return new String[] {text, roman == null ? "" : roman, lang};
    }

    // Simple Devanagari -> Latin (for the OLED, which has no Indic font).
    private static final String[] VOWELS = new String[0x80], MATRAS = new String[0x80], CONS = new String[0x80];
    static {
        String[][] v = {{"05", "a"}, {"06", "aa"}, {"07", "i"}, {"08", "ee"}, {"09", "u"}, {"0A", "oo"}, {"0B", "ri"},
            {"0D", "e"}, {"0F", "e"}, {"10", "ai"}, {"11", "o"}, {"13", "o"}, {"14", "au"}};
        for (String[] x : v) VOWELS[Integer.parseInt(x[0], 16)] = x[1];
        String[][] mt = {{"3E", "aa"}, {"3F", "i"}, {"40", "ee"}, {"41", "u"}, {"42", "oo"}, {"43", "ri"}, {"45", "e"},
            {"47", "e"}, {"48", "ai"}, {"49", "o"}, {"4B", "o"}, {"4C", "au"}};
        for (String[] x : mt) MATRAS[Integer.parseInt(x[0], 16)] = x[1];
        String[][] c = {{"15", "k"}, {"16", "kh"}, {"17", "g"}, {"18", "gh"}, {"19", "n"}, {"1A", "ch"}, {"1B", "chh"},
            {"1C", "j"}, {"1D", "jh"}, {"1E", "n"}, {"1F", "t"}, {"20", "th"}, {"21", "d"}, {"22", "dh"}, {"23", "n"},
            {"24", "t"}, {"25", "th"}, {"26", "d"}, {"27", "dh"}, {"28", "n"}, {"2A", "p"}, {"2B", "ph"}, {"2C", "b"},
            {"2D", "bh"}, {"2E", "m"}, {"2F", "y"}, {"30", "r"}, {"32", "l"}, {"33", "l"}, {"35", "v"}, {"36", "sh"},
            {"37", "sh"}, {"38", "s"}, {"39", "h"}, {"58", "q"}, {"5B", "z"}, {"5C", "r"}, {"5D", "rh"}, {"5E", "f"}};
        for (String[] x : c) CONS[Integer.parseInt(x[0], 16)] = x[1];
    }

    static String romanize(String s) {
        StringBuilder o = new StringBuilder();
        int n = s.length();
        for (int i = 0; i < n; i++) {
            char ch = s.charAt(i);
            if (ch < 0x0900 || ch > 0x097F) { o.append(ch); continue; }
            int k = ch - 0x0900;
            if (k == 0x64 || k == 0x65) { o.append('.'); continue; }               // danda
            if (k >= 0x66 && k <= 0x6F) { o.append((char) ('0' + k - 0x66)); continue; }
            if (k == 0x02 || k == 0x01) { o.append('n'); continue; }              // anusvara / chandrabindu
            if (k == 0x03) { o.append('h'); continue; }                           // visarga
            if (VOWELS[k] != null) { o.append(VOWELS[k]); continue; }
            String cons = CONS[k];
            if (cons == null) continue;                                           // nukta etc.
            if (i + 1 < n && s.charAt(i + 1) == '़') {                       // consonant + nukta
                if (k == 0x1C) cons = "z"; else if (k == 0x2B) cons = "f"; else if (k == 0x21) cons = "r";
                i++;
            }
            o.append(cons);
            char next = i + 1 < n ? s.charAt(i + 1) : ' ';
            int nk = next - 0x0900;
            if (nk >= 0 && nk < 0x80 && MATRAS[nk] != null) { o.append(MATRAS[nk]); i++; }
            else if (next == '्') { i++; }                                    // virama: no vowel
            else if (nk >= 0 && nk < 0x80 && (CONS[nk] != null || nk == 0x02 || nk == 0x01 || nk == 0x03)) o.append('a');
            // word-final consonant: inherent "a" dropped (raam, not raama)
        }
        return o.toString();
    }
}
