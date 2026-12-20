package com.aikeychain.app;

import android.content.Context;
import android.os.Bundle;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;

import java.io.File;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Google Text-to-Speech used ONLY to render test sentences into WAV files for the
 * recognition self-test tools. Nothing is ever played on the phone's speaker.
 */
final class Voice implements TextToSpeech.OnInitListener {
    private final Brain brain;
    private final TextToSpeech tts;
    private volatile boolean ready;
    private volatile CountDownLatch synthDone;

    Voice(Context ctx, Brain brain) {
        this.brain = brain;
        this.tts = new TextToSpeech(ctx, this, "com.google.android.tts");
        tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
            @Override public void onStart(String id) { }
            @Override public void onDone(String id) { if (synthDone != null && id.startsWith("synth")) synthDone.countDown(); }
            @Override public void onError(String id) { if (synthDone != null && id.startsWith("synth")) synthDone.countDown(); }
        });
    }

    @Override
    public void onInit(int status) {
        ready = status == TextToSpeech.SUCCESS;
        brain.log("tts", ready ? "Google voice ready" : "text-to-speech engine unavailable", ready ? "info" : "warn");
    }

    boolean ready() { return ready; }

    static Locale locale(String lang) {
        switch (lang) {
            case "hi": return new Locale("hi", "IN");
            case "mr": return new Locale("mr", "IN");
            default: return new Locale("en", "IN");
        }
    }

    /** @return null if fine, else a problem description (e.g. voice data not installed). */
    synchronized String setLanguage(String lang) {
        if (!ready) return "text-to-speech is not ready";
        int r = tts.setLanguage(locale(lang));
        if (r == TextToSpeech.LANG_MISSING_DATA || r == TextToSpeech.LANG_NOT_SUPPORTED) {
            String name = "hi".equals(lang) ? "Hindi" : "mr".equals(lang) ? "Marathi" : "English (India)";
            return name + " voice not installed: Android Settings > Text-to-speech > Google > Install voice data";
        }
        return null;
    }

    /** Render text to a WAV file (used by the speech self-test). */
    File synthToFile(String text, String lang, File out) throws Exception {
        synchronized (this) {
            String problem = setLanguage(lang);
            if (problem != null) throw new Exception(problem);
            synthDone = new CountDownLatch(1);
            int r = tts.synthesizeToFile(text, new Bundle(), out, "synth" + System.nanoTime());
            if (r != TextToSpeech.SUCCESS) throw new Exception("could not synthesize");
        }
        if (!synthDone.await(20, TimeUnit.SECONDS)) throw new Exception("text-to-speech timed out");
        return out;
    }
}
