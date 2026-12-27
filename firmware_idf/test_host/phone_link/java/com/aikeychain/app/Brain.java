package com.aikeychain.app;

import java.nio.charset.StandardCharsets;

/**
 * Stands in for the app behind the real KeychainServer.java: sends everything back, and does what a text that
 * starts with '!' asks for. Prints what the server tells it. servers.py starts it.
 */
final class Brain {
    static final int WS_PORT = Integer.getInteger("ws"), HTTP_PORT = 1, DISCOVERY_PORT = Integer.getInteger("udp");
    volatile KeychainServer.Conn device;
    private int frames, wrong;

    void log(String a, String b, String c) { }

    static void say(String s) { synchronized (System.out) { System.out.println("0 " + s); System.out.flush(); } }

    void onDeviceConnected(KeychainServer.Conn c) { device = c; say("connected"); }
    void onDeviceClosed(KeychainServer.Conn c) { if (device == c) device = null; say("closed"); }

    void onDeviceText(KeychainServer.Conn c, String t) {
        if (!t.startsWith("!")) { c.sendText(t); return; }
        String[] w = t.split(" ");
        int n = w.length > 1 ? Integer.parseInt(w[1]) : 0;
        switch (w[0]) {
            case "!close": c.close(); break;                             // as when a newer connection takes over
            case "!ping": c.sendFrame(0x9, new byte[n]); break;
            case "!long": c.sendText("x".repeat(n)); break;
            case "!frames": say("frames " + frames + " wrong " + wrong); frames = wrong = 0; break;
        }
    }

    void onDeviceBinary(KeychainServer.Conn c, byte[] d) {
        if (d.length != 513 && d.length != 1025) { c.sendFrame(0x2, d); return; }
        String head = frames + ":";                                      // message() of ws_host.cpp
        boolean ok = new String(d, 0, head.length(), StandardCharsets.US_ASCII).equals(head);
        for (int i = head.length(); ok && i < d.length; i++) ok = d[i] == 'a' + (frames + i) % 26;
        if (!ok) wrong++;
        frames++;
    }

    public static void main(String[] args) throws Exception {
        KeychainServer s = new KeychainServer(new Brain());
        s.start();
        say("ready");
        while (System.in.read() >= 0) { s.stop(); Thread.sleep(200); s.start(); say("ready"); }     // a key: the app restarts
        System.exit(0);
    }
}
