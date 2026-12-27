package com.aikeychain.app;

import android.util.Base64;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;

/**
 * WebSocket server for the keychain (port 8765) + UDP discovery responder (8766).
 * Minimal RFC 6455: text/binary/ping/pong/close, client frames masked, no extensions.
 */
final class KeychainServer {
    private static final String GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    private final Brain brain;
    private ServerSocket server;
    private DatagramSocket udp;
    private volatile boolean running;

    KeychainServer(Brain brain) { this.brain = brain; }

    void start() throws IOException {
        running = true;
        server = new ServerSocket();
        server.setReuseAddress(true);
        server.bind(new InetSocketAddress(Brain.WS_PORT));
        new Thread(this::acceptLoop, "ws-accept").start();

        udp = new DatagramSocket(null);
        udp.setReuseAddress(true);
        udp.setBroadcast(true);
        udp.bind(new InetSocketAddress(Brain.DISCOVERY_PORT));
        new Thread(this::discoveryLoop, "discovery").start();
    }

    void stop() {
        running = false;
        try { server.close(); } catch (Exception ignored) { }
        try { udp.close(); } catch (Exception ignored) { }
        Conn d = brain.device;
        if (d != null) d.close();
    }

    private void discoveryLoop() {
        byte[] buf = new byte[256];
        while (running) {
            try {
                DatagramPacket p = new DatagramPacket(buf, buf.length);
                udp.receive(p);
                String m = new String(p.getData(), 0, p.getLength(), StandardCharsets.UTF_8);
                if (!m.startsWith("AIKC?")) continue;
                byte[] reply = ("AIKC! ws=" + Brain.WS_PORT + " http=" + Brain.HTTP_PORT + " name=phone").getBytes(StandardCharsets.UTF_8);
                udp.send(new DatagramPacket(reply, reply.length, p.getAddress(), p.getPort()));
                if (brain.device == null && m.contains("keychain")) brain.log("discovery", "answered keychain at " + p.getAddress().getHostAddress(), "info");
            } catch (Exception e) {
                if (!running) return;
            }
        }
    }

    private void acceptLoop() {
        while (running) {
            try {
                Socket s = server.accept();
                new Thread(() -> handle(s), "ws-conn").start();
            } catch (IOException e) {
                if (!running) return;
            }
        }
    }

    private static String readLine(InputStream in) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        int c;
        while ((c = in.read()) != -1) {
            if (c == '\n') break;
            if (c != '\r') b.write(c);
            if (b.size() > 8192) throw new IOException("header too long");
        }
        if (c == -1 && b.size() == 0) throw new EOFException();
        return b.toString("UTF-8");
    }

    private void handle(Socket s) {
        Conn conn = null;
        try {
            s.setTcpNoDelay(true);
            s.setSoTimeout(15000);
            InputStream in = new BufferedInputStream(s.getInputStream());
            String requestLine = readLine(in);
            String key = null;
            for (String line; !(line = readLine(in)).isEmpty(); ) {
                int colon = line.indexOf(':');
                if (colon > 0 && line.substring(0, colon).trim().toLowerCase(Locale.US).equals("sec-websocket-key")) {
                    key = line.substring(colon + 1).trim();
                }
            }
            OutputStream out = s.getOutputStream();
            if (key == null || !requestLine.startsWith("GET ")) {
                out.write("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".getBytes(StandardCharsets.US_ASCII));
                s.close();
                return;
            }
            String accept = Base64.encodeToString(MessageDigest.getInstance("SHA-1")
                .digest((key + GUID).getBytes(StandardCharsets.US_ASCII)), Base64.NO_WRAP);
            out.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                + "Sec-WebSocket-Accept: " + accept + "\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
            out.flush();

            // The keychain says HELLO at once, and gives an attempt up after 8 s. An attempt that says nothing in this time was
            // given up long ago and arrives only now: it must not take the place of the link that works.
            s.setSoTimeout(7000);
            in.mark(1);
            if (in.read() < 0) return;
            in.reset();
            s.setSoTimeout(45000);                 // keychain sends STAT every 2 s + pings every 10 s
            conn = new Conn(s, out, requestLine.startsWith("GET /bench"));
            brain.onDeviceConnected(conn);
            readFrames(conn, new DataInputStream(in));
        } catch (IOException ignored) {                // the link is gone
        } catch (Exception e) {
            StackTraceElement at = e.getStackTrace().length > 0 ? e.getStackTrace()[0] : null;
            brain.log("keychain", "closed the connection after an error: " + e + (at == null ? "" : " at " + at), "error");
        } finally {
            if (conn != null) {
                conn.close();
                brain.onDeviceClosed(conn);
            } else {
                try { s.close(); } catch (Exception ignored) { }
            }
        }
    }

    private void readFrames(Conn c, DataInputStream in) throws IOException {
        ByteArrayOutputStream message = new ByteArrayOutputStream();
        int messageOp = 0;
        while (running && !c.closed) {
            int b0, b1;
            try {
                b0 = in.readUnsignedByte();
            } catch (SocketTimeoutException e) {
                return;                            // silent for 45 s: dead link
            }
            b1 = in.readUnsignedByte();
            boolean fin = (b0 & 0x80) != 0;
            int op = b0 & 0x0f;
            boolean masked = (b1 & 0x80) != 0;
            long len = b1 & 0x7f;
            if (len == 126) len = in.readUnsignedShort();
            else if (len == 127) len = in.readLong();
            if (len > 2_000_000) throw new IOException("frame too large");
            byte[] mask = new byte[4];
            if (masked) in.readFully(mask);
            byte[] payload = new byte[(int) len];
            in.readFully(payload);
            if (masked) for (int i = 0; i < payload.length; i++) payload[i] ^= mask[i & 3];

            if (op == 0x8) { c.sendFrame(0x8, new byte[0]); return; }          // close
            if (op == 0x9) { c.sendFrame(0xA, payload); continue; }            // ping -> pong
            if (op == 0xA) continue;                                           // pong
            if (op == 0x1 || op == 0x2) { message.reset(); messageOp = op; }
            message.write(payload);
            if (!fin) continue;
            byte[] data = message.toByteArray();
            if (messageOp == 0x1) brain.onDeviceText(c, new String(data, StandardCharsets.UTF_8));
            else brain.onDeviceBinary(c, data);
        }
    }

    /** One keychain connection. */
    static final class Conn {
        final Socket socket;
        final OutputStream out;
        final String peer, local;
        volatile boolean closed;
        volatile String bye;                 // the keychain said it is switching off (button / idle / battery)
        // recording state (only touched by this connection's reader thread)
        final ByteArrayOutputStream audio = new ByteArrayOutputStream();
        boolean recording;
        String mode = "note";
        volatile Meeting meeting;            // the meeting this connection is recording
        volatile long blockedUntil;          // the phone's storage is full: don't start a recording by itself before
        String odd = "";                     // what didn't fit in the keychain's last status (see Recorder.screen)
        long endedAt;                        // "REC:END" was missing and has been made up for: it may still come
        final boolean bench;                 // a test client or a replayed file: nothing is saved, the real keychain isn't touched
        // piece-by-piece transcription (split at pauses)
        final ByteArrayOutputStream seg = new ByteArrayOutputStream();
        int segMs, segSpeechMs, segSilenceMs, segCount;
        double noise = 400;
        int totalSpeechMs;
        final float[] segDb = new float[640];   // loudness of each 16 ms frame in the current piece
        int segFrames;
        final float[] hist = new float[190];    // last ~3 s of frame loudness -> room noise floor
        int histPos, histN;
        float floorDb = 40;
        long audioMs;                            // audio received for this recording
        final Speech.HighPass hpf = new Speech.HighPass(120);   // wind / rumble filter for this stream
        int piecesKept, piecesDropped, piecesUnclear;            // for the recording report
        long recStartedAt, recEndedAt, pausedAt, pausedMs;
        String lastPiece = "";
        final StringBuilder live = new StringBuilder();
        volatile String segError;

        /** A connection with no socket: used to replay a recording through the same pipeline. */
        Conn() {
            this.socket = null;
            this.out = null;
            this.peer = "replay";
            this.local = "";
            this.bench = true;
        }

        Conn(Socket s, OutputStream out, boolean bench) {
            this.bench = bench;
            this.socket = s;
            this.out = out;
            this.peer = s.getInetAddress().getHostAddress();
            this.local = s.getLocalAddress().getHostAddress();
            Thread pinger = new Thread(() -> {
                while (!closed) {
                    try { Thread.sleep(20000); } catch (InterruptedException e) { return; }
                    if (!sendFrame(0x9, new byte[0])) return;
                }
            }, "ws-ping");
            pinger.setDaemon(true);
            pinger.start();
        }

        boolean sendText(String t) { return sendFrame(0x1, t.getBytes(StandardCharsets.UTF_8)); }

        synchronized boolean sendFrame(int op, byte[] p) {
            if (out == null) return true;          // replay connection
            if (closed) return false;
            try {
                ByteArrayOutputStream f = new ByteArrayOutputStream(p.length + 10);
                f.write(0x80 | op);
                if (p.length < 126) f.write(p.length);
                else if (p.length < 65536) { f.write(126); f.write(p.length >> 8); f.write(p.length); }
                else { f.write(127); for (int i = 7; i >= 0; i--) f.write((int) ((long) p.length >> (8 * i))); }
                f.write(p);
                out.write(f.toByteArray());
                out.flush();
                return true;
            } catch (IOException e) {
                close();
                return false;
            }
        }

        void close() {
            if (closed) return;
            closed = true;
            try { if (socket != null) socket.close(); } catch (Exception ignored) { }
        }
    }
}
