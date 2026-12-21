package com.aikeychain.app;

import android.Manifest;
import android.app.Notification;
import android.content.Context;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Parcelable;
import android.provider.ContactsContract;
import android.service.notification.StatusBarNotification;
import android.telecom.TelecomManager;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/** Things AI Chat can do on the phone: find a contact, place a call, read a notification. */
final class Phone {
    private Phone() { }

    static boolean canCall(Context c) {
        return c.checkSelfPermission(Manifest.permission.CALL_PHONE) == PackageManager.PERMISSION_GRANTED;
    }

    static boolean canReadContacts(Context c) {
        return c.checkSelfPermission(Manifest.permission.READ_CONTACTS) == PackageManager.PERMISSION_GRANTED;
    }

    // ------------------------------------------------------------------ contacts
    static final class Match {
        final String name, number, label;
        final int score;
        Match(String name, String number, String label, int score) {
            this.name = name; this.number = number; this.label = label; this.score = score;
        }
    }

    /** Lower-case Latin letters, digits and single spaces; Devanagari is romanized first. */
    static String norm(String s) {
        if (s == null) return "";
        if (Text.hasDevanagari(s)) s = Text.romanize(s);
        s = s.toLowerCase(Locale.US).replaceAll("[^a-z0-9 ]", " ").replaceAll("\\s+", " ").trim();
        return s;
    }

    private static final Set<String> HONORIFICS = new HashSet<>(java.util.Arrays.asList(
        "ji", "jee", "bhai", "bhaiya", "sir", "madam", "mam", "maam", "di", "didi", "tai", "dada", "saheb", "sahab", "mr", "mrs", "ms", "dr"));

    /** What was said, normalized, plus the same without honorifics ("rahul bhai" -> "rahul"). */
    static List<String> queries(String who, List<String> alts) {
        List<String> queries = new ArrayList<>();
        for (String q : concat(who, alts)) {
            String n = norm(q);
            if (n.isEmpty() || queries.contains(n)) continue;
            queries.add(n);
            List<String> keep = new ArrayList<>();
            for (String t : n.split(" ")) if (!HONORIFICS.contains(t)) keep.add(t);
            String stripped = String.join(" ", keep);
            if (!stripped.isEmpty() && !queries.contains(stripped)) queries.add(stripped);
        }
        return queries;
    }

    // Family words that mean the same person in English / Hindi / Marathi.
    private static final String[][] RELATIONS = {
        {"mom", "mommy", "mummy", "mumma", "mother", "maa", "ma", "aai", "aayi", "amma", "ammi", "mataji", "mai"},
        {"dad", "daddy", "papa", "pappa", "father", "baba", "pitaji", "abba", "bapu", "pita"},
        {"bhai", "bhaiya", "brother", "bro", "dada"},
        {"didi", "tai", "sister", "sis", "behen", "ben"},
    };

    private static int relation(String n) {
        for (int g = 0; g < RELATIONS.length; g++) for (String r : RELATIONS[g]) if (r.equals(n)) return g;
        return -1;
    }

    /**
     * The AI's "other spellings" are only trusted when they really are the same name (spelled alike) or the
     * same family word in another language. It once listed every name on the call list as an "alternative"
     * for "Ashwin", and Dad matched first.
     */
    static List<String> sameNameAlts(String who, List<String> alts) {
        List<String> keep = new ArrayList<>();
        String w = norm(who);
        if (alts == null || w.isEmpty()) return keep;
        int rel = relation(w);
        for (String a : alts) {
            String n = norm(a);
            if (n.isEmpty() || n.equals(w)) continue;
            boolean sameRelation = rel >= 0 && relation(n) == rel;
            boolean spelledAlike = similarity(phonetic(n), phonetic(w)) >= 0.85;   // Rahool = Rahul, not Rohit = Rohan
            if (sameRelation || spelledAlike) keep.add(a);
        }
        return keep;
    }

    /** People in the phone's contact book named like who (for "add them to your call list?"), best first. */
    static List<Match> searchContacts(Context ctx, String who, int max) {
        List<Match> out = new ArrayList<>();
        if (!canReadContacts(ctx)) return out;
        List<String> qs = queries(who, null);
        if (qs.isEmpty()) return out;
        String first = qs.get(qs.size() - 1).split(" ")[0];
        if (first.length() < 3) return out;
        String like = "%" + first.substring(0, Math.min(4, first.length())) + "%";   // "ashw" finds Ashwin, Ashwini
        String[] proj = { ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME, ContactsContract.CommonDataKinds.Phone.NUMBER };
        Set<String> seen = new HashSet<>();
        try (Cursor cur = ctx.getContentResolver().query(ContactsContract.CommonDataKinds.Phone.CONTENT_URI, proj,
                ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME + " LIKE ?", new String[] { like }, null)) {
            while (cur != null && cur.moveToNext()) {
                String name = cur.getString(0), number = cur.getString(1);
                if (name == null || number == null || !seen.add(digits(number))) continue;
                int best = 0;
                for (String q : qs) best = Math.max(best, score(norm(name), q));
                if (best >= 60) out.add(new Match(name, number, "", best));
            }
        } catch (Exception e) {
            return out;
        }
        Collections.sort(out, (x, y) -> y.score != x.score ? y.score - x.score : x.name.length() - y.name.length());
        return out.size() > max ? new ArrayList<>(out.subList(0, max)) : out;
    }

    static String digits(String number) {
        String d = number == null ? "" : number.replaceAll("[^0-9]", "");
        return d.length() > 10 ? d.substring(d.length() - 10) : d;
    }

    /**
     * People on the user's call list ({name, number, nick} - nick = "Aai, Mummy") who match what was
     * said, best first. Nobody outside the list can ever come back from here.
     */
    static List<Match> matchList(org.json.JSONArray list, String who, List<String> alts, int max) {
        List<String> qs = queries(who, sameNameAlts(who, alts));
        String said = spokenNumber(who);
        List<Match> out = new ArrayList<>();
        for (int i = 0; list != null && i < list.length(); i++) {
            org.json.JSONObject e = list.optJSONObject(i);
            if (e == null) continue;
            String name = e.optString("name"), number = e.optString("number");
            int best = 0;
            if (said != null && digits(said).length() >= 3 && digits(number).endsWith(digits(said))) best = 100;
            List<String> names = new ArrayList<>();
            names.add(name);
            for (String n : e.optString("nick").split(",")) if (!n.trim().isEmpty()) names.add(n.trim());
            for (String n : names) {
                String nn = norm(n);
                for (String q : qs) best = Math.max(best, score(nn, q));
            }
            if (best >= 55) out.add(new Match(name, number, e.optString("nick"), best));
        }
        Collections.sort(out, (x, y) -> y.score != x.score ? y.score - x.score : x.name.length() - y.name.length());
        if (out.isEmpty()) return out;
        int top = out.get(0).score;
        List<Match> keep = new ArrayList<>();
        for (Match m : out) if (m.score >= top - 15 && keep.size() < max) keep.add(m);
        return keep;
    }

    private static List<String> concat(String who, List<String> alts) {
        List<String> l = new ArrayList<>();
        l.add(who);
        if (alts != null) l.addAll(alts);
        return l;
    }

    /** 0..100: how well a contact name matches what was said (spelling-tolerant: "Rahool" = "Rahul", "Aai" = "आई"). */
    static int score(String name, String q) {
        return Math.max(rawScore(name, q), rawScore(phonetic(name), phonetic(q)) - 5);
    }

    /** Folds common Indian-English spelling variants together. */
    static String phonetic(String s) {
        s = s.replace("aa", "a").replace("ee", "i").replace("ii", "i").replace("oo", "u").replace("uu", "u")
            .replace("ph", "f").replace("sh", "s").replace("w", "v").replace("z", "j").replace("ck", "k").replace("q", "k");
        return s.replaceAll("y\\b", "i").replaceAll("(.)\\1+", "$1");
    }

    private static int rawScore(String name, String q) {
        if (name.isEmpty() || q.isEmpty()) return 0;
        if (name.equals(q)) return 100;
        String[] nt = name.split(" "), qt = q.split(" ");
        if (name.startsWith(q + " ")) return 88;
        boolean all = true;
        for (String t : qt) {
            boolean found = false;
            for (String u : nt) if (u.equals(t)) { found = true; break; }
            if (!found) { all = false; break; }
        }
        if (all) return qt.length > 1 ? 86 : 80;
        if (q.length() >= 3 && name.contains(q)) return 70;
        // spelling differences ("rahool" / "rahul", "aayi" / "aai")
        double bestRatio = 0;
        for (String t : qt) for (String u : nt) bestRatio = Math.max(bestRatio, similarity(t, u));
        double whole = similarity(q, name);
        double r = Math.max(bestRatio * (qt.length == 1 ? 1.0 : 0.9), whole);
        return r >= 0.75 ? (int) Math.round(75 * r) : 0;
    }

    static double similarity(String a, String b) {
        if (a.isEmpty() || b.isEmpty()) return 0;
        int[] prev = new int[b.length() + 1], cur = new int[b.length() + 1];
        for (int j = 0; j <= b.length(); j++) prev[j] = j;
        for (int i = 1; i <= a.length(); i++) {
            cur[0] = i;
            for (int j = 1; j <= b.length(); j++) {
                int cost = a.charAt(i - 1) == b.charAt(j - 1) ? 0 : 1;
                cur[j] = Math.min(Math.min(cur[j - 1] + 1, prev[j] + 1), prev[j - 1] + cost);
            }
            int[] t = prev; prev = cur; cur = t;
        }
        return 1.0 - (double) prev[b.length()] / Math.max(a.length(), b.length());
    }

    /** A spoken phone number ("98 76 54 32 10", "+91 ...") or null. */
    static String spokenNumber(String who) {
        if (who == null) return null;
        String d = who.replaceAll("[^0-9+]", "");
        return d.replace("+", "").length() >= 3 ? d : null;
    }

    // ------------------------------------------------------------------ calls
    /** Starts the call through Android's phone app. Works from the background (needs CALL_PHONE). */
    static boolean placeCall(Context ctx, String number) {
        if (!canCall(ctx)) return false;
        try {
            TelecomManager tm = (TelecomManager) ctx.getSystemService(Context.TELECOM_SERVICE);
            tm.placeCall(Uri.fromParts("tel", number, null), new Bundle());
            return true;
        } catch (SecurityException e) {
            return false;
        }
    }

    // ------------------------------------------------------------------ notifications
    /** {pkg, title, text, category} or null if this notification isn't worth showing. */
    static String[] readNotification(Context ctx, StatusBarNotification sbn) {
        if (sbn == null || ctx.getPackageName().equals(sbn.getPackageName())) return null;
        Notification n = sbn.getNotification();
        if (n == null) return null;
        String cat = n.category == null ? "" : n.category;
        boolean call = Notification.CATEGORY_CALL.equals(cat) || Notification.CATEGORY_MISSED_CALL.equals(cat);
        if ((n.flags & Notification.FLAG_GROUP_SUMMARY) != 0) return null;
        if ((n.flags & Notification.FLAG_ONGOING_EVENT) != 0 && !call) return null;   // downloads, music, navigation...
        // A call notification without a full-screen ringer is a call already in progress (yours or answered): skip it.
        if (Notification.CATEGORY_CALL.equals(cat) && n.fullScreenIntent == null) return null;
        Bundle ex = n.extras;
        if (ex == null || ex.containsKey(Notification.EXTRA_MEDIA_SESSION)) return null;
        if (Notification.CATEGORY_TRANSPORT.equals(cat) || Notification.CATEGORY_PROGRESS.equals(cat)
            || Notification.CATEGORY_SERVICE.equals(cat) || Notification.CATEGORY_SYSTEM.equals(cat)) return null;
        String title = str(ex.getCharSequence(Notification.EXTRA_TITLE));
        String text = str(ex.getCharSequence(Notification.EXTRA_BIG_TEXT));
        if (text.isEmpty()) text = str(ex.getCharSequence(Notification.EXTRA_TEXT));
        // chat apps: the newest message of a conversation
        Parcelable[] msgs = ex.getParcelableArray(Notification.EXTRA_MESSAGES);
        if (msgs != null && msgs.length > 0 && msgs[msgs.length - 1] instanceof Bundle) {
            Bundle last = (Bundle) msgs[msgs.length - 1];
            String t = str(last.getCharSequence("text"));
            if (!t.isEmpty()) text = t;
        }
        if (title.isEmpty() && text.isEmpty()) return null;
        if (call && text.isEmpty()) text = Notification.CATEGORY_MISSED_CALL.equals(cat) ? "Missed call" : "Incoming call";
        return new String[] { sbn.getPackageName(), title, text, cat };
    }

    private static String str(CharSequence c) { return c == null ? "" : c.toString().trim(); }

    /** Messaging and call apps pop up on the keychain unless the user turns them off. */
    static boolean popupByDefault(String pkg, String category) {
        if (Notification.CATEGORY_CALL.equals(category) || Notification.CATEGORY_MISSED_CALL.equals(category)
            || Notification.CATEGORY_MESSAGE.equals(category) || Notification.CATEGORY_EMAIL.equals(category)) return true;
        return pkg.startsWith("com.whatsapp") || pkg.equals("org.telegram.messenger") || pkg.contains("messaging")
            || pkg.contains("dialer") || pkg.equals("com.android.mms") || pkg.equals("com.google.android.gm")
            || pkg.equals("com.instagram.android") || pkg.equals("com.facebook.orca") || pkg.equals("com.android.server.telecom");
    }
}
