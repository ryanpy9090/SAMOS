package com.samos.app;

/** JNI bridge to the original native guest-runner (ptrace-based container, no external code). */
public final class GuestRunner {
    static {
        System.loadLibrary("guestrunner");
    }

    private GuestRunner() { }

    /**
     * Boots the guest inside an original path-translating container.
     * Blocks until the guest init process exits; returns its exit code.
     */
    public static native int nativeBoot(String rootfsDir, String initPath, String logPath);

    public static native String nativeVersion();
}
