package com.aikeychain.app;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.SecureRandom;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * The phone's place between the keychain and the Claude Code sessions on the laptop (laptop_helper/claude_helper.py).
 *
 * The laptop calls here, on port 8769, and both sides show that they have the key that was handed over by USB cable.
 * Then this passes on the sealed messages between keychain and laptop, which the phone cannot read or change; it hands
 * the laptop the words of a recording for Claude; and it keeps the list of sessions and the full answers for the page in
 * the app. Without a key nothing listens here. There is nothing of Android in this file: laptop_helper/tests runs it as it is.
 */
final class ClaudeLink {
    static final int PORT = 8769;
    private static final byte[] GREETING = "AIKC-CLAUDE 1\n".getBytes(StandardCharsets.US_ASCII);
    private static final int MOST = 1 << 20;                    // bytes of one message
    private static final int PING_MS = 5_000, SILENT_MS = 20_000, GREETING_MS = 5_000;

    /** What the app does with it. */
    interface App {
        void claudeChanged();                                   // something new for the page
        void claudeLog(String what);
    }

    /** The line to one keychain. */
    interface Line { boolean sendText(String text); }

    private static final class Keychain {
        final String number;                                    // the laptop's name for this connection
        final Line line;
        boolean trusted;                                        // the laptop says: it has the right key
        Keychain(String number, Line line) { this.number = number; this.line = line; }
    }

    private final App app;
    private final int port;
    private final Object telling = new Object();
    private final Map<Object, Keychain> keychains = new HashMap<>();
    private final ArrayDeque<Laptop> greeting = new ArrayDeque<>();              // callers that have not shown the key yet
    private int numbers, turn;
    private byte[] key;
    private ServerSocket server;
    private Laptop laptop;
    private String sessions = "[]", answers = "[]";

    ClaudeLink(App app, int port) { this.app = app; this.port = port; }

    // ------------------------------------------------------------------ the key
    /** The key that was kept, or null: not paired. */
    static byte[] kept(File file) {
        try { return file.exists() ? unhex(read(file)) : null; } catch (IOException e) { return null; }
    }

    /**
     * claude_helper.py puts the key into the app's folder by USB cable and waits until it is gone. "OFF" = forget it.
     * Returns what happened, or null: nothing was there.
     */
    static String take(File handed, File kept) {
        if (!handed.exists()) return null;
        String result;
        try {
            String text = read(handed);
            if (text.equals("OFF")) {
                result = !kept.exists() || kept.delete() ? "The laptop's key is forgotten" : "The laptop's key could not be deleted";
            } else if (unhex(text) == null) {
                result = "The laptop's key can't be used";
            } else {
                File fresh = new File(kept.getPath() + ".new");
                try (FileOutputStream out = new FileOutputStream(fresh)) {
                    out.write(text.getBytes(StandardCharsets.US_ASCII));
                    out.getFD().sync();
                }
                result = fresh.renameTo(kept) ? "Paired with the laptop" : "The laptop's key could not be saved";
            }
        } catch (IOException e) {
            return "The laptop's key could not be read: " + e.getMessage();      // it stays there: the laptop says so and deletes it
        }
        if (!handed.delete()) result += ", but its file is still there";
        return result;
    }

    private static String read(File f) throws IOException {
        byte[] b = new byte[200];
        int n = 0;
        try (FileInputStream in = new FileInputStream(f)) { for (int k; n < b.length && (k = in.read(b, n, b.length - n)) > 0; ) n += k; }
        return new String(b, 0, n, StandardCharsets.US_ASCII).trim();
    }

    /** 64 hex digits, or null. */
    static byte[] unhex(String s) {
        if (s.length() != 64) return null;
        byte[] b = new byte[32];
        for (int i = 0; i < 64; i++) {
            int v = Character.digit(s.charAt(i), 16);
            if (v < 0 || s.charAt(i) > 'f') return null;
            b[i / 2] = (byte) (b[i / 2] << 4 | v);
        }
        return b;
    }

    // ------------------------------------------------------------------ open and closed
    /** Opens the door for the laptop, or with null closes it. */
    void start(byte[] newKey) {
        stop();
        synchronized (this) {
            key = newKey;
            sessions = answers = "[]";
            int my = turn;
            if (key != null) thread("claude-accept", () -> accept(my));
        }
        app.claudeChanged();
    }

    void stop() {
        List<Laptop> all;
        synchronized (this) {
            turn++;
            try { if (server != null) server.close(); } catch (IOException ignored) { }
            server = null;
            all = new ArrayList<>(greeting);
            if (laptop != null) all.add(laptop);
        }
        for (Laptop l : all) l.close();
    }

    synchronized int openPort() { return server == null ? 0 : server.getLocalPort(); }

    private static void thread(String name, Runnable r) {
        Thread t = new Thread(r, name);
        t.setDaemon(true);
        t.start();
    }

    private synchronized boolean isOver(int my) { return turn != my; }

    private void accept(int my) {
        ServerSocket s = null;
        for (int tries = 1; !isOver(my); ) {
            try {
                if (s == null) {
                    ServerSocket fresh = new ServerSocket();
                    fresh.setReuseAddress(true);
                    try { fresh.bind(new InetSocketAddress(port)); } catch (IOException e) { fresh.close(); throw e; }
                    synchronized (this) {
                        if (turn != my) { fresh.close(); return; }
                        server = s = fresh;
                    }
                }
                Laptop l = new Laptop(s.accept()), tooMany = null;
                synchronized (this) {
                    greeting.add(l);
                    if (greeting.size() > 6) tooMany = greeting.poll();         // strangers don't keep the laptop out
                }
                if (tooMany != null) tooMany.close();
                thread("claude-laptop", l::run);
            } catch (IOException e) {                                            // one that was just closed keeps the port for a moment
                if (isOver(my)) return;
                if (tries++ == 20) app.claudeLog("the laptop can't connect: " + e.getMessage());
                try { Thread.sleep(tries < 20 ? 100 : 5_000); } catch (InterruptedException stop) { return; }
            }
        }
    }

    // ------------------------------------------------------------------ the keychain's side
    /** `id` is the connection. */
    void connected(Object id, Line line) {
        Keychain k;
        synchronized (this) { keychains.put(id, k = new Keychain(String.valueOf(++numbers), line)); }
        synchronized (telling) { if (laptopIsThere()) k.line.sendText("CC:ON"); }
    }

    void closed(Object id) {
        Keychain k;
        Laptop l;
        synchronized (this) { k = keychains.remove(id); l = laptop; }
        if (k == null) return;
        if (l != null) l.send("GONE\t" + k.number, true);
        if (k.trusted) app.claudeChanged();
    }

    /** "CC:...": sealed for the laptop, or the beginning of that. */
    void text(Object id, String message) {
        Keychain k;
        Laptop l;
        synchronized (this) { k = keychains.get(id); l = laptop; }
        if (k == null || l == null || message.length() > 600) return;
        if (message.equals("CC:NEW")) k.line.sendText("CC:ON");                  // it has a new key
        else l.send("K\t" + k.number + "\t" + message.substring(3), k.trusted);
    }

    /** Can this keychain talk to Claude now? */
    synchronized boolean ready(Object id) {
        Keychain k = keychains.get(id);
        return laptop != null && k != null && k.trusted;
    }

    /** The words of the recording that the keychain gave this number. false = the laptop is not there. */
    boolean said(Object id, String number, String words) {
        Keychain k;
        Laptop l;
        synchronized (this) { k = keychains.get(id); l = laptop; }
        return k != null && l != null && k.trusted && number.matches("[0-9]{1,10}") && l.send("SAID\t" + k.number + "\t" + number + "\n" + words, true);
    }

    private synchronized boolean laptopIsThere() { return laptop != null; }

    /** Every keychain hears what is true now, also when the laptop comes and goes at the same moment. */
    private void tellKeychains() {
        synchronized (telling) {
            List<Keychain> all;
            boolean there;
            synchronized (this) { all = new ArrayList<>(keychains.values()); there = laptop != null; }
            for (Keychain k : all) k.line.sendText(there ? "CC:ON" : "CC:OFF");
        }
        app.claudeChanged();
    }

    // ------------------------------------------------------------------ the page in the app
    /** JSON. The two lists are written by the laptop. look: somebody has the page open, the laptop checks what is new (it tells only changes). */
    synchronized String page(boolean look) {
        if (look && laptop != null) laptop.send("LOOK", false);
        boolean keychain = false;
        for (Keychain k : keychains.values()) keychain |= k.trusted;
        return "{\"paired\":" + (key != null) + ",\"laptop\":" + (laptop != null) + ",\"keychain\":" + keychain
            + ",\"sessions\":" + sessions + ",\"answers\":" + answers + "}";
    }

    // ------------------------------------------------------------------ the laptop's side
    private final class Laptop {
        final Socket socket;
        final LinkedBlockingQueue<String> out = new LinkedBlockingQueue<>();
        Sealed sealed;

        Laptop(Socket socket) { this.socket = socket; }

        void close() { try { socket.close(); } catch (IOException ignored) { } }

        /** Strangers can say something, too: they don't fill the queue. */
        boolean send(String text, boolean important) {
            if (out.size() < (important ? 500 : 20)) return out.add(text);
            if (important) close();                                               // it has not read anything for a long time
            return false;
        }

        void run() {
            try {
                socket.setTcpNoDelay(true);
                DataInputStream in = new DataInputStream(new BufferedInputStream(socket.getInputStream()));
                byte[] ours = new byte[16], theirs = new byte[GREETING.length + 16];
                new SecureRandom().nextBytes(ours);
                socket.getOutputStream().write(join(GREETING, ours));
                long end = System.nanoTime() + GREETING_MS * 1_000_000L;
                read(in, theirs, end);
                byte[] k;
                synchronized (ClaudeLink.this) { k = key; }
                if (k == null || !Arrays.equals(Arrays.copyOf(theirs, GREETING.length), GREETING)) return;
                sealed = new Sealed(k, Arrays.copyOfRange(theirs, GREETING.length, theirs.length), ours, false);
                if (!sealed.open(frame(in, 64, end)).startsWith("HELLO\t")) return;
                write("HELLO\t1");
                Laptop before;
                synchronized (ClaudeLink.this) {
                    greeting.remove(this);
                    if (server == null || k != key) return;                       // closed, or another key by now
                    before = laptop;
                    laptop = this;
                    for (Keychain c : keychains.values()) c.trusted = false;
                }
                if (before != null) before.close();
                app.claudeLog("the laptop is connected (" + socket.getInetAddress().getHostAddress() + ")");
                thread("claude-write", this::writeAll);
                tellKeychains();
                while (true) take(sealed.open(frame(in, MOST, System.nanoTime() + SILENT_MS * 1_000_000L)));
            } catch (IOException | GeneralSecurityException e) {                  // gone, silent, or without our key
            } finally {
                close();
                boolean was;
                synchronized (ClaudeLink.this) {
                    greeting.remove(this);
                    was = laptop == this;
                    if (was) {
                        laptop = null;
                        for (Keychain c : keychains.values()) c.trusted = false;
                    }
                }
                if (was) {
                    app.claudeLog("the laptop is gone");
                    tellKeychains();
                }
            }
        }

        private void take(String text) {
            int line = text.indexOf('\n');
            String[] head = (line < 0 ? text : text.substring(0, line)).split("\t", 3);
            Keychain k = null;
            boolean page = false;
            synchronized (ClaudeLink.this) {
                if (laptop != this) return;
                for (Keychain c : keychains.values()) if (head.length > 1 && c.number.equals(head[1])) k = c;
                if (head[0].equals("TRUST") && k != null) {
                    for (Keychain c : keychains.values()) c.trusted = c == k;     // there is one keychain; this is its newest connection
                    page = true;
                } else if (head[0].equals("WEB") && head.length > 1 && line > 0) {
                    if (head[1].equals("sessions")) sessions = text.substring(line + 1);
                    else if (head[1].equals("answers")) answers = text.substring(line + 1);
                    page = true;
                }
            }
            if (head[0].equals("K") && k != null && head.length > 2) k.line.sendText("CC:" + head[2]);
            else if (head[0].equals("DROP") && k != null) k.line.sendText("CC:ON");
            if (page) app.claudeChanged();
        }

        private void writeAll() {
            try {
                while (!socket.isClosed()) {
                    String text = out.poll(PING_MS, TimeUnit.MILLISECONDS);
                    write(text == null ? "PING" : text);
                }
            } catch (IOException | GeneralSecurityException | InterruptedException e) {
                close();
            }
        }

        private void write(String text) throws IOException, GeneralSecurityException {
            byte[] box = sealed.seal(text);
            socket.getOutputStream().write(join(ByteBuffer.allocate(4).putInt(box.length).array(), box));
        }

        private byte[] frame(DataInputStream in, int most, long end) throws IOException {
            byte[] four = new byte[4];
            read(in, four, end);
            int size = ByteBuffer.wrap(four).getInt();
            if (size <= 16 || size > most) throw new IOException("a message of an impossible size");
            byte[] box = new byte[size];
            read(in, box, end);
            return box;
        }

        private void read(DataInputStream in, byte[] to, long end) throws IOException {
            for (int have = 0; have < to.length; ) {
                long left = (end - System.nanoTime()) / 1_000_000L;
                if (left <= 0) throw new SocketTimeoutException();
                socket.setSoTimeout((int) left);
                int n = in.read(to, have, to.length - have);
                if (n < 0) throw new IOException("closed");
                have += n;
            }
        }
    }

    private static byte[] join(byte[]... parts) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        for (byte[] p : parts) b.write(p, 0, p.length);
        return b.toByteArray();
    }

    /**
     * Both sides say 16 random bytes in the clear. From these and the key every direction gets an AES key of its own;
     * message n of a direction is AES-128-GCM with n as its nonce. The other end is Sealed in claude_helper.py.
     */
    private static final class Sealed {
        private final SecretKeySpec to, from;
        private long sent, got;

        Sealed(byte[] key, byte[] first, byte[] second, boolean weAreFirst) throws GeneralSecurityException {
            byte[] secret = hmac(key, join("aikc-claude-1".getBytes(StandardCharsets.US_ASCII), first, second));
            SecretKeySpec there = half(hmac(secret, "a>b".getBytes(StandardCharsets.US_ASCII)));
            SecretKeySpec back = half(hmac(secret, "b>a".getBytes(StandardCharsets.US_ASCII)));
            to = weAreFirst ? there : back;
            from = weAreFirst ? back : there;
        }

        byte[] seal(String text) throws GeneralSecurityException {
            return cipher(Cipher.ENCRYPT_MODE, to, sent++).doFinal(text.getBytes(StandardCharsets.UTF_8));
        }

        String open(byte[] box) throws GeneralSecurityException {                 // AEADBadTagException: not from the other side
            String text = new String(cipher(Cipher.DECRYPT_MODE, from, got).doFinal(box), StandardCharsets.UTF_8);
            got++;
            return text;
        }

        private static Cipher cipher(int mode, SecretKeySpec key, long number) throws GeneralSecurityException {
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(mode, key, new GCMParameterSpec(128, ByteBuffer.allocate(12).putInt(0).putLong(number).array()));
            return c;
        }

        private static byte[] hmac(byte[] key, byte[] data) throws GeneralSecurityException {
            Mac m = Mac.getInstance("HmacSHA256");
            m.init(new SecretKeySpec(key, "HmacSHA256"));
            return m.doFinal(data);
        }

        private static SecretKeySpec half(byte[] b) { return new SecretKeySpec(b, 0, 16, "AES"); }
    }
}
