package com.aikeychain.app;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.List;

/** NVIDIA chat-completions client (thinking disabled, as on the laptop server). */
final class Llm {
    static final String URL_CHAT = "https://integrate.api.nvidia.com/v1/chat/completions";
    static final String DEFAULT_MODEL = "nvidia/nemotron-3.5-lightning-30b-a3b";
    static final String DEFAULT_STT_MODEL = "nvidia/nemotron-3-nano-omni-30b-a3b-reasoning";

    static final String NOTE_PROMPT =
        "You are the voice assistant inside a tiny AI keychain with a 128x64 monochrome OLED (about 21 "
      + "characters x 6 lines per page). The user spoke to you and speech-to-text may contain small mistakes; "
      + "infer the intended meaning. Reply in plain text only: no markdown, no emojis, no tables. Be direct and "
      + "useful. Keep it under 3 short sentences (max ~300 characters) unless the user explicitly asks for detail.";

    static final String CHAT_PROMPT =
        "You are a friendly conversational assistant living in a tiny AI keychain with a 128x64 monochrome OLED. "
      + "This is an ongoing conversation; use the earlier turns as context. Messages may come from speech-to-text "
      + "and contain small mistakes; infer intent. Reply in plain text only: no markdown, no emojis. Give a complete, "
      + "useful answer like a knowledgeable assistant - usually 2-5 sentences (up to ~600 characters; the keychain can "
      + "page through it) - and go longer when the user asks for detail or a list.";

    /** Lets chat trigger phone actions: the model answers with one line of JSON instead of text. */
    static final String PHONE_ACTIONS =
        " You can also act on the user's phone. (1) If the LATEST message asks you to call or phone someone (in any "
      + "language, e.g. 'call Rahul', 'mummy ko call karo', 'aaila phone lav'), reply with ONLY one line of JSON and "
      + "nothing else: {\"action\":\"call\",\"who\":\"<the person's name, relation or number in Latin letters>\","
      + "\"alt\":[\"<other spellings of THAT SAME name, its Devanagari form, or the same family word in English, Hindi "
      + "and Marathi - never other people>\"]}. "
      + "In 'who' drop grammar endings: Marathi 'aaila' or 'आईला' = 'Aai' (+'la'), 'Rahulla' = 'Rahul'; Hindi "
      + "'mummy ko' = 'Mummy', 'Rahul ne' = 'Rahul'. Example: {\"action\":\"call\",\"who\":\"Aai\",\"alt\":[\"आई\",\"Mom\",\"Mummy\",\"Maa\"]}. "
      + "(2) If the LATEST message asks anything about their phone notifications, messages, chats, texts, missed calls "
      + "or emails (e.g. 'any new messages?', 'what did Priya send me on WhatsApp?', 'did anyone call?', 'read my "
      + "notifications'), reply with ONLY: {\"action\":\"notifications\",\"about\":\"<person or app to focus on, or "
      + "empty>\"} - the phone then looks them up. Never pretend to call or to read messages yourself; for everything "
      + "else answer normally.";

    static final String NOTIF_PROMPT =
        "You are the assistant in a tiny AI keychain with a 128x64 monochrome OLED. Below are the user's recent phone "
      + "notifications, newest first. Answer the user's question about them in plain text (no markdown, no emojis), "
      + "at most 3 short sentences (under ~300 characters): say who or which app and the gist. If nothing matches, "
      + "say so. Never invent anything that is not in the list.";

    static final int NO_NETWORK = -1, TIMEOUT = -2, EMPTY = -3, NO_KEY = -4;

    static final class Result {
        final String text, error;
        final boolean ok;
        final int latencyMs;
        int code;                      // why it failed: an HTTP status or one of the constants above
        boolean cut;                   // the answer ran into the length limit
        long retryAfterMs;             // the service said when to come back
        boolean dayLimit;              // the free allowance of the day is used up
        boolean refused;               // the key or the account doesn't work: no request will
        Result(String text, boolean ok, String error, int latencyMs) {
            this.text = text; this.ok = ok; this.error = error; this.latencyMs = latencyMs;
        }
        /** Nothing wrong with the request itself: the same one can work later (internet back, service free, key fixed). */
        boolean later() {
            return !ok && (code == NO_NETWORK || code == TIMEOUT || code == NO_KEY || code == 401 || code == 403 || code == 408
                || code == 429 || code >= 500);
        }
    }

    /** How to send one request. */
    private static final class Opt {
        int maxTokens = 400, timeoutMs = 45000, who = Gate.USER, tries = 2;
        double temperature = 0.4, repeatPenalty = 0;
        String model;
        boolean emptyOk;               // an empty answer is an answer (speech-to-text of a silent stretch)
        Opt(String model, int maxTokens, double temperature, int timeoutMs) {
            this.model = model; this.maxTokens = maxTokens; this.temperature = temperature; this.timeoutMs = timeoutMs;
        }
    }

    /** NVIDIA allows about 40 requests a minute per key (measured: more than that gets "429 Too Many Requests"), Google's free plan 30. */
    static final Gate NVIDIA = new Gate(38), GEMINI = new Gate(24);

    private final String apiKey, model, sttModel;
    String geminiKey = "";
    String aiName = "Mimo";

    Llm(String apiKey, String model, String sttModel) {
        this.apiKey = apiKey == null ? "" : apiKey.trim();
        this.model = model == null || model.trim().isEmpty() ? DEFAULT_MODEL : model.trim();
        this.sttModel = sttModel == null || sttModel.trim().isEmpty() ? DEFAULT_STT_MODEL : sttModel.trim();
    }

    /** Language rules appended to the system prompt. lang: auto | en | hi | mr */
    static String languageRules(String lang) {
        String roman = " After the reply, add one final line that starts with 'ROMAN: ' followed by the same reply "
            + "written in simple romanized form (Latin letters, no diacritics) for a tiny screen.";
        switch (lang) {
            case "hi": return " Always reply in Hindi, written in Devanagari script, even if the question is in English. "
                + "Start with a first line 'LANG: hi'." + roman;
            case "mr": return " Always reply in Marathi, written in Devanagari script, even if the question is in English. "
                + "Start with a first line 'LANG: mr'." + roman;
            case "en": return " Reply in English.";
            default: return " Reply in the language of the user's LATEST message only (ignore the language of earlier "
                + "messages): English, Hindi or Marathi (Hindi and Marathi "
                + "in Devanagari script). Start your answer with a first line 'LANG: en', 'LANG: hi' or 'LANG: mr'. "
                + "If the reply is in Hindi or Marathi, also do this:" + roman;
        }
    }

    Result note(String question, String lang) throws Exception {
        JSONArray msgs = new JSONArray()
            .put(msg("system", NOTE_PROMPT + languageRules(lang))).put(msg("user", question));
        return complete(msgs, 400, 0.4, 45000, model);
    }

    Result chat(List<JSONObject> history, String message, String lang) throws Exception {
        return chat(history, message, lang, "");
    }

    /** callList: "Chinmay Joshi; Sunita Patil (also called: Aai, Mummy)" - the only people the user calls. */
    Result chat(List<JSONObject> history, String message, String lang, String callList) throws Exception {
        String calls = callList == null || callList.isEmpty() ? " The user's call list is empty."
            : " The user's call list (the only people they call): " + callList + ". When they ask to call someone, "
            + "put the matching name from this list in 'who', exactly as written there, even if speech-to-text "
            + "spelled it differently (e.g. 'Chino' -> 'Chinmay'). If the person they named is NOT on the list, put "
            + "exactly the name they said in 'who' - never swap in a different person from the list.";
        String me = "You are " + aiName + ", a friendly AI buddy that lives in the user's AI keychain. Your name is " + aiName
            + " - always. You are not Nemotron, NVIDIA or any other model or company: never mention the model or company "
            + "behind you. If asked your name, who you are, who made you or what model you are, say you are " + aiName
            + ", the assistant built into this AI keychain. ";
        // Without this the model reads the phone-actions block below as its whole job and refuses general
        // questions ("I don't have information about Shah Rukh Khan... I'm here for phone tasks").
        me += "You are a knowledgeable general assistant: answer any question - people, actors, films, sports, history, "
            + "science, places, how-to, advice - from your own knowledge, directly and confidently, like a smart friend. "
            + "Phone actions (calls, notifications) are only an extra; never say you are limited to phone tasks and never "
            + "refuse a general question. Only for live facts (today's news, scores, weather, prices) say you can't check "
            + "live data, then share what you know. Names may be misheard by speech-to-text (e.g. 'picture padakon' = "
            + "Deepika Padukone): guess the intended well-known name. ";
        // Auto language: decide from the script of the latest message here, not by the model - earlier Hindi turns in
        // the history otherwise pull English questions into Hindi answers.
        String latest = "";
        if ("auto".equals(lang) || lang == null || lang.isEmpty()) {
            latest = Text.hasDevanagari(message)
                ? " The user's LATEST message is written in Devanagari: reply in that same language (Hindi or Marathi, "
                  + "whichever it is), in Devanagari script."
                : " The user's LATEST message is in English: reply in English, even if earlier messages were in Hindi or Marathi.";
        }
        String system = me + CHAT_PROMPT + PHONE_ACTIONS + calls + languageRules(lang) + latest;
        Result r = chatOnce(system, history, message);
        // This model follows the conversation more than its instructions: after a Hindi exchange it answers an
        // English question in Hindi, and asked who made it, it names NVIDIA. Check the answer; if it's off, ask once
        // more with a note on the message itself.
        if (!r.ok || r.text.trim().startsWith("{")) return r;            // phone actions are JSON: leave them alone
        String body = r.text.replaceAll("(?im)^\\s*ROMAN:.*$", "");
        boolean auto = "auto".equals(lang) || lang == null || lang.isEmpty();
        String note = null;
        if (auto && !Text.hasDevanagari(message) && Text.hasDevanagari(body)) note = "(Reply in English only.)";
        else if (IDENTITY_Q.matcher(message).find() && OTHER_SELF.matcher(body).find())
            note = "(Remember: you are " + aiName + ", the assistant built into this AI keychain. Don't name any company or model.)";
        if (note == null) return r;
        // wrong language: retry without the history (the model copies the language of earlier turns)
        Result again = chatOnce(system, note.startsWith("(Reply in English") ? new java.util.ArrayList<>() : history, message + "\n\n" + note);
        if (again.ok && IDENTITY_Q.matcher(message).find() && OTHER_SELF.matcher(again.text.replaceAll("(?im)^\\s*ROMAN:.*$", "")).find())
            return new Result(identityAnswer(message), true, "", r.latencyMs + again.latencyMs);   // still naming NVIDIA
        return again.ok ? new Result(again.text, true, "", r.latencyMs + again.latencyMs) : r;
    }

    /** "Who are you / who made you?" when the model insists on naming the company behind it. */
    private String identityAnswer(String question) {
        if (!Text.hasDevanagari(question)) return "LANG: en\nI'm " + aiName + ", the assistant built into your AI keychain.";
        boolean marathi = java.util.regex.Pattern.compile("आहे|काय|कोण|तुझ|तुम्ही|नाव|केलं|बनवलं").matcher(question).find();
        return marathi ? "LANG: mr\nमाझं नाव " + aiName + " आहे. मी तुमच्या AI कीचेनमधला सहाय्यक आहे."
                       : "LANG: hi\nमेरा नाम " + aiName + " है। मैं आपके AI कीचेन में बना सहायक हूँ।";
    }

    private static final java.util.regex.Pattern IDENTITY_Q = java.util.regex.Pattern.compile(
        "(?i)your name|who are you|who (made|built|created|trained) you|what model|which model|कौन हो|नाम क्या|किसने बनाया|कोण आहेस|नाव काय");
    // in English letters or written out in Devanagari (नेमोट्रॉन, एनवीडिया, एनवीआईडीआईए ...)
    static final java.util.regex.Pattern OTHER_SELF = java.util.regex.Pattern.compile("(?i)nvidia|nemotron|नेमोट्र|एनवी|एनवि|एन्वि");

    private Result chatOnce(String system, List<JSONObject> history, String message) throws Exception {
        JSONArray msgs = new JSONArray().put(msg("system", system));
        for (JSONObject m : history) msgs.put(msg(m.optString("role"), m.optString("content")));
        msgs.put(msg("user", message));
        return complete(msgs, 450, 0.6, 45000, model);
    }

    Result notifications(String list, String question, String lang) throws Exception {
        JSONArray msgs = new JSONArray().put(msg("system", NOTIF_PROMPT + languageRules(lang)))
            .put(msg("user", "Notifications:\n" + list + "\n\nQuestion: " + question));
        return complete(msgs, 400, 0.3, 45000, model);
    }

    Result ping() throws Exception {
        return complete(new JSONArray().put(msg("user", "Reply with the single word: ready")), 8, 0.0, 20000, model);
    }

    /** hints: names the speaker may say (the call list), so they come out spelled right. */
    static String namesHint(String hints) {
        if (hints == null || hints.trim().isEmpty()) return "";
        return " Names the speaker may say: " + hints.trim()
            + ". When you hear one of them, spell it exactly like that; never write a name that wasn't spoken.";
    }

    /**
     * No example sentences in here: on unclear audio the model wrote them into the transcript ("तुम्ही कसे आहात?").
     * Earlier text of the same recording is not given either: the model repeated it instead of listening, and one
     * wrong line then came back in every line after it.
     */
    private static String sttPrompt(String lang) {
        String ins;
        switch (lang) {
            case "hi":
                ins = "You are a Hindi speech-to-text engine. You always write Hindi in Devanagari script, never in Latin letters. "
                    + "English words may stay in English.";
                break;
            case "mr":
                ins = "You are a Marathi (मराठी) speech-to-text engine. The audio is Marathi, not Hindi. You always "
                    + "write Marathi in Devanagari script, never in Latin letters. English words may stay in English.";
                break;
            case "en":
                ins = "You are an English speech-to-text engine. The speaker has an Indian accent.";
                break;
            default:
                ins = "You are a speech-to-text engine for English, Hindi and Marathi (the speaker may mix them). "
                    + "Write Hindi and Marathi in Devanagari script and English in Latin letters.";
        }
        return ins + " Output only the exact transcript, with no quotes or explanation. If there is no clear speech, output nothing.";
    }

    /** Short pieces: AI Chat and live captions. An empty text with ok = true means "no words in there". */
    Result transcribe(byte[] wav, String lang) { return transcribe(wav, lang, "", Gate.USER); }

    Result transcribe(byte[] wav, String lang, String hints, int who) {
        // Google's free requests are too few for live captions, and nobody waits for it when it is busy
        if (who != Gate.CAPTION && geminiReady() && GEMINI.soon(who, 1500)) {
            double talk = Speech.talkSeconds(java.util.Arrays.copyOfRange(wav, 44, wav.length));
            for (int i = 0; i < 2; i++) {
                Result g = gemini(wav, lang, hints, who, null);
                if (g.ok) {
                    g = tidy(g);
                    if (!g.text.isEmpty() || talk >= 0 && talk < 0.6) return g;       // somebody spoke, but it says nothing: ask again
                } else if (g.code != EMPTY) {
                    android.util.Log.i("AIKC", "[stt] " + g.error + " - using the NVIDIA speech model instead");
                    break;
                }
            }
        }
        return listen(wav, lang, hints, who, 0, 1.1, who == Gate.CAPTION ? 1 : 2);
    }

    /**
     * One request to the NVIDIA speech model.
     * @param repeatPenalty 0 = off. 1.1 breaks the loops this model falls into ("काही काही काही ...", seen in real
     *        meetings and reproduced in the lab), and brings back the words after the loop.
     */
    Result listen(byte[] wav, String lang, String hints, int who, double temperature, double repeatPenalty, int tries) {
        double seconds = Math.max(1, (wav.length - 44) / 32000.0);
        try {
            JSONArray msgs = new JSONArray().put(msg("system", sttPrompt(lang) + namesHint(hints)))
                .put(new JSONObject().put("role", "user").put("content", audio(wav, "Transcribe this audio.")));
            // normal speech needs 3-6 tokens per second (measured). A loop is cut off soon instead of running on for a minute.
            Opt o = new Opt(sttModel, (int) (60 + 14 * seconds), temperature, 60000);
            o.who = who;
            o.tries = tries;
            o.emptyOk = true;
            o.repeatPenalty = repeatPenalty;
            Result r = complete(msgs, o);
            return r.ok ? tidy(r) : r;
        } catch (Exception e) {
            return fail(System.currentTimeMillis(), "Speech recognition failed: " + e.getMessage(), EMPTY);
        }
    }

    private static JSONArray audio(byte[] wav, String text) throws Exception {
        return new JSONArray()
            .put(new JSONObject().put("type", "input_audio").put("input_audio",
                new JSONObject().put("data", android.util.Base64.encodeToString(wav, android.util.Base64.NO_WRAP)).put("format", "wav")))
            .put(new JSONObject().put("type", "text").put("text", text));
    }

    private static final java.util.regex.Pattern WRAPPED = java.util.regex.Pattern.compile("(?is)^\\{\\s*\"(?:transcript|transcription|text)\"\\s*:\\s*\"(.*?)\"?\\s*\\}?$");

    /** Labels, quotes and "(no speech)" remarks around a transcript. */
    static Result tidy(Result r) {
        String t = r.text.trim().replaceAll("^(?i)(transcript(ion)?\\s*:)\\s*", "").replaceAll("^[\"“”']+|[\"“”']+$", "").trim();
        java.util.regex.Matcher wrapped = WRAPPED.matcher(t);
        if (wrapped.matches()) t = wrapped.group(1).replace("\\n", "\n").replace("\\\"", "\"").trim();
        if (t.matches("(?i)^[\\[(<]?\\s*(null|none|n/?a|(there is )?no (clear |audible )?(speech|audio)( detected)?|silence|inaudible|unintelligible|empty|blank)[\\s\\p{Punct}।]*$")) t = "";
        if (t.matches("(?i)(null[\\s.,]*)+")) t = "";                              // the model's way of saying "nothing". Not in "the address is null"
        Result out = new Result(t, true, "", r.latencyMs);
        out.cut = r.cut;
        return out;
    }

    // ------------------------------------------------------------------ Google speech-to-text (optional key)
    /** Google's speech-to-text models, best first: made for this job, with Hindi, Marathi and Indian English. */
    static final String[] GEMINI_STT = {"gemini-transcribe-1", "gemini-3.5-transcribe"};
    static final String GEMINI_URL = "https://generativelanguage.googleapis.com/v1beta/models/";
    private static volatile int geminiModel;                 // index into GEMINI_STT; moves on if one is switched off
    private static volatile long geminiModelSince;
    String geminiUrl = GEMINI_URL;                           // tests point this at a stand-in server
    private boolean probe;                                   // only trying out a new key

    /** A few words with the time they were said (seconds from the start of the clip, -1 = not given). */
    static final class Word {
        final double at;
        final String text;
        Word(double at, String text) { this.at = at; this.text = text; }
    }

    static String geminiName() { return GEMINI_STT[geminiModel]; }
    boolean hasNvidia() { return !apiKey.isEmpty(); }

    // Its key, its free allowance or the service itself can be out of order. Then NVIDIA does the work for a while,
    // for the chat as well as for meetings.
    private static volatile long restUntil;
    private static volatile String restWhy = "";
    private static int trouble;                              // useless answers in a row, and since when
    private static long troubleSince;

    boolean geminiReady() { return !geminiKey.isEmpty() && System.currentTimeMillis() >= restUntil; }
    /** Why Google isn't used although there is a key ("" = no problem). */
    static String geminiProblem() { return System.currentTimeMillis() < restUntil ? restWhy : ""; }
    static synchronized void geminiRetry() { restUntil = 0; restWhy = ""; trouble = 0; }
    private static void rest(String why, long ms) { restWhy = why; restUntil = System.currentTimeMillis() + ms; trouble = 0; }

    private static synchronized void judge(Result r) {
        if (r.ok || r.code == NO_NETWORK) { if (r.ok && !r.text.isEmpty()) trouble = 0; return; }
        if (r.dayLimit) { rest(r.error, Math.max(60_000, Math.min(r.retryAfterMs, 3_600_000))); return; }
        if (r.refused) { rest(r.error, 600_000); return; }
        if (trouble++ == 0) troubleSince = System.currentTimeMillis();
        // one bad stretch of audio is not Google's fault, a quarter of an hour of errors is; so is refusing everything
        if (trouble >= 4 && (r.code == 400 || System.currentTimeMillis() - troubleSince > 900_000))
            rest("Google's speech service isn't working right now (" + r.error + ")", 600_000);
    }

    private static int sentToday;                            // requests since midnight in California (its free plan has 300 a day)
    private static long sentUntil;
    private static synchronized void count() {
        if (System.currentTimeMillis() >= sentUntil) { sentToday = 0; sentUntil = System.currentTimeMillis() + quotaResetMs(); }
        sentToday++;
    }
    static synchronized int geminiToday() { return System.currentTimeMillis() < sentUntil ? sentToday : 0; }
    /** Another key: another account with its own allowance. */
    static synchronized void geminiNewKey() { sentToday = 0; }

    /**
     * Transcribe up to a few minutes of speech. The languages may change in the middle of a sentence.
     * @param words filled with the words and their times, if the service sends them. The list can have gaps: the text is the master.
     */
    Result gemini(byte[] wav, String lang, String hints, int who, List<Word> words) {
        Result r = askGemini(wav, lang, hints, who, words);
        if (!probe) judge(r);
        return r;
    }

    private Result askGemini(byte[] wav, String lang, String hints, int who, List<Word> words) {
        long t0 = System.currentTimeMillis();
        HttpURLConnection c = null;
        try {
            Awake.hold(60_000);
            if (!GEMINI.enter(who)) return fail(t0, "The speech service is busy.", 429);
            count();
            if (geminiModel > 0 && t0 - geminiModelSince > 6 * 3_600_000L) geminiModel = 0;       // maybe the best one is back
            int asked = geminiModel;
            double seconds = (wav.length - 44) / 32000.0;
            // The languages are hints: always all three, because they are mixed in every meeting. The chosen one comes first.
            JSONArray langs = new JSONArray();
            for (String l : new String[] {lang, "en", "hi", "mr"}) if (l.matches("en|hi|mr") && !langs.toString().contains(l)) langs.put(l + "-IN");
            JSONObject stt = new JSONObject().put("languageCodes", langs).put("wordTimestamp", true);    // without it, words around long pauses get lost
            JSONArray names = new JSONArray();
            for (String n : (hints == null ? "" : hints).split(",")) if (!n.trim().isEmpty()) names.put(n.trim());
            if (names.length() > 0) stt.put("customVocabulary", names);
            JSONObject config = new JSONObject().put("maxOutputTokens", (int) Math.min(16384, 512 + 40 * seconds)).put("audioTranscriptionConfig", stt);
            // the audio is written straight into the connection: three minutes as one JSON text would need 30 MB of memory
            byte[] before = "{\"contents\":[{\"role\":\"user\",\"parts\":[{\"inlineData\":{\"mimeType\":\"audio/wav\",\"data\":\"".getBytes(StandardCharsets.US_ASCII);
            byte[] after = ("\"}}]}],\"generationConfig\":" + config + "}").getBytes(StandardCharsets.UTF_8);
            c = (HttpURLConnection) new URL(geminiUrl + GEMINI_STT[asked] + ":generateContent").openConnection();
            c.setRequestMethod("POST");
            c.setConnectTimeout(10000);
            c.setReadTimeout((int) (45000 + 300 * seconds));
            Awake.hold(75_000 + (long) (300 * seconds));
            c.setDoOutput(true);
            c.setFixedLengthStreamingMode(before.length + (wav.length + 2) / 3 * 4 + after.length);
            c.setRequestProperty("x-goog-api-key", geminiKey);
            c.setRequestProperty("Content-Type", "application/json");
            int code = 0;
            try (OutputStream o = c.getOutputStream()) {
                o.write(before);
                for (int i = 0; i < wav.length; i += 49152)                             // a multiple of 3: no padding in the middle
                    o.write(android.util.Base64.encode(wav, i, Math.min(49152, wav.length - i), android.util.Base64.NO_WRAP));
                o.write(after);
            } catch (SocketTimeoutException e) {
                throw e;
            } catch (java.io.IOException e) {                                           // refused before everything was sent? Then there is an answer
                try { code = c.getResponseCode(); } catch (Exception x) { throw e; }
            }
            if (code == 0) code = c.getResponseCode();
            String body = read(code >= 400 ? c.getErrorStream() : c.getInputStream());
            if (code != 200) return geminiError(t0, code, body, retryAfter(c), asked);
            GEMINI.accepted();
            JSONObject o = new JSONObject(body), blocked = o.optJSONObject("promptFeedback");
            JSONArray cands = o.optJSONArray("candidates");
            JSONObject cand = cands == null ? null : cands.optJSONObject(0), content = cand == null ? null : cand.optJSONObject("content");
            JSONArray parts = content == null ? null : content.optJSONArray("parts");
            StringBuilder text = new StringBuilder();
            for (int i = 0; parts != null && i < parts.length(); i++) {                 // a new part starts at every change of language
                JSONObject part = parts.optJSONObject(i), at = part == null ? null : part.optJSONObject("audioTranscription");
                if (part == null || part.optBoolean("thought")) continue;
                JSONArray w = at == null ? null : at.optJSONArray("words");
                StringBuilder list = new StringBuilder();
                for (int k = 0; w != null && k < w.length(); k++) {
                    JSONObject x = w.optJSONObject(k);
                    String word = x == null ? "" : x.optString("word").trim();
                    if (word.isEmpty()) continue;
                    list.append(list.length() > 0 ? " " : "").append(word);
                    if (words != null) words.add(new Word(offset(x.optString("startOffset")), word));
                }
                String t = at == null ? "" : at.optString("text").trim();
                if (t.isEmpty()) t = part.optString("text").trim();
                if (t.isEmpty()) t = list.toString();
                if (!t.isEmpty()) text.append(text.length() > 0 ? " " : "").append(t);
            }
            String why = cand == null ? blocked == null ? "no answer in it" : blocked.optString("blockReason", "blocked") : cand.optString("finishReason", "STOP");
            if (cand == null || text.length() == 0 && !why.equals("STOP")) return fail(t0, "Google gave no transcript for a part (" + why + ")", EMPTY);
            Result r = new Result(text.toString(), true, "", (int) (System.currentTimeMillis() - t0));
            r.cut = !why.equals("STOP");                                                // MAX_TOKENS: usually a loop
            return r;
        } catch (SocketTimeoutException e) {
            return fail(t0, "Google took too long to answer.", TIMEOUT);
        } catch (java.io.IOException e) {
            return fail(t0, "Network error: " + e.getClass().getSimpleName() + " (is the internet on?)", NO_NETWORK);
        } catch (Exception e) {
            return fail(t0, "Unexpected answer from Google: " + e.getMessage(), EMPTY);
        } finally {
            if (c != null) c.disconnect();
        }
    }

    /** "12.300s" -> 12.3 */
    private static double offset(String s) {
        try { return Double.parseDouble(s.endsWith("s") ? s.substring(0, s.length() - 1) : s); } catch (Exception e) { return -1; }
    }

    private static Result refused(long t0, int code, String why) { Result r = fail(t0, why, code); r.refused = true; return r; }

    private static Result geminiError(long t0, int code, String body, long retryAfterMs, int asked) {
        String msg = body;
        try { msg = new JSONObject(body).getJSONObject("error").optString("message", body); } catch (Exception ignored) { }
        String low = body.toLowerCase(java.util.Locale.US), says = msg.replaceAll("https?://\\S+", "").trim();
        if (low.contains("spending cap")) return refused(t0, 402, "The monthly spending limit of your Google account is reached.");
        if (code == 402 || low.contains("prepayment credits")) return refused(t0, 402, "Your prepaid Google credit is used up.");
        if (code == 429) {
            Result r;
            if (low.matches("(?s).*(\"quotavalue\"\\s*:\\s*\"0\"|limit: 0\\b).*")) return refused(t0, 403, "Google gives this account no free use of its speech service.");
            if (low.contains("perday")) {                                                 // the free allowance of today is used up
                r = fail(t0, "Google's free limit for today is used up - it goes on after " + quotaResetClock(), 429);
                r.retryAfterMs = quotaResetMs();
                r.dayLimit = true;
                return r;
            }
            java.util.regex.Matcher m = java.util.regex.Pattern.compile("\"retryDelay\"\\s*:\\s*\"([0-9.]+)s\"").matcher(body);
            long wait = retryAfterMs > 0 ? retryAfterMs : m.find() ? (long) (Double.parseDouble(m.group(1)) * 1000) : 0;
            GEMINI.refused(wait);
            r = fail(t0, "Google's speech service is busy.", 429);
            r.retryAfterMs = wait;
            return r;
        }
        if (low.contains("api_key_invalid") || low.contains("api key not valid") || code == 401)
            return refused(t0, 401, "Google rejected the Gemini key (check Settings).");
        if (low.contains("verification_required") || low.contains("must be verified"))
            return refused(t0, 403, "Google wants to verify your account first: open aistudio.google.com on a computer and follow the steps there.");
        if (low.contains("free tier is not available") || low.contains("failed_precondition"))
            return refused(t0, 403, "Google offers this account no free plan. Use a key from another Google account, or turn on billing at aistudio.google.com.");
        if (code == 403) return refused(t0, 403, "Google refused the Gemini key: " + says.substring(0, Math.min(140, says.length())));
        if (code == 404) synchronized (Llm.class) {
            if (geminiModel == asked && asked + 1 < GEMINI_STT.length) { geminiModel = asked + 1; geminiModelSince = t0; }     // retired: use the next one
            if (geminiModel != asked) {                                                  // ... or a request at the same time already did
                Result r = fail(t0, "Switching to " + geminiName(), 503);
                r.retryAfterMs = 200;
                return r;
            }
            return refused(t0, 404, "Google's speech models can't be reached with this key: " + says.substring(0, Math.min(100, says.length())));
        }
        return fail(t0, "Google error " + code + ": " + says.substring(0, Math.min(140, says.length())), code);
    }

    /** The daily allowance starts again at midnight in California. */
    private static java.util.Calendar quotaReset() {
        java.util.Calendar c = java.util.Calendar.getInstance(java.util.TimeZone.getTimeZone("America/Los_Angeles"));
        c.add(java.util.Calendar.DAY_OF_MONTH, 1);
        c.set(java.util.Calendar.HOUR_OF_DAY, 0);
        c.set(java.util.Calendar.MINUTE, 1);
        c.set(java.util.Calendar.SECOND, 0);
        return c;
    }
    private static long quotaResetMs() { return Math.max(60_000, quotaReset().getTimeInMillis() - System.currentTimeMillis()); }
    private static String quotaResetClock() { return new java.text.SimpleDateFormat("h:mm a", java.util.Locale.US).format(quotaReset().getTime()); }

    /**
     * Does this Gemini key work for speech? Asked with a real request (a second of faint noise): only that shows
     * whether the account may use the service at all. @return null = works, else the problem in plain words.
     */
    static String checkGeminiKey(String key) throws Exception {
        Llm l = new Llm("", "", "");
        l.geminiKey = key;
        l.probe = true;
        byte[] second = new byte[32000];
        java.util.Random x = new java.util.Random(1);
        for (int i = 0; i < second.length; i += 2) {
            int v = x.nextInt(61) - 30;
            second[i] = (byte) v;
            second[i + 1] = (byte) (v >> 8);
        }
        Result r = null;
        for (int i = 0; i < 3; i++) {
            r = l.gemini(Speech.wavBytes(second), "auto", "", Gate.USER, null);
            if (r.ok || r.code == EMPTY || r.code == 429) return null;       // it understood the request; 429: the key is fine, only busy
            if (r.code != 503) break;
            Thread.sleep(700);                                               // overloaded, or that model is gone and the next one is tried
        }
        return r.code == NO_NETWORK ? "Could not reach Google. Is the internet on?"
            : r.code == TIMEOUT || r.code >= 500 ? "Google's speech service doesn't answer right now. Please try again in a few minutes." : r.error;
    }

    /** CLEAR / FAINT / NONE: can the model actually understand speech in this clip? null = could not ask. */
    String clarity(byte[] wav, int who) {
        try {
            JSONArray content = audio(wav,
                "Listen to this audio. Can you clearly hear a person speaking words that you can understand? Answer with "
                + "exactly one word: CLEAR (speech is easy to understand), FAINT (speech is too quiet, distant or unclear "
                + "to understand), or NONE (no speech, only noise).");
            Opt o = new Opt(sttModel, 8, 0.0, 30000);
            o.who = who;
            Result r = complete(new JSONArray().put(new JSONObject().put("role", "user").put("content", content)), o);
            if (!r.ok) return null;
            String t = r.text.toUpperCase(java.util.Locale.US);
            return t.contains("NONE") ? "NONE" : t.contains("FAINT") ? "FAINT" : "CLEAR";
        } catch (Exception e) {
            return null;
        }
    }

    // ------------------------------------------------------------------ meeting notes
    static final String NOTES_PROMPT =
        "You are an expert meeting note taker. You get the transcript of a meeting or a spoken note. It was made by "
      + "automatic speech recognition from a small microphone in the room: there are no speaker names, it may mix "
      + "English, Hindi and Marathi, and some lines are misheard or make no sense at all. Lines may start with the "
      + "time, like [03:20]; \"(unclear)\" marks a part that could not be understood, and lines ending with \"(?)\" were "
      + "hard to hear: their words are probably wrong.\n"
      + "Work out from the context what was meant and write clear, faithful notes about the whole meeting, from its "
      + "beginning to its end. Skip lines that make no sense, never build a point on a single garbled line, and use a "
      + "\"(?)\" line only for the topic, never for facts, names or numbers. Never "
      + "invent facts, names, numbers or decisions that are not in the transcript. If most of it is unusable, say so "
      + "in the summary and list only what is certain. Return ONLY a JSON object with these keys:\n"
      + "  \"title\": short title, max 8 words\n"
      + "  \"summary\": 2-4 sentence summary\n"
      + "  \"key_points\": array of short sentences: the main points in order (3-6 for a short meeting, up to 12 for a long one)\n"
      + "  \"decisions\": array of short sentences (empty array if none)\n"
      + "  \"action_items\": array of short sentences like \"Owner: task (deadline)\" (empty array if none)\n"
      + "  \"oled\": \"\" if the summary is in English; otherwise the words of \"summary\" again, in Latin letters (max 280 characters)\n"
      + "  \"language\": \"en\", \"hi\" or \"mr\" - the language you wrote the notes in";

    /** @param lang auto | en | hi | mr; understood: percent of the talking that was heard clearly, -1 = unknown (typed text) */
    Result meetingNotes(String transcript, String lang, int seconds, int understood) {
        String rule;
        switch (lang) {
            case "hi": rule = " Write the notes in Hindi (Devanagari script)."; break;
            case "mr": rule = " Write the notes in Marathi (Devanagari script)."; break;
            case "en": rule = " Write the notes in English."; break;
            default: rule = " Write the notes in the main language of the meeting (Hindi and Marathi in Devanagari script); "
                + "if the languages are mixed, write them in English.";
        }
        String about = seconds >= 60 ? "The meeting lasted " + Math.round(seconds / 60.0) + " minutes.\n" : "";
        if (understood >= 0 && understood < 85) about += "Only about " + understood + "% of the talking was heard clearly"
            + (understood < 50 ? ": say in the summary that most of this recording was hard to hear" : "") + ".\n";
        try {
            JSONArray msgs = new JSONArray().put(msg("system", NOTES_PROMPT + rule)).put(msg("user", about + "Transcript:\n" + transcript));
            Result r = null;
            for (int attempt = 0; attempt < 2; attempt++) {
                // Devanagari costs up to 3 tokens per character group: the old limit of 1400 cut the JSON off in the
                // middle and the raw code ended up in the notes
                Opt o = new Opt(model, 4000, attempt == 0 ? 0.2 : 0.5, 150000);
                o.who = Gate.MEETING;
                r = complete(msgs, o);
                if (!r.ok || Notes.parse(r.text) != null) return r;
            }
            return fail(System.currentTimeMillis(), "The AI's notes could not be read.", EMPTY);
        } catch (Exception e) {
            return fail(System.currentTimeMillis(), "AI request failed: " + e.getMessage(), EMPTY);
        }
    }

    /** One part of a very long transcript, shrunk to its facts (used before the final notes pass). */
    Result condense(String part, int number, int of) {
        try {
            JSONArray msgs = new JSONArray()
                .put(msg("system", "You get part " + number + " of " + of + " of a meeting transcript made by automatic speech recognition. "
                    + "It may mix English, Hindi and Marathi, and some lines are misheard or nonsense: skip those. Lines ending with \"(?)\" are "
                    + "probably wrong: use them only for the topic, and keep the (?). Write in English a compact "
                    + "list of every topic, fact, decision, name, number, date and task that is clearly in it, in order, one per line, each "
                    + "with its time like [12:40]. Do not add anything that is not there."))
                .put(msg("user", part));
            Opt o = new Opt(model, 2000, 0.2, 120000);
            o.who = Gate.MEETING;
            return complete(msgs, o);
        } catch (Exception e) {
            return fail(System.currentTimeMillis(), "AI request failed: " + e.getMessage(), EMPTY);
        }
    }

    // ------------------------------------------------------------------ requests
    private static JSONObject msg(String role, String content) throws Exception {
        return new JSONObject().put("role", role).put("content", content);
    }

    private Result complete(JSONArray messages, int maxTokens, double temperature, int timeoutMs, String useModel) throws Exception {
        return complete(messages, new Opt(useModel, maxTokens, temperature, timeoutMs));
    }

    private Result complete(JSONArray messages, Opt opt) throws Exception {
        long t0 = System.currentTimeMillis();
        if (apiKey.isEmpty()) return fail(t0, "NVIDIA API key is not set (open Settings).", NO_KEY);
        JSONObject payload = new JSONObject()
            .put("model", opt.model).put("messages", messages).put("temperature", opt.temperature)
            .put("top_p", 0.9).put("max_tokens", opt.maxTokens).put("stream", false)
            .put("chat_template_kwargs", new JSONObject().put("enable_thinking", false));
        if (opt.repeatPenalty > 0) payload.put("repetition_penalty", opt.repeatPenalty);
        byte[] data = payload.toString().getBytes(StandardCharsets.UTF_8);
        Result last = fail(t0, "AI request failed.", NO_NETWORK);
        for (int attempt = 0; attempt < opt.tries; attempt++) {
            Awake.hold(60_000);
            if (!NVIDIA.enter(opt.who)) return fail(t0, "The AI service is busy.", 429);
            Awake.hold(opt.timeoutMs + 30_000L);
            HttpURLConnection c = null;
            try {
                c = (HttpURLConnection) new URL(URL_CHAT).openConnection();
                c.setRequestMethod("POST");
                c.setConnectTimeout(10000);
                c.setReadTimeout(opt.timeoutMs);
                c.setDoOutput(true);
                c.setFixedLengthStreamingMode(data.length);
                c.setRequestProperty("Authorization", "Bearer " + apiKey);
                c.setRequestProperty("Content-Type", "application/json");
                c.setRequestProperty("Accept", "application/json");
                try (OutputStream o = c.getOutputStream()) { o.write(data); }
                int code = c.getResponseCode();
                String body = read(code >= 400 ? c.getErrorStream() : c.getInputStream());
                if (code == 400) {                                   // an option this model doesn't know: leave it out
                    String b = body.toLowerCase(java.util.Locale.US);
                    String drop = payload.has("chat_template_kwargs") && b.contains("template") ? "chat_template_kwargs"
                        : payload.has("repetition_penalty") && b.contains("repetition_penalty") ? "repetition_penalty" : null;
                    if (drop != null) {
                        payload.remove(drop);
                        data = payload.toString().getBytes(StandardCharsets.UTF_8);
                        attempt--;
                        continue;
                    }
                }
                if (code == 429) {
                    long after = retryAfter(c);
                    NVIDIA.refused(after);
                    last = fail(t0, "The AI service is busy (too many requests).", 429);
                    last.retryAfterMs = after;
                    continue;
                }
                NVIDIA.accepted();
                if (code == 400 && body.contains("DEGRADED")) code = 503;    // that is how NVIDIA says that the model is down
                if (code >= 500 || code == 408) {
                    last = fail(t0, "The AI service has a problem (" + code + ").", code);
                    if (attempt + 1 < opt.tries) Thread.sleep(1000);
                    continue;
                }
                if (code == 401 || code == 403) return fail(t0, "NVIDIA rejected the API key (check Settings).", code);
                if (code == 404 || code == 410) return fail(t0, "Model '" + opt.model + "' is not available.", code);
                if (code != 200) return fail(t0, "AI error " + code + ": " + body.substring(0, Math.min(120, body.length())), code);
                JSONObject choice = new JSONObject(body).getJSONArray("choices").getJSONObject(0);
                JSONObject message = choice.optJSONObject("message");
                // optString turns a JSON null (the model said nothing) into the word "null"
                String content = message == null || message.isNull("content") ? "" : message.optString("content", "");
                String text = Text.cleanReply(content).replaceAll("(?m)^\\s*-\\s+(LANG|ROMAN)", "$1");
                boolean cut = "length".equals(choice.optString("finish_reason"));
                if (text.isEmpty() && !opt.emptyOk)
                    return fail(t0, cut ? "AI ran out of tokens before answering." : "AI returned an empty answer.", EMPTY);
                Result r = new Result(text, true, "", (int) (System.currentTimeMillis() - t0));
                r.cut = cut;
                return r;
            } catch (SocketTimeoutException e) {
                last = fail(t0, "The AI took too long to answer.", TIMEOUT);
            } catch (java.io.IOException e) {
                last = fail(t0, "Network error: " + e.getClass().getSimpleName() + " (is the internet on?)", NO_NETWORK);
                if (attempt + 1 < opt.tries) Thread.sleep(600);
            } finally {
                if (c != null) c.disconnect();
            }
        }
        return last;
    }

    /** "Retry-After: 20" in milliseconds, 0 if absent. */
    private static long retryAfter(HttpURLConnection c) {
        try { return Math.max(0, Long.parseLong(c.getHeaderField("Retry-After").trim())) * 1000; } catch (Exception e) { return 0; }
    }

    private static Result fail(long t0, String error, int code) {
        Result r = new Result("", false, error, (int) (System.currentTimeMillis() - t0));
        r.code = code;
        return r;
    }

    static String read(InputStream in) throws java.io.IOException {
        if (in == null) return "";
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
        in.close();
        return new String(b.toByteArray(), StandardCharsets.UTF_8);
    }
}
