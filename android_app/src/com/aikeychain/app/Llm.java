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

    static final class Result {
        final String text, error;
        final boolean ok;
        final int latencyMs;
        Result(String text, boolean ok, String error, int latencyMs) {
            this.text = text; this.ok = ok; this.error = error; this.latencyMs = latencyMs;
        }
    }

    private final String apiKey, model, sttModel;
    String geminiKey = "", geminiModel = "gemini-flash-latest";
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

    /** Speech-to-text of a WAV recording from the keychain mic (NVIDIA omni model). */
    Result transcribe(byte[] wav, String lang) throws Exception { return transcribe(wav, lang, "", ""); }

    Result transcribe(byte[] wav, String lang, String prior) throws Exception { return transcribe(wav, lang, prior, ""); }

    /** hints: names the speaker may say (the call list), so they come out spelled right. */
    static String namesHint(String hints) {
        if (hints == null || hints.trim().isEmpty()) return "";
        String h = hints.trim();
        int bar = h.indexOf('|');                  // "context|names"
        String context = bar >= 0 ? h.substring(0, bar).trim() : "", names = bar >= 0 ? h.substring(bar + 1).trim() : h;
        String out = context.isEmpty() ? "" : " " + context;
        if (!names.isEmpty()) out += " Names the speaker may say: " + names
            + ". When you hear one of them, spell it exactly like that; never write a name that wasn't spoken.";
        return out;
    }

    /** Speech-to-text with Google Gemini (optional key); used first when a key is set. */
    Result geminiTranscribe(byte[] wav, String lang, String prior) { return geminiTranscribe(wav, lang, prior, ""); }

    Result geminiTranscribe(byte[] wav, String lang, String prior, String hints) {
        long t0 = System.currentTimeMillis();
        HttpURLConnection c = null;
        try {
            String ins;
            switch (lang) {
                case "hi": ins = "Transcribe this Hindi speech. Write Hindi in Devanagari script; English words may stay in English."; break;
                case "mr": ins = "Transcribe this Marathi speech. Write Marathi in Devanagari script; English words may stay in English."; break;
                case "en": ins = "Transcribe this English speech (Indian accent)."; break;
                default: ins = "Transcribe this speech. The speaker may use English, Hindi or Marathi, possibly mixed. "
                    + "Write Hindi and Marathi in Devanagari script and English in Latin letters.";
            }
            ins += " Output only the exact words spoken, with no quotes, labels or explanation. If there is no clear "
                + "speech, output nothing. Never guess or invent words." + namesHint(hints);
            if (prior != null && !prior.trim().isEmpty()) {
                String tail = prior.length() > 200 ? prior.substring(prior.length() - 200) : prior;
                ins += " This audio continues a recording whose earlier part was: \"" + tail.replace("\"", "'")
                    + "\". Transcribe ONLY the new audio.";
            }
            JSONObject payload = new JSONObject()
                .put("system_instruction", new JSONObject().put("parts", new JSONArray().put(new JSONObject().put("text", ins))))
                .put("contents", new JSONArray().put(new JSONObject().put("role", "user").put("parts", new JSONArray()
                    .put(new JSONObject().put("inline_data", new JSONObject().put("mime_type", "audio/wav")
                        .put("data", android.util.Base64.encodeToString(wav, android.util.Base64.NO_WRAP))))
                    .put(new JSONObject().put("text", "Transcribe this audio.")))))
                .put("generationConfig", new JSONObject().put("temperature", 0).put("maxOutputTokens", 2048));
            c = (HttpURLConnection) new URL("https://generativelanguage.googleapis.com/v1beta/models/" + geminiModel + ":generateContent").openConnection();
            c.setRequestMethod("POST");
            c.setConnectTimeout(10000);
            c.setReadTimeout(60000);
            c.setDoOutput(true);
            c.setRequestProperty("x-goog-api-key", geminiKey);
            c.setRequestProperty("Content-Type", "application/json");
            try (OutputStream o = c.getOutputStream()) { o.write(payload.toString().getBytes(StandardCharsets.UTF_8)); }
            int code = c.getResponseCode();
            String body = read(code >= 400 ? c.getErrorStream() : c.getInputStream());
            if (code != 200) {
                String msg = body;
                try { msg = new JSONObject(body).getJSONObject("error").optString("message", body); } catch (Exception ignored) { }
                return fail(t0, "Gemini error " + code + ": " + msg.substring(0, Math.min(140, msg.length())));
            }
            StringBuilder text = new StringBuilder();
            JSONArray cands = new JSONObject(body).optJSONArray("candidates");
            if (cands != null && cands.length() > 0) {
                JSONObject content = cands.getJSONObject(0).optJSONObject("content");
                JSONArray parts = content == null ? null : content.optJSONArray("parts");
                for (int i = 0; parts != null && i < parts.length(); i++) {
                    JSONObject part = parts.getJSONObject(i);
                    if (!part.optBoolean("thought")) text.append(part.optString("text"));
                }
            }
            String t = text.toString().trim().replaceAll("^(?i)(transcript(ion)?\\s*:)\\s*", "").replaceAll("^[\"“”']+|[\"“”']+$", "").trim();
            if (t.matches("(?i)^[\\[(]?(no (clear )?speech|silence|inaudible|empty)[^\\w]*[\\])]?\\.?$")) t = "";
            return new Result(t, true, "", (int) (System.currentTimeMillis() - t0));
        } catch (Exception e) {
            return fail(t0, "Gemini network error: " + e.getClass().getSimpleName());
        } finally {
            if (c != null) c.disconnect();
        }
    }

    /** @param prior words already transcribed earlier in the same recording (context only). */
    Result transcribe(byte[] wav, String lang, String prior, String hints) throws Exception {
        if (!geminiKey.isEmpty()) {
            Result g = geminiTranscribe(wav, lang, prior, hints);
            if (g.ok) return g;
            android.util.Log.i("AIKC", "[stt] " + g.error + " - falling back to the NVIDIA speech model");
        }
        String system;
        switch (lang) {
            case "hi":
                system = "You are a Hindi speech-to-text engine. You always write Hindi in Devanagari script "
                    + "(for example: नमस्ते, आप कैसे हैं?), never in Latin letters. English words may stay in English.";
                break;
            case "mr":
                system = "You are a Marathi (मराठी) speech-to-text engine. The audio is Marathi, not Hindi. You always "
                    + "write Marathi in Devanagari script (for example: नमस्कार, तुम्ही कसे आहात?), never in Latin letters.";
                break;
            case "en":
                system = "You are an English speech-to-text engine. The speaker has an Indian accent.";
                break;
            default:
                system = "You are a speech-to-text engine for English, Hindi and Marathi (the speaker may mix them). "
                    + "Write Hindi and Marathi in Devanagari script (for example: नमस्ते, आप कैसे हैं? / नमस्कार, तुम्ही कसे आहात?) "
                    + "and English in Latin letters.";
        }
        system += " Output only the exact transcript, with no quotes or explanation. If there is no clear speech, output nothing."
            + namesHint(hints);
        if (prior != null && !prior.trim().isEmpty()) {
            String tail = prior.length() > 200 ? prior.substring(prior.length() - 200) : prior;
            system += " This audio continues a recording whose earlier part was: \"" + tail.replace("\"", "'")
                + "\". Transcribe ONLY the new audio; do not repeat the earlier words.";
        }
        JSONArray content = new JSONArray()
            .put(new JSONObject().put("type", "input_audio").put("input_audio",
                new JSONObject().put("data", android.util.Base64.encodeToString(wav, android.util.Base64.NO_WRAP)).put("format", "wav")))
            .put(new JSONObject().put("type", "text").put("text", "Transcribe this audio."));
        JSONArray msgs = new JSONArray().put(msg("system", system))
            .put(new JSONObject().put("role", "user").put("content", content));
        Result r = complete(msgs, 300, 0.0, 60000, sttModel);
        if (!r.ok) return r;
        String t = r.text.trim().replaceAll("^(?i)(transcript(ion)?\\s*:)\\s*", "").replaceAll("^[\"“”']+|[\"“”']+$", "").trim();
        if (t.matches("(?i)^[\\[(]?(no (clear )?speech|silence|inaudible|empty)[^\\w]*[\\])]?\\.?$")) t = "";
        return new Result(t, true, "", r.latencyMs);
    }

    /** CLEAR / FAINT / NONE: can the model actually understand speech in this clip? */
    String clarity(byte[] wav) throws Exception {
        JSONArray content = new JSONArray()
            .put(new JSONObject().put("type", "input_audio").put("input_audio",
                new JSONObject().put("data", android.util.Base64.encodeToString(wav, android.util.Base64.NO_WRAP)).put("format", "wav")))
            .put(new JSONObject().put("type", "text").put("text",
                "Listen to this audio. Can you clearly hear a person speaking words that you can understand? Answer with "
                + "exactly one word: CLEAR (speech is easy to understand), FAINT (speech is too quiet, distant or unclear "
                + "to understand), or NONE (no speech, only noise)."));
        Result r = complete(new JSONArray().put(new JSONObject().put("role", "user").put("content", content)), 8, 0.0, 30000, sttModel);
        if (!r.ok) return "CLEAR";                       // can't check: don't block real speech
        String t = r.text.toUpperCase(java.util.Locale.US);
        return t.contains("NONE") ? "NONE" : t.contains("FAINT") ? "FAINT" : "CLEAR";
    }

    static final String NOTES_PROMPT =
        "You are an expert meeting note taker. You get the transcript of a meeting or a spoken note. It comes from "
      + "speech recognition, so words may be misheard, and it may mix English, Hindi and Marathi. Work out what was "
      + "meant and write clear, faithful notes. Never invent facts, names, numbers or decisions that are not in the "
      + "transcript. Return ONLY a JSON object with these keys:\n"
      + "  \"title\": short title, max 8 words\n"
      + "  \"summary\": 2-3 sentence summary\n"
      + "  \"key_points\": array of short strings (the main points, in order)\n"
      + "  \"decisions\": array of short strings (empty array if none)\n"
      + "  \"action_items\": array of short strings like \"Owner: task (deadline)\" (empty array if none)\n"
      + "  \"oled\": the summary again in plain ASCII Latin letters only (romanized if not English), max 280 characters\n"
      + "  \"language\": \"en\", \"hi\" or \"mr\" - the language you wrote the notes in";

    /** @param lang auto | en | hi | mr */
    Result meetingNotes(String transcript, String lang) throws Exception {
        String rule;
        switch (lang) {
            case "hi": rule = " Write the notes in Hindi (Devanagari script)."; break;
            case "mr": rule = " Write the notes in Marathi (Devanagari script)."; break;
            case "en": rule = " Write the notes in English."; break;
            default: rule = " Write the notes in the main language of the meeting (Hindi and Marathi in Devanagari script).";
        }
        JSONArray msgs = new JSONArray().put(msg("system", NOTES_PROMPT + rule))
            .put(msg("user", "Transcript:\n" + transcript));
        return complete(msgs, 1400, 0.2, 90000, model);
    }

    /** Shrink one part of a very long transcript to its facts (used before the final notes pass). */
    Result condense(String part) throws Exception {
        JSONArray msgs = new JSONArray()
            .put(msg("system", "Condense this part of a meeting transcript into a compact list of every fact, point, "
                + "decision, name, number, date and action item mentioned. Keep the original language. Do not add anything."))
            .put(msg("user", part));
        return complete(msgs, 900, 0.2, 90000, model);
    }

    private static JSONObject msg(String role, String content) throws Exception {
        return new JSONObject().put("role", role).put("content", content);
    }

    private Result complete(JSONArray messages, int maxTokens, double temperature, int timeoutMs, String useModel) throws Exception {
        long t0 = System.currentTimeMillis();
        if (apiKey.isEmpty()) return fail(t0, "NVIDIA API key is not set (open Settings).");
        JSONObject payload = new JSONObject()
            .put("model", useModel).put("messages", messages).put("temperature", temperature)
            .put("top_p", 0.9).put("max_tokens", maxTokens).put("stream", false)
            .put("chat_template_kwargs", new JSONObject().put("enable_thinking", false));
        String lastErr = "AI request failed.";
        for (int attempt = 0; attempt < 2; attempt++) {
            HttpURLConnection c = null;
            try {
                c = (HttpURLConnection) new URL(URL_CHAT).openConnection();
                c.setRequestMethod("POST");
                c.setConnectTimeout(10000);
                c.setReadTimeout(timeoutMs);
                c.setDoOutput(true);
                c.setRequestProperty("Authorization", "Bearer " + apiKey);
                c.setRequestProperty("Content-Type", "application/json");
                c.setRequestProperty("Accept", "application/json");
                try (OutputStream o = c.getOutputStream()) { o.write(payload.toString().getBytes(StandardCharsets.UTF_8)); }
                int code = c.getResponseCode();
                String body = read(code >= 400 ? c.getErrorStream() : c.getInputStream());
                if (code == 400 && payload.has("chat_template_kwargs") && body.toLowerCase().contains("template")) {
                    payload.remove("chat_template_kwargs");
                    attempt--;
                    continue;
                }
                if ((code == 429 || code >= 500) && attempt == 0) { lastErr = "AI service busy (" + code + ")."; Thread.sleep(1000); continue; }
                if (code == 401 || code == 403) return fail(t0, "NVIDIA rejected the API key (check Settings).");
                if (code == 404 || code == 410) return fail(t0, "Model '" + useModel + "' is not available.");
                if (code != 200) return fail(t0, "AI error " + code + ": " + body.substring(0, Math.min(120, body.length())));
                JSONObject choice = new JSONObject(body).getJSONArray("choices").getJSONObject(0);
                String content = choice.optJSONObject("message") == null ? "" : choice.getJSONObject("message").optString("content", "");
                String text = Text.cleanReply(content).replaceAll("(?m)^\\s*-\\s+(LANG|ROMAN)", "$1");
                if (text.isEmpty()) {
                    return fail(t0, "length".equals(choice.optString("finish_reason"))
                        ? "AI ran out of tokens before answering." : "AI returned an empty answer.");
                }
                return new Result(text, true, "", (int) (System.currentTimeMillis() - t0));
            } catch (SocketTimeoutException e) {
                lastErr = "The AI took too long to answer.";
            } catch (java.io.IOException e) {
                lastErr = "Network error: " + e.getClass().getSimpleName() + " (is mobile data on?)";
                Thread.sleep(600);
            } finally {
                if (c != null) c.disconnect();
            }
        }
        return fail(t0, lastErr);
    }

    private static Result fail(long t0, String error) {
        return new Result("", false, error, (int) (System.currentTimeMillis() - t0));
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
