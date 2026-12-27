package com.aikeychain.app;

import android.content.Context;
import android.content.res.AssetManager;

import org.json.JSONArray;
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
    // SILENCE_RMS 10 = -70 dBFS (the mic's own hiss is ~-81). It was 40 (-58 dBFS), which threw away a voice
    // 2 m away in the open. MAX_GAIN 100 brings such a voice to a normal level for the speech model (was 24).
    static final double MIN_SECONDS = 0.35, SILENCE_RMS = 10, TARGET_PEAK = 0.80 * 32767, MAX_GAIN = 100.0;

    private final Context ctx;
    private final File modelDir;
    private volatile Model model;
    private volatile String error = "";
    private volatile String state = "ready to load";
    private volatile long lastUse;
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

    /** Copy the bundled model out of the APK (first run). */
    synchronized boolean unpack() {
        if (present()) return true;
        try {
            state = "unpacking speech model";
            copyAssetDir(ctx.getAssets(), MODEL, modelDir);
            new File(modelDir, ".ready").createNewFile();
            state = "ready to load";
            return true;
        } catch (Throwable t) {
            error = "Speech engine failed: " + t.getMessage();
            state = "error";
            return false;
        }
    }

    /**
     * Give its memory back when it wasn't used for a while. The model needs 160 MB, four fifths of the whole app:
     * keeping it loaded "just in case" made the phone kill the app several times a day.
     */
    synchronized void unloadIfIdle(long ms) {
        if (model == null || System.currentTimeMillis() - lastUse < ms) return;
        model.close();
        model = null;
        state = "ready to load";
    }

    /** Load the offline model. Safe to call repeatedly. */
    synchronized boolean load() {
        lastUse = System.currentTimeMillis();
        if (model != null) return true;
        if (!unpack()) return false;
        try {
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

    /**
     * Bring a stretch of a meeting to a steady level. The loud speech sets it, not a single click or a cough:
     * those rare peaks are rounded off. @return null if nothing in it is louder than the mic's own hiss
     */
    static byte[] level(byte[] pcm) {
        int n = pcm.length / 2;
        if (n == 0) return null;
        double sum = 0, acc = 0;
        for (int i = 0; i < n; i++) sum += (short) ((pcm[2 * i] & 0xff) | (pcm[2 * i + 1] << 8));
        double dc = sum / n;
        int[] hist = new int[65537];
        for (int i = 0; i < n; i++) {
            double v = (short) ((pcm[2 * i] & 0xff) | (pcm[2 * i + 1] << 8)) - dc;
            acc += v * v;
            hist[(int) Math.min(65536, Math.abs(v))]++;
        }
        int loud = 65536, left = (int) (n * 0.003);
        while (loud > 0 && (left -= hist[loud]) >= 0) loud--;
        double rms = Math.sqrt(acc / n);
        if (rms < SILENCE_RMS && n > 10 * RATE) {                        // nearly all silence, but one short remark in it counts (0.3 s)
            float[] db = loudness(pcm);
            java.util.Arrays.sort(db);
            rms = Math.pow(10, db[db.length - 19] / 20);
        }
        if (rms < SILENCE_RMS || loud < 1) return null;
        double gain = Math.min(MAX_GAIN, 0.35 * 32767 / loud) / 32767;
        byte[] out = new byte[n * 2];
        for (int i = 0; i < n; i++) {
            double v = ((short) ((pcm[2 * i] & 0xff) | (pcm[2 * i + 1] << 8)) - dc) * gain, a = Math.abs(v);
            if (a > 0.6) v = Math.signum(v) * (0.6 + 0.4 * Math.tanh((a - 0.6) / 0.4));
            int s = (int) (v * 32767);
            out[2 * i] = (byte) s;
            out[2 * i + 1] = (byte) (s >> 8);
        }
        return out;
    }

    /** Offline English recognition of already-conditioned PCM. Throws if the engine isn't available. */
    synchronized String recognizeOffline(byte[] clean) throws Exception {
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

    /**
     * 2nd-order Butterworth high-pass (120 Hz) with state, for a live stream. Removes wind and traffic
     * rumble, which otherwise lift the measured room noise and hide quiet speech. Speech starts at ~120 Hz.
     */
    static final class HighPass {
        private final double b0, b1, b2, a1, a2;
        private double x1, x2, y1, y2;

        HighPass(double fc) {
            double w0 = 2 * Math.PI * fc / RATE, alpha = Math.sin(w0) / Math.sqrt(2), cw = Math.cos(w0), a0 = 1 + alpha;
            b0 = (1 + cw) / 2 / a0; b1 = -(1 + cw) / a0; b2 = (1 + cw) / 2 / a0; a1 = -2 * cw / a0; a2 = (1 - alpha) / a0;
        }

        void reset() { x1 = x2 = y1 = y2 = 0; }

        byte[] process(byte[] in, int off, int len) {
            int n = len / 2;
            byte[] out = new byte[n * 2];
            for (int i = 0; i < n; i++) {
                double x = (short) ((in[off + 2 * i] & 0xff) | (in[off + 2 * i + 1] << 8));
                double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1; x1 = x; y2 = y1; y1 = y;
                int v = (int) Math.max(-32768, Math.min(32767, Math.round(y)));
                out[2 * i] = (byte) v;
                out[2 * i + 1] = (byte) (v >> 8);
            }
            return out;
        }
    }

    /**
     * How good a recording is, measured on the RAW audio (before the auto gain), in dBFS:
     * voice level, background noise, signal-to-noise, seconds of speech, wind/rumble share, clipping.
     */
    static JSONObject report(byte[] pcm) {
        int n = pcm.length / 2, frames = n / 256;
        JSONObject r = new JSONObject();
        try {
            r.put("seconds", round((double) n / RATE));
            if (frames < 4) return r.put("verdict", "too short");
            short[] s = new short[n];
            double mean = 0;
            for (int i = 0; i < n; i++) { s[i] = (short) ((pcm[2 * i] & 0xff) | (pcm[2 * i + 1] << 8)); mean += s[i]; }
            mean /= n;
            float[] db = new float[frames];
            int clipped = 0;
            for (int f = 0; f < frames; f++) {
                double acc = 0;
                for (int i = f * 256; i < f * 256 + 256; i++) {
                    double v = s[i] - mean;
                    acc += v * v;
                    if (Math.abs(s[i]) >= 32760) clipped++;
                }
                db[f] = (float) (20 * Math.log10(Math.max(Math.sqrt(acc / 256), 1)));
            }
            float[] sorted = db.clone();
            java.util.Arrays.sort(sorted);
            double floor = sorted[(int) (frames * 0.15)];
            double pw = 0;
            int speech = 0;
            for (float d : db) if (d > Math.max(floor + 9, 30)) { pw += Math.pow(10, d / 10); speech++; }
            double voice = speech > 0 ? 10 * Math.log10(pw / speech) : floor;
            // wind / rumble share = energy the 120 Hz high-pass removes
            HighPass hp = new HighPass(120);
            byte[] f = hp.process(pcm, 0, pcm.length);
            double eRaw = 0, eHp = 0;
            for (int i = 0; i < n; i++) {
                double v = s[i] - mean, h = (short) ((f[2 * i] & 0xff) | (f[2 * i + 1] << 8));
                eRaw += v * v;
                eHp += h * h;
            }
            double wind = eRaw > 0 ? Math.max(0, 1 - eHp / eRaw) : 0;
            final double FS = 90.309;                       // 20*log10(32768): int16 units -> dBFS
            double snr = voice - floor, voiceFs = voice - FS, noiseFs = floor - FS, speechS = speech * 0.016;
            r.put("voice_dbfs", round(voiceFs)).put("noise_dbfs", round(noiseFs)).put("snr_db", round(snr))
                .put("speech_s", round(speechS)).put("wind_pct", Math.round(wind * 100))
                .put("clip_pct", round(100.0 * clipped / n));
            JSONArray tips = new JSONArray();
            String verdict;
            if (speechS < 0.3) { verdict = "no speech heard"; tips.put("Nothing louder than the background - speak closer to the keychain."); }
            else if (snr >= 20 && voiceFs >= -52) verdict = "good";
            else if (snr >= 12) verdict = "fair";
            else verdict = "poor";
            if (speechS >= 0.3 && voiceFs < -55) tips.put("Your voice is faint: keep the keychain within about 50 cm, mic hole facing you.");
            if (speechS >= 0.3 && snr < 15 && noiseFs > -65) tips.put("Loud background: move away from the noise or closer to the speaker.");
            if (wind > 0.3) tips.put("Wind or rumble: shield the mic hole (a small foam cover helps a lot outdoors).");
            if (100.0 * clipped / n > 0.5) tips.put("Too loud or too close: some audio clipped.");
            r.put("verdict", verdict).put("tips", tips);
        } catch (Exception ignored) { }
        return r;
    }

    /**
     * Seconds of talking in a stretch of (high-passed) audio: frames 6 dB above its quietest tenth, gaps up to 300 ms
     * filled. 0 = steady background only, -1 = can't tell voice and background apart.
     */
    static double talkSeconds(byte[] pcm) {
        float[] db = loudness(pcm);
        int n = db.length;
        if (n < 8) return -1;
        float[] s = db.clone();
        java.util.Arrays.sort(s);
        float floor = s[n / 10], loud = s[n - 1 - n / 20];
        if (n > 19) loud = Math.max(loud, s[n - 19] - 6);                 // one short remark in a long quiet stretch (as in WindowCutter)
        if (loud - floor < 3) return 0;
        if (loud - floor < 9) return -1;
        float limit = Math.max(floor + 6, 24);                            // the mic's own hiss is at 9-13 dB, a quiet voice far away at 28
        int count = 0, last = -1000;
        for (int f = 0; f < n; f++) {
            if (db[f] <= limit) continue;
            int gap = f - last - 1;
            count += 1 + (gap <= 18 ? gap : 0);
            last = f;
        }
        return count * 0.016;
    }

    /** Loudness of every 16 ms frame in dB (int16 units: 90 = full scale). */
    static float[] loudness(byte[] pcm) {
        float[] db = new float[pcm.length / 512];
        for (int f = 0; f < db.length; f++) {
            double acc = 0;
            for (int i = f * 512; i < f * 512 + 512; i += 2) {
                double v = (short) ((pcm[i] & 0xff) | (pcm[i + 1] << 8));
                acc += v * v;
            }
            db[f] = (float) (20 * Math.log10(Math.max(Math.sqrt(acc / 256), 1)));
        }
        return db;
    }

    /** Where to split a stretch in two: the quietest 160 ms of its middle half. @return byte offset */
    static int quietMiddle(byte[] pcm) {
        float[] db = loudness(pcm);
        int best = db.length / 2;
        double least = Double.MAX_VALUE;
        for (int i = db.length / 4; i + 10 <= db.length * 3 / 4; i++) {
            double sum = 0;
            for (int k = 0; k < 10; k++) sum += db[i + k];
            if (sum < least) { least = sum; best = i + 5; }
        }
        return best * 512;
    }

    /** Seconds of 16 ms frames louder than db (int16 units: 22 = -68 dBFS, just above the mic's own hiss). */
    static double secondsAbove(byte[] pcm, double db) {
        int n = pcm.length / 2, frames = n / 256, count = 0;
        for (int f = 0; f < frames; f++) {
            double acc = 0;
            for (int i = f * 256; i < f * 256 + 256; i++) {
                double v = (short) ((pcm[2 * i] & 0xff) | (pcm[2 * i + 1] << 8));
                acc += v * v;
            }
            if (20 * Math.log10(Math.max(Math.sqrt(acc / 256), 1)) > db) count++;
        }
        return count * 0.016;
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
