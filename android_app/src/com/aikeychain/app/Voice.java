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
 * Google Text-to-Speech, used ONLY to write test sentences into WAV files for the recognition self-test tools.
 * Nothing is ever played on the phone's speaker. The speech engine is a program of its own that needs about 90 MB:
 * it runs only while a sentence is being written.
 */
final class Voice {
    private final Context ctx;

    Voice(Context ctx) { this.ctx = ctx; }

    private static Locale locale(String lang) {
        switch (lang) {
            case "hi": return new Locale("hi", "IN");
            case "mr": return new Locale("mr", "IN");
            default: return new Locale("en", "IN");
        }
    }

    /** Write a sentence to a WAV file (used by the speech self-test). */
    synchronized File synthToFile(String text, String lang, File out) throws Exception {
        CountDownLatch opened = new CountDownLatch(1), written = new CountDownLatch(1);
        int[] status = {TextToSpeech.ERROR};
        TextToSpeech tts = new TextToSpeech(ctx, s -> { status[0] = s; opened.countDown(); }, "com.google.android.tts");
        try {
            if (!opened.await(10, TimeUnit.SECONDS) || status[0] != TextToSpeech.SUCCESS) throw new Exception("text-to-speech is not available");
            int r = tts.setLanguage(locale(lang));
            if (r == TextToSpeech.LANG_MISSING_DATA || r == TextToSpeech.LANG_NOT_SUPPORTED) {
                String name = "hi".equals(lang) ? "Hindi" : "mr".equals(lang) ? "Marathi" : "English (India)";
                throw new Exception(name + " voice not installed: Android Settings > Text-to-speech > Google > Install voice data");
            }
            tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
                @Override public void onStart(String id) { }
                @Override public void onDone(String id) { written.countDown(); }
                @Override public void onError(String id) { status[0] = TextToSpeech.ERROR; written.countDown(); }
            });
            if (tts.synthesizeToFile(text, new Bundle(), out, "test") != TextToSpeech.SUCCESS) throw new Exception("could not synthesize");
            if (!written.await(20, TimeUnit.SECONDS)) throw new Exception("text-to-speech timed out");
            if (status[0] != TextToSpeech.SUCCESS) throw new Exception("could not synthesize");
            return out;
        } finally {
            tts.shutdown();
        }
    }
}
