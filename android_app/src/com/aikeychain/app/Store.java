package com.aikeychain.app;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.UUID;

/** Notes + chat history as JSON files (same shapes as the laptop server). */
final class Store {
    private final File notesFile, chatFile;
    static final int CONTEXT_TURNS = 12;

    Store(File dataDir) {
        dataDir.mkdirs();
        notesFile = new File(dataDir, "notes.json");
        chatFile = new File(dataDir, "chat.json");
    }

    static String now() { return new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date()); }
    static String newId() { return UUID.randomUUID().toString().replace("-", "").substring(0, 10); }

    private static String readFile(File f) {
        try (FileInputStream in = new FileInputStream(f)) { return Llm.read(in); } catch (Exception e) { return null; }
    }

    private static void writeFile(File f, String s) throws Exception {
        File tmp = new File(f.getPath() + ".tmp");
        try (FileOutputStream o = new FileOutputStream(tmp)) { o.write(s.getBytes(StandardCharsets.UTF_8)); }
        if (!tmp.renameTo(f)) throw new Exception("could not save " + f.getName());
    }

    // ------------------------------------------------------------------ notes
    synchronized JSONArray notesRaw() {
        String s = readFile(notesFile);
        try { return s == null ? new JSONArray() : new JSONArray(s); } catch (Exception e) { return new JSONArray(); }
    }

    synchronized JSONArray notesNewestFirst() {
        JSONArray a = notesRaw(), out = new JSONArray();
        for (int i = a.length() - 1; i >= 0; i--) out.put(a.opt(i));
        return out;
    }

    synchronized JSONObject addNote(String q, String a, String source) throws Exception {
        JSONObject n = new JSONObject().put("id", newId()).put("ts", now()).put("question", q.trim())
            .put("answer", a.trim()).put("source", source);
        JSONArray arr = notesRaw();
        arr.put(n);
        writeFile(notesFile, arr.toString(2));
        return n;
    }

    /** Save AI-written meeting notes (title, summary, key points, decisions, action items, transcript). */
    synchronized JSONObject addMeeting(JSONObject note) throws Exception {
        note.put("id", newId()).put("ts", now()).put("type", "meeting");
        JSONArray arr = notesRaw();
        arr.put(note);
        writeFile(notesFile, arr.toString(2));
        return note;
    }

    synchronized boolean deleteNote(String id) throws Exception {
        JSONArray a = notesRaw(), kept = new JSONArray();
        for (int i = 0; i < a.length(); i++) if (!id.equals(a.getJSONObject(i).optString("id"))) kept.put(a.get(i));
        if (kept.length() == a.length()) return false;
        writeFile(notesFile, kept.toString(2));
        return true;
    }

    synchronized void clearNotes() throws Exception { writeFile(notesFile, "[]"); }

    /** Merge notes from another server (skips ids already present). */
    synchronized int importNotes(JSONArray incoming) throws Exception {
        JSONArray a = notesRaw();
        java.util.HashSet<String> ids = new java.util.HashSet<>();
        for (int i = 0; i < a.length(); i++) ids.add(a.getJSONObject(i).optString("id"));
        int added = 0;
        for (int i = incoming.length() - 1; i >= 0; i--) {       // incoming is newest-first
            JSONObject n = incoming.getJSONObject(i);
            if (ids.add(n.optString("id"))) { a.put(n); added++; }
        }
        writeFile(notesFile, a.toString(2));
        return added;
    }

    synchronized String exportText() {
        StringBuilder b = new StringBuilder();
        JSONArray a = notesRaw();
        for (int i = 0; i < a.length(); i++) {
            JSONObject n = a.optJSONObject(i);
            if (!"meeting".equals(n.optString("type"))) {
                b.append('[').append(n.optString("ts")).append("] Q: ").append(n.optString("question")).append('\n')
                 .append("    A: ").append(n.optString("answer")).append("\n\n");
                continue;
            }
            b.append("==== ").append(n.optString("title")).append("  [").append(n.optString("ts")).append(", ")
             .append(n.optInt("duration_s") / 60).append(" min]\n\n").append(n.optString("summary")).append("\n");
            String[][] sections = {{"key_points", "Key points"}, {"decisions", "Decisions"}, {"action_items", "Action items"}};
            for (String[] sec : sections) {
                JSONArray items = n.optJSONArray(sec[0]);
                if (items == null || items.length() == 0) continue;
                b.append('\n').append(sec[1]).append(":\n");
                for (int k = 0; k < items.length(); k++) b.append("  - ").append(items.optString(k)).append('\n');
            }
            b.append("\nTranscript:\n").append(n.optString("transcript")).append("\n\n");
        }
        return b.toString();
    }

    // ------------------------------------------------------------------ chat
    synchronized JSONObject chatAll() {
        String s = readFile(chatFile);
        try {
            JSONObject o = s == null ? new JSONObject() : new JSONObject(s);
            if (!o.has("topic")) o.put("topic", 1);
            if (!o.has("messages")) o.put("messages", new JSONArray());
            return o;
        } catch (Exception e) {
            try { return new JSONObject().put("topic", 1).put("messages", new JSONArray()); } catch (Exception x) { return new JSONObject(); }
        }
    }

    synchronized int chatCount() { return chatAll().optJSONArray("messages").length(); }

    synchronized List<JSONObject> chatContext() {
        JSONObject all = chatAll();
        int topic = all.optInt("topic", 1);
        JSONArray m = all.optJSONArray("messages");
        List<JSONObject> out = new ArrayList<>();
        for (int i = 0; i < m.length(); i++) {
            JSONObject x = m.optJSONObject(i);
            String role = x.optString("role");
            if (x.optInt("topic") == topic && ("user".equals(role) || "assistant".equals(role))) out.add(x);
        }
        return out.size() > CONTEXT_TURNS ? out.subList(out.size() - CONTEXT_TURNS, out.size()) : out;
    }

    synchronized void chatAdd(String role, String content, String source) throws Exception {
        chatAdd(role, content, source, null);
    }

    /** action: the phone action behind an assistant message (the AI sees that instead of the text). */
    synchronized void chatAdd(String role, String content, String source, JSONObject action) throws Exception {
        JSONObject all = chatAll();
        JSONObject m = new JSONObject().put("id", newId()).put("ts", now()).put("role", role)
            .put("content", content.trim()).put("source", source).put("topic", all.optInt("topic", 1));
        if (action != null) m.put("action", action);
        all.getJSONArray("messages").put(m);
        writeFile(chatFile, all.toString(2));
    }

    synchronized int newTopic() throws Exception {
        JSONObject all = chatAll();
        int t = all.optInt("topic", 1) + 1;
        all.put("topic", t);
        writeFile(chatFile, all.toString(2));
        return t;
    }

    synchronized void clearChat() throws Exception { writeFile(chatFile, "{\"topic\":1,\"messages\":[]}"); }

    synchronized void importChat(JSONObject other) throws Exception {
        if (chatCount() == 0 && other.has("messages")) writeFile(chatFile, other.toString(2));
    }
}
