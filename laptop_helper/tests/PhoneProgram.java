package com.aikeychain.app;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.TreeSet;

/**
 * The app's ClaudeLink.java for the tests (class Phone in laptop.py): orders on standard input, what it does on standard output.
 * The program ends with its standard input.
 */
public class PhoneProgram {
    private static ClaudeLink link;
    private static final TreeSet<String> lines = new TreeSet<>();

    private static synchronized void print(String s) {
        System.out.println(s);
        System.out.flush();
    }

    private static String hex(String s) {
        StringBuilder b = new StringBuilder();
        for (byte x : s.getBytes(StandardCharsets.UTF_8)) b.append(String.format("%02x", x));
        return b.toString();
    }

    private static String unhex(String s) {
        byte[] b = new byte[s.length() / 2];
        for (int i = 0; i < b.length; i++) b[i] = (byte) Integer.parseInt(s.substring(2 * i, 2 * i + 2), 16);
        return new String(b, StandardCharsets.UTF_8);
    }

    private static void page() {
        StringBuilder ready = new StringBuilder();
        synchronized (lines) { for (String id : lines) if (link.ready(id)) ready.append(id).append(','); }
        print("page " + hex(link.page(false)) + " " + ready);
    }

    public static void main(String[] a) throws Exception {
        link = new ClaudeLink(new ClaudeLink.App() {
            @Override public void claudeChanged() { page(); }
            @Override public void claudeLog(String what) { print("log " + what); }
        }, Integer.parseInt(a[0]));
        BufferedReader in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
        for (String line; (line = in.readLine()) != null; ) {
            String[] p = line.split(" ", 4);
            switch (p[0]) {
                case "key":
                    link.start(ClaudeLink.unhex(p[1]));
                    while (link.openPort() == 0) Thread.sleep(5);
                    print("port " + link.openPort());
                    break;
                case "connected":
                    synchronized (lines) { lines.add(p[1]); }
                    link.connected(p[1], t -> { print("to " + p[1] + " " + t); return true; });
                    break;
                case "closed":
                    synchronized (lines) { lines.remove(p[1]); }
                    link.closed(p[1]);
                    break;
                case "text": link.text(p[1], p[2]); break;
                case "said": print("said " + link.said(p[1], p[2], unhex(p[3]))); break;
                case "look": link.page(true); break;             // its page is opened
                case "raw": {                                    // something it would never say to the laptop
                    java.lang.reflect.Field f = ClaudeLink.class.getDeclaredField("laptop");
                    f.setAccessible(true);
                    Object laptop = f.get(link);
                    java.lang.reflect.Method m = laptop.getClass().getDeclaredMethod("send", String.class, boolean.class);
                    m.setAccessible(true);
                    m.invoke(laptop, unhex(p[1]), true);
                    break;
                }
                default: print("log unknown order " + p[0]);
            }
        }
        System.exit(0);
    }
}
