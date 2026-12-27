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

    static String now() { return stamp(System.currentTimeMillis()); }
    static String stamp(long ms) { return new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date(ms)); }
    static String newId() { return UUID.randomUUID().toString().replace("-", "").substring(0, 10); }

    /** @return null = there is no such file. One that is there but can't be read right now (too many open files, ...) is an
     *  error: taken for an empty one, it would be overwritten by the next note. */
    private static String readFile(File f) {
        for (int i = 0; f.length() > 0; i++) {
            try (FileInputStream in = new FileInputStream(f)) {
                return Llm.read(in);
            } catch (java.io.IOException e) {
                if (i == 3) throw new IllegalStateException(f.getName() + " can't be read at the moment. Nothing was changed in it.");
                try { Thread.sleep(100); } catch (InterruptedException x) { Thread.currentThread().interrupt(); }
            }
        }
        return null;
    }

    /** The old file stays until the new one is safely on the disk, so a phone that switches off can't damage it. */
    private static void writeFile(File f, String s) throws Exception {
        File tmp = new File(f.getPath() + ".tmp");
        try (FileOutputStream o = new FileOutputStream(tmp)) {
            o.write(s.getBytes(StandardCharsets.UTF_8));
            o.getFD().sync();
        }
        if (!tmp.renameTo(f)) throw new Exception("could not save " + f.getName());
    }

    /** A file that can't be read is put aside instead of being overwritten by the next note. */
    private static void putAside(File f) {
        File aside = new File(f.getPath() + ".damaged-" + System.currentTimeMillis() / 1000);
        android.util.Log.w("AIKC", "[store] " + f.getName() + " can't be read - kept as " + aside.getName() + ": " + f.renameTo(aside));
    }

    // ------------------------------------------------------------------ notes
    synchronized JSONArray notesRaw() {
        String s = readFile(notesFile);
        if (s == null || s.trim().isEmpty()) return new JSONArray();
        try { return new JSONArray(s); } catch (Exception e) { putAside(notesFile); return new JSONArray(); }
    }

    /** Newest first by when it was said: the notes of a meeting can be written later than those of the next one. */
    synchronized JSONArray notesNewestFirst() {
        JSONArray a = notesRaw();
        List<JSONObject> l = new ArrayList<>();
        for (int i = a.length() - 1; i >= 0; i--) if (a.optJSONObject(i) != null) l.add(a.optJSONObject(i));
        java.util.Collections.sort(l, (x, y) -> y.optString("ts").compareTo(x.optString("ts")));
        return new JSONArray(l);
    }

    synchronized JSONObject addNote(String q, String a, String source) throws Exception {
        JSONObject n = new JSONObject().put("id", newId()).put("ts", now()).put("question", q.trim())
            .put("answer", a.trim()).put("source", source);
        JSONArray arr = notesRaw();
        arr.put(n);
        writeFile(notesFile, arr.toString(2));
        return n;
    }

    /** Save AI-written meeting notes (title, summary, key points, decisions, action items, transcript). Notes with the same id are replaced. */
    synchronized JSONObject addMeeting(JSONObject note) throws Exception {
        if (note.optString("id").isEmpty()) note.put("id", newId());
        if (note.optString("ts").isEmpty()) note.put("ts", now());
        note.put("type", "meeting");
        JSONArray arr = notesRaw();
        int at = arr.length();
        for (int i = 0; i < arr.length(); i++) if (note.getString("id").equals(arr.getJSONObject(i).optString("id"))) at = i;
        arr.put(at, note);
        writeFile(notesFile, arr.toString(2));
        return note;
    }

    /** @return the note, or null if there is none with this id. */
    synchronized JSONObject meetingNote(String id) {
        JSONArray a = notesRaw();
        for (int i = 0; i < a.length(); i++) if (id.equals(a.optJSONObject(i).optString("id"))) return a.optJSONObject(i);
        return null;
    }

    /** @return the deleted note, or null if there is none with this id. */
    synchronized JSONObject deleteNote(String id) throws Exception {
        JSONArray a = notesRaw(), kept = new JSONArray();
        JSONObject gone = null;
        for (int i = 0; i < a.length(); i++) if (id.equals(a.getJSONObject(i).optString("id"))) gone = a.getJSONObject(i); else kept.put(a.get(i));
        if (gone != null) writeFile(notesFile, kept.toString(2));
        return gone;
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
        JSONArray a = notesNewestFirst();
        for (int i = a.length() - 1; i >= 0; i--) {
            JSONObject n = a.optJSONObject(i);
            Notes.repair(n);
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
            if (!n.optString("problem").isEmpty()) b.append('\n').append(n.optString("problem")).append('\n');
            b.append("\nTranscript:\n").append(n.optString("transcript")).append("\n\n");
        }
        return b.toString();
    }

    // ------------------------------------------------------------------ chat
    synchronized JSONObject chatAll() {
        String s = readFile(chatFile);
        try {
            JSONObject o = s == null || s.trim().isEmpty() ? new JSONObject() : new JSONObject(s);
            if (!o.has("topic")) o.put("topic", 1);
            if (!o.has("messages")) o.put("messages", new JSONArray());
            return o;
        } catch (Exception e) {
            putAside(chatFile);
            try { return new JSONObject().put("topic", 1).put("messages", new JSONArray()); } catch (Exception x) { return new JSONObject(); }
        }
    }

    synchronized int noteCount() { try { return notesRaw().length(); } catch (IllegalStateException e) { return 0; } }
    synchronized int chatCount() { try { return chatAll().optJSONArray("messages").length(); } catch (IllegalStateException e) { return 0; } }

    synchronized List<JSONObject> chatContext() {
        JSONObject all;
        try { all = chatAll(); } catch (IllegalStateException e) { return new ArrayList<>(); }      // better an answer without the history than none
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
        if (chatAll().optJSONArray("messages").length() == 0 && other.has("messages")) writeFile(chatFile, other.toString(2));
    }
}
