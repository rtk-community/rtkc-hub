/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
package fr.rtkc.rover;

import java.io.BufferedReader;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

/* Banc JNI du pont Android : charge la bibliothèque donnée (librover_android.so du Rust ou du C),
 * lit un scénario (une commande par ligne) et écrit chaque résultat sur une ligne. Les chaînes
 * des commandes acceptent \\uXXXX (surrogats isolés compris), \\0, \\n, \\t et \\\\.
 *
 *   start DIR JSON | startnull | startnulldir JSON   poignée « h » (0 si refus)
 *   attach | detach | stop | status | position | lasterror
 *   feed HEX [LEN] | feednull | feedgga [N]           (N phrases GGA d'un coup)
 *   drain MS | collect OCTETS BOUCLES MS              (GGA puis drain jusqu'à OCTETS)
 *   releve JSON | relevenull | sleep MS | h0          (h0 : poignée remise à 0)
 *   loop N CMD…                                       (CMD répétée N fois, résultats joints) */
public final class Harness {
    static long h;
    static StringBuilder out = new StringBuilder();

    static final String GGA = gga("GNGGA,123519.00,4850.14800,N,00220.18400,E,4,12,0.58,67.012,M,46.123,M,1.0,0042");

    static String gga(String s) {
        int x = 0;
        for (int i = 0; i < s.length(); i++) x ^= s.charAt(i);
        return "$" + s + "*" + String.format("%02X", x) + "\r\n";
    }

    static String unesc(String s) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c != '\\' || i + 1 >= s.length()) {
                b.append(c);
                continue;
            }
            char d = s.charAt(++i);
            switch (d) {
                case 'u': b.append((char) Integer.parseInt(s.substring(i + 1, i + 5), 16)); i += 4; break;
                case '0': b.append('\0'); break;
                case 'n': b.append('\n'); break;
                case 't': b.append('\t'); break;
                default: b.append(d);
            }
        }
        return b.toString();
    }

    /* Chaîne rendue par la bibliothèque : code de chaque unité UTF-16 hors ASCII imprimable. */
    static String show(String s) {
        if (s == null) return "null";
        StringBuilder b = new StringBuilder("\"");
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c >= 0x20 && c < 0x7f && c != '\\') b.append(c);
            else b.append(String.format("\\u%04x", (int) c));
        }
        return b.append('"').toString();
    }

    static String hex(byte[] a) {
        if (a == null) return "null";
        StringBuilder b = new StringBuilder();
        for (byte x : a) b.append(String.format("%02x", x & 0xff));
        return b.toString();
    }

    static byte[] unhex(String s) {
        byte[] a = new byte[s.length() / 2];
        for (int i = 0; i < a.length; i++) a[i] = (byte) Integer.parseInt(s.substring(2 * i, 2 * i + 2), 16);
        return a;
    }

    static String run(String line) throws Exception {
        String[] w = line.split(" ", 2);
        String cmd = w[0], arg = w.length > 1 ? w[1] : "";
        switch (cmd) {
            case "start": {
                String[] p = arg.split(" ", 2);
                h = Core.nativeStart(unesc(p[1]), unesc(p[0]));
                return h != 0 ? "h" : "0 " + show(Core.nativeLastError());
            }
            case "startnull": h = Core.nativeStart(null, "."); return h != 0 ? "h" : "0 " + show(Core.nativeLastError());
            case "startnulldir": h = Core.nativeStart(unesc(arg), null); return h != 0 ? "h" : "0 " + show(Core.nativeLastError());
            case "attach": { boolean r = Core.nativeAttach(h); return r ? "true" : "false " + show(Core.nativeLastError()); }
            case "detach": Core.nativeDetach(h); return "ok";
            case "stop": Core.nativeStop(h); h = 0; return "ok";
            case "h0": h = 0; return "ok";
            case "status": return show(Core.nativeStatus(h));
            case "position": return show(Core.nativePosition(h));
            case "lasterror": return show(Core.nativeLastError());
            case "feed": {
                String[] p = arg.split(" ");
                byte[] d = unhex(p[0]);
                int len = p.length > 1 ? Integer.parseInt(p[1]) : d.length;
                boolean r = Core.nativeFeed(h, d, len);
                return r ? "true" : "false " + show(Core.nativeLastError());
            }
            case "feednull": { boolean r = Core.nativeFeed(h, null, 3); return r ? "true" : "false " + show(Core.nativeLastError()); }
            case "feedgga": {
                int n = arg.isEmpty() ? 1 : Integer.parseInt(arg);
                byte[] d = GGA.repeat(n).getBytes(StandardCharsets.US_ASCII);
                boolean r = Core.nativeFeed(h, d, d.length);
                return r ? "true" : "false " + show(Core.nativeLastError());
            }
            case "drain": {
                long t0 = System.nanoTime();
                byte[] r = Core.nativeDrain(h, Integer.parseInt(arg.trim()));
                long ms = (System.nanoTime() - t0) / 1000000;
                return (r == null ? "null" : "bytes") + " " + (ms >= Integer.parseInt(arg.trim()) - 5 ? "attendu" : "court");
            }
            case "drainhex": return hex(Core.nativeDrain(h, Integer.parseInt(arg.trim())));
            case "collect": {
                String[] p = arg.split(" ");
                int want = Integer.parseInt(p[0]), loops = Integer.parseInt(p[1]), ms = Integer.parseInt(p[2]);
                java.io.ByteArrayOutputStream got = new java.io.ByteArrayOutputStream();
                byte[] g = GGA.getBytes(StandardCharsets.US_ASCII);
                for (int i = 0; i < loops && got.size() < want; i++) {
                    if (!Core.nativeFeed(h, g, g.length)) return "feed false " + show(Core.nativeLastError());
                    byte[] r = Core.nativeDrain(h, ms);
                    if (r != null) got.write(r);
                }
                byte[] all = got.toByteArray();
                if (all.length < want) return "court " + all.length;
                return hex(java.util.Arrays.copyOf(all, want));
            }
            case "releve": return show(Core.nativeReleve(unesc(arg)));
            case "relevenull": return show(Core.nativeReleve(null)) + " " + show(Core.nativeLastError());
            case "sleep": Thread.sleep(Long.parseLong(arg.trim())); return "ok";
            case "loop": {
                String[] p = arg.split(" ", 2);
                StringBuilder b = new StringBuilder();
                for (int i = 0; i < Integer.parseInt(p[0]); i++) b.append(i > 0 ? "|" : "").append(run(p[1]));
                return b.toString();
            }
            default: return "commande inconnue " + cmd;
        }
    }

    public static void main(String[] a) throws Exception {
        System.load(a[0]);
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(a[1]), StandardCharsets.UTF_8))) {
            String line;
            while ((line = r.readLine()) != null) {
                if (line.isEmpty() || line.startsWith("#")) continue;
                System.out.println(line.length() > 60 ? line.substring(0, 60) + "…" : line);
                System.out.println("  = " + run(line));
                System.out.flush();
            }
        }
    }
}
