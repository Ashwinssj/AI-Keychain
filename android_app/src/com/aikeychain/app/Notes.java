package com.aikeychain.app;

import org.json.JSONArray;
import org.json.JSONObject;

/** Reads the notes the AI wrote as JSON, also when the answer is wrapped in text or was cut off in the middle. */
final class Notes {
    private Notes() { }

    /** @return {title, summary, key_points[], decisions[], action_items[], oled, language}, or null if there are no notes in it. */
    static JSONObject parse(String answer) {
        if (answer == null) return null;
        JSONObject raw = null;
        int z = answer.lastIndexOf('}'), tries = 0;            // the first bracket may belong to a remark: "I'll write {title, summary}:"
        for (int a = answer.indexOf('{'); a >= 0 && !isNotes(raw) && tries < 20; a = answer.indexOf('{', a + 1), tries++) {
            raw = z > a ? read(answer.substring(a, z + 1)) : null;
            if (!isNotes(raw)) raw = read(close(answer.substring(a)));
        }
        if (!isNotes(raw)) return null;
        JSONObject o = new JSONObject();
        try {
            String summary = raw.optString("summary").trim(), title = raw.optString("title").trim();
            JSONArray points = strings(raw.opt("key_points"));
            if (summary.isEmpty() && points.length() == 0) return null;
            o.put("title", title).put("summary", summary).put("key_points", points)
                .put("decisions", strings(raw.opt("decisions"))).put("action_items", strings(raw.opt("action_items")))
                .put("oled", raw.optString("oled").trim()).put("language", raw.optString("language", "en").trim());
        } catch (Exception e) {
            return null;
        }
        return o;
    }

    /** The summary for the keychain's small screen, in Latin letters. The AI's own spelling of a Hindi or Marathi summary reads better than ours,
     *  but it often copies the transcript instead: it is only taken if it says the same. */
    static String forScreen(String summary, String spelled) {
        if (!Text.hasDevanagari(summary)) return summary;
        String own = Text.romanize(summary);
        return LoopGuard.agreement(spelled, own) >= 0.5 ? spelled : own;
    }

    /** Older versions saved notes that were cut off as raw code: make them readable. */
    static void repair(JSONObject note) {
        String s = note.optString("summary").trim();
        JSONObject inner = s.startsWith("{") || s.contains("\"key_points\"") ? parse(s) : null;
        if (inner == null) return;
        try {
            for (String k : new String[] {"title", "summary", "key_points", "decisions", "action_items"}) note.put(k, inner.get(k));
        } catch (Exception ignored) { }
    }

    private static boolean isNotes(JSONObject o) { return o != null && (o.has("summary") || o.has("key_points")); }

    private static JSONObject read(String json) {
        try { return new JSONObject(json); } catch (Exception e) { return null; }
    }

    /** Finish a JSON text that stops in the middle: close the open string, arrays and objects, drop a dangling comma or key. */
    static String close(String s) {
        StringBuilder open = new StringBuilder();
        boolean inString = false, escaped = false;
        int lastWhole = 0;                                     // end of the last complete value or bracket
        StringBuilder openAtWhole = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char ch = s.charAt(i);
            if (inString) {
                if (escaped) escaped = false;
                else if (ch == '\\') escaped = true;
                else if (ch == '"') {
                    inString = false;
                    int k = i + 1;
                    while (k < s.length() && Character.isWhitespace(s.charAt(k))) k++;
                    boolean key = k < s.length() && s.charAt(k) == ':';
                    if (!key && k < s.length()) { lastWhole = i + 1; openAtWhole = new StringBuilder(open); }
                }
                continue;
            }
            if (ch == '"') inString = true;
            else if (ch == '{') { open.append('}'); }
            else if (ch == '[') { open.append(']'); }
            else if (ch == '}' || ch == ']') {
                if (open.length() == 0) break;
                open.setLength(open.length() - 1);
                lastWhole = i + 1;
                openAtWhole = new StringBuilder(open);
                if (open.length() == 0) return s.substring(0, i + 1);
            }
        }
        // a long text value that was cut (the summary): keep what is there up to the last full word
        if (inString) {
            String cut = s.endsWith("\\") ? s.substring(0, s.length() - 1) : s;
            int sp = cut.lastIndexOf(' ');
            String kept = (sp > lastWhole ? cut.substring(0, sp) : cut) + "\u2026\"" + new StringBuilder(open).reverse();
            if (read(kept) != null) return kept;
        }
        return s.substring(0, lastWhole) + openAtWhole.reverse();
    }

    /** Whatever the model put there (strings, objects, one string) as a list of plain strings. */
    static JSONArray strings(Object v) {
        JSONArray out = new JSONArray();
        if (v instanceof JSONArray) {
            JSONArray a = (JSONArray) v;
            for (int i = 0; i < a.length(); i++) add(out, a.opt(i));
        } else if (v != null && v != JSONObject.NULL) {
            add(out, v);
        }
        return out;
    }

    private static void add(JSONArray out, Object v) {
        String t;
        if (v instanceof JSONObject) {                         // {"owner": "Ravi", "task": "...", "deadline": "..."}
            StringBuilder sb = new StringBuilder();
            JSONObject o = (JSONObject) v;
            for (java.util.Iterator<String> k = o.keys(); k.hasNext(); ) {
                String x = o.optString(k.next()).trim();
                if (!x.isEmpty() && !x.equals("null")) sb.append(sb.length() > 0 ? " - " : "").append(x);
            }
            t = sb.toString();
        } else {
            t = String.valueOf(v).trim();
        }
        if (!t.isEmpty() && !t.equalsIgnoreCase("null") && !t.equalsIgnoreCase("none")) out.put(t);
    }
}
