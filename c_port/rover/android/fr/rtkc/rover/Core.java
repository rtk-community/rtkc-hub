/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
package fr.rtkc.rover;

/* Mêmes méthodes natives que l'objet Kotlin de l'application (android/app/.../Core.kt, méthodes
 * @JvmStatic) : la bibliothèque chargée (Rust ou C) est donnée par Harness. */
public final class Core {
    private Core() {}

    public static native long nativeStart(String config, String dir);
    public static native boolean nativeAttach(long h);
    public static native boolean nativeFeed(long h, byte[] data, int len);
    public static native byte[] nativeDrain(long h, int timeoutMs);
    public static native void nativeDetach(long h);
    public static native String nativeStatus(long h);
    public static native String nativePosition(long h);
    public static native void nativeStop(long h);
    public static native String nativeLastError();
    public static native String nativeReleve(String request);
}
