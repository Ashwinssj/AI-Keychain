package com.aikeychain.app;

import android.content.Context;
import android.content.res.AssetManager;

import org.json.JSONObject;
import org.vosk.Model;
import org.vosk.Recognizer;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Offline speech-to-text on the phone (Vosk). The small English model ships
 * inside the APK and is copied to app storage on first start.
 */
final class Speech {
    static final String MODEL = "vosk-model-small-en-us-0.15";
    static final int RATE = 16000;
    static final double MIN_SECONDS = 0.35, SILENCE_RMS = 40, TARGET_PEAK = 0.80 * 32767, MAX_GAIN = 24.0;

    private final Context ctx;
    private final File modelDir;
    private volatile Model model;
    private volatile String error = "";
    private volatile String state = "not loaded";
    JSONObject lastStats = stats(0, -120, -120, 0, 1, true);

    Speech(Context ctx) {
        this.ctx = ctx;
        this.modelDir = new File(ctx.getFilesDir(), MODEL);
    }

    boolean present() { return new File(modelDir, "conf/model.conf").exists() && new File(modelDir, ".ready").exists(); }
    boolean loaded() { return model != null; }
    String error() { return error; }
    String modelPath() { return modelDir.getAbsolutePath(); }

    JSONObject status() {
        try {
            return new JSONObject().put("model_dir", modelPath()).put("model_present", present())
                .put("loaded", loaded()).put("error", error).put("state", state);
        } catch (Exception e) { return new JSONObject(); }
    }

    /** Copy the bundled model out of the APK (first run), then load it. Safe to call repeatedly. */
    synchronized boolean load() {
        if (model != null) return true;
        try {
            if (!present()) {
                state = "unpacking speech model";
                copyAssetDir(ctx.getAssets(), MODEL, modelDir);
                new File(modelDir, ".ready").createNewFile();
            }
            state = "loading speech model";
            org.vosk.LibVosk.vosk_set_log_level(-1);
            model = new Model(modelPath());
            state = "ready";
            error = "";
            return true;
        } catch (Throwable t) {
            error = "Speech engine failed: " + t.getMessage();
            state = "error";
            return false;
        }
    }

    private static void copyAssetDir(AssetManager am, String src, File dst) throws Exception {
        String[] children = am.list(src);
        if (children == null || children.length == 0) {
            dst.getParentFile().mkdirs();
            try (InputStream in = am.open(src); OutputStream out = new FileOutputStream(dst)) {
                byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            }
            return;
        }
        dst.mkdirs();
        for (String c : children) copyAssetDir(am, src + "/" + c, new File(dst, c));
    }

    // ------------------------------------------------------------------ audio
    static JSONObject stats(double seconds, double peakDb, double rmsDb, int dc, double gain, boolean silent) {
        try {
            return new JSONObject().put("seconds", round(seconds)).put("peak_dbfs", round(peakDb))
                .put("rms_dbfs", round(rmsDb)).put("dc_offset", dc).put("gain", round(gain)).put("silent", silent);
        } catch (Exception e) { return new JSONObject(); }
    }

    private static double round(double v) { return Math.round(v * 100) / 100.0; }
    private static double dbfs(double x) { return 20 * Math.log10(Math.max(x, 1e-9) / 32768.0); }

    /** DC-remove + normalise 16-bit mono PCM (same algorithm as the laptop server). */
    static byte[] condition(byte[] pcm, JSONObject[] statsOut) {
        int n = pcm.length / 2;
        if (n == 0) { statsOut[0] = stats(0, -120, -120, 0, 1, true); return new byte[0]; }
        short[] s = new short[n];
        long sum = 0;
        for (int i = 0; i < n; i++) {
            s[i] = (short) ((pcm[2 * i] & 0xff) | (pcm[2 * i + 1] << 8));
            sum += s[i];
        }
        double dc = (double) sum / n, peak = 0, acc = 0;
        for (int i = 0; i < n; i++) {
            double v = s[i] - dc;
            peak = Math.max(peak, Math.abs(v));
            acc += v * v;
        }
        double rms = Math.sqrt(acc / n);
        boolean silent = rms < SILENCE_RMS;
        double gain = (!silent && peak > 0) ? Math.min(MAX_GAIN, TARGET_PEAK / peak) : 1.0;
        byte[] out = new byte[n * 2];
        for (int i = 0; i < n; i++) {
            int v = (int) Math.max(-32768, Math.min(32767, (s[i] - dc) * gain));
            out[2 * i] = (byte) v;
            out[2 * i + 1] = (byte) (v >> 8);
        }
        statsOut[0] = stats((double) n / RATE, dbfs(peak), dbfs(rms), (int) dc, gain, silent);
        return out;
    }

    /** Offline English recognition of already-conditioned PCM. Throws if the engine isn't available. */
    String recognizeOffline(byte[] clean) throws Exception {
        if (!load()) throw new Exception(error);
        try (Recognizer rec = new Recognizer(model, RATE)) {
            for (int i = 0; i < clean.length; i += 8000) {
                int len = Math.min(8000, clean.length - i);
                byte[] chunk = new byte[len];
                System.arraycopy(clean, i, chunk, 0, len);
                rec.acceptWaveForm(chunk, len);
            }
            return new JSONObject(rec.getFinalResult()).optString("text", "").trim();
        }
    }

    static byte[] wavBytes(byte[] pcm) throws Exception {
        java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream(pcm.length + 44);
        writeWavTo(o, pcm);
        return o.toByteArray();
    }

    static void writeWav(File f, byte[] pcm) throws Exception {
        f.getParentFile().mkdirs();
        try (FileOutputStream o = new FileOutputStream(f)) { writeWavTo(o, pcm); }
    }

    private static void writeWavTo(OutputStream o, byte[] pcm) throws Exception {
        {
            int dataLen = pcm.length, byteRate = RATE * 2;
            o.write(new byte[] {'R', 'I', 'F', 'F'});
            le32(o, 36 + dataLen);
            o.write(new byte[] {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
            le32(o, 16); le16(o, 1); le16(o, 1); le32(o, RATE); le32(o, byteRate); le16(o, 2); le16(o, 16);
            o.write(new byte[] {'d', 'a', 't', 'a'});
            le32(o, dataLen);
            o.write(pcm);
        }
    }

    private static void le32(OutputStream o, int v) throws Exception { o.write(new byte[] {(byte) v, (byte) (v >> 8), (byte) (v >> 16), (byte) (v >> 24)}); }
    private static void le16(OutputStream o, int v) throws Exception { o.write(new byte[] {(byte) v, (byte) (v >> 8)}); }
}
