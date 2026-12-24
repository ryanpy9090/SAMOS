package com.samos.app;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.Enumeration;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Owns the guest image lifecycle and drives the original guest-runner boot pipeline.
 * The guest system image is firmware-swappable: any .zip image with a manifest.json
 * (name / guestOs / init) can be dropped in — including Samsung's actual One UI 9.0
 * (Galaxy S23, Android 16) image later.
 */
public final class GuestBootManager {
    public static final int STATE_NO_IMAGE = 0;
    public static final int STATE_READY = 1;
    public static final int STATE_BOOTING = 2;
    public static final int STATE_RUNNING = 3;
    public static final int STATE_FAILED = 4;

    public interface Listener {
        void onBootEvent(int state, String message, int progress);
    }

    private interface Job {
        void run() throws Exception;
    }

    private static GuestBootManager instance;

    private final Context ctx;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final List<Listener> listeners = new CopyOnWriteArrayList<>();
    private volatile int state = STATE_NO_IMAGE;
    private volatile String guestName = "One UI 9.0 guest";
    private volatile String initPath = "/system/bin/samos-init";

    private GuestBootManager(Context c) {
        ctx = c.getApplicationContext();
        if (hasImage()) {
            state = STATE_READY;
        }
    }

    public static synchronized GuestBootManager get(Context c) {
        if (instance == null) {
            instance = new GuestBootManager(c);
        }
        return instance;
    }

    public File guestRoot() {
        return new File(ctx.getFilesDir(), "guest/system");
    }

    public boolean hasImage() {
        return new File(guestRoot(), "manifest.json").isFile();
    }

    public int getState() {
        return state;
    }

    public String getGuestName() {
        return guestName;
    }

    public void addListener(Listener l) {
        listeners.add(l);
    }

    public void removeListener(Listener l) {
        listeners.remove(l);
    }

    private void notifyListeners(int s, String msg, int progress) {
        main.post(() -> {
            for (Listener l : listeners) {
                l.onBootEvent(s, msg, progress);
            }
        });
    }

    /** Extracts the bundled guest image, then boots it (listener kept until boot ends). */
    public void installAndBoot(Listener l) {
        runAcquire(l, () -> {
            File tmp = new File(ctx.getCacheDir(), "samos-guest.zip");
            copyAsset("guest/oneui-image.zip", tmp);
            extract(tmp, guestRoot());
        }, true);
    }

    /** Extracts the small test image bundled in the APK assets. */
    public void acquireBundledImage(Listener l) {
        runAcquire(l, () -> {
            File tmp = new File(ctx.getCacheDir(), "samos-guest.zip");
            copyAsset("guest/test-image.zip", tmp);
            extract(tmp, guestRoot());
        }, false);
    }

    /** Downloads a guest system image (.zip) from an HTTPS URL and installs it. */
    public void acquireFromUrl(String url, Listener l) {
        runAcquire(l, () -> {
            if (url == null || !url.startsWith("https://")) {
                throw new IOException("Only https:// image URLs are allowed (cleartext http is rejected)");
            }
            File tmp = new File(ctx.getCacheDir(), "samos-guest.zip");
            download(url, tmp);
            extract(tmp, guestRoot());
        }, false);
    }

    private void runAcquire(Listener l, Job job, boolean bootAfter) {
        if (l != null) listeners.add(l);
        notifyListeners(STATE_BOOTING, "Installing bundled guest image\u2026", 5);
        new Thread(() -> {
            try {
                job.run();
                readManifest();
                state = STATE_READY;
                notifyListeners(STATE_READY, "Guest image ready", 100);
                if (bootAfter) {
                    bootInternal();
                }
            } catch (Throwable t) {
                Log.w("SAMOS", "image setup failed", t);
                state = STATE_FAILED;
                notifyListeners(STATE_FAILED, "Image setup failed: " + t.getMessage(), 100);
            } finally {
                if (l != null && !bootAfter) listeners.remove(l);
            }
        }, "samos-acquire").start();
    }

    /** Boots the guest via the original native ptrace container. Blocks on a worker thread.
     * The guest system now runs indefinitely (it is a full UI system), so STATE_RUNNING is
     * notified before the (blocking) container call and the guest framebuffer file signals
     * liveness to the host display. */
    public void boot() {
        if (!hasImage()) {
            state = STATE_FAILED;
            notifyListeners(STATE_FAILED, "No guest image installed", 100);
            return;
        }
        if (state == STATE_BOOTING || state == STATE_RUNNING) {
            return; // a boot is already in progress or the guest is alive
        }
        state = STATE_BOOTING;
        new Thread(this::bootInternal, "samos-boot").start();
    }

    private void bootInternal() {
        try {
            readManifest();
            File log = new File(ctx.getFilesDir(), "guest/boot.log");
            File root = guestRoot();
            String initAbs = initPath.startsWith("/")
                    ? root.getAbsolutePath() + initPath
                    : new File(root, initPath).getAbsolutePath();
            notifyListeners(STATE_BOOTING, "Launching guest init: " + initPath, 30);
            state = STATE_RUNNING;
            notifyListeners(STATE_RUNNING, "One UI 9.0 guest is starting", 45);
            int rc = GuestRunner.nativeBoot(root.getAbsolutePath(), initAbs,
                    log.getAbsolutePath());
            // The guest runs forever; any return means the session ended.
            state = STATE_FAILED;
            notifyListeners(STATE_FAILED, "Guest session ended (code " + rc + ")", 100);
        } catch (Throwable t) {
            Log.w("SAMOS", "boot failed", t);
            state = STATE_FAILED;
            notifyListeners(STATE_FAILED, "Boot failed: " + t, 100);
        }
    }

    /** Guest shared framebuffer file (created by the guest inside its rootfs). */
    public File fbFile() {
        return new File(guestRoot(), "dev/fb0");
    }

    /** Guest touch input file (created by the guest inside its rootfs). */
    public File touchFile() {
        return new File(guestRoot(), "dev/input/touch");
    }

    /** Returns the tail of the guest boot log (live guest output). */
    public String readBootLogTail() {
        File log = new File(ctx.getFilesDir(), "guest/boot.log");
        try (RandomAccessFile raf = new RandomAccessFile(log, "r")) {
            long len = raf.length();
            long start = Math.max(0, len - 4096);
            byte[] b = new byte[(int) (len - start)];
            raf.seek(start);
            raf.readFully(b);
            return new String(b, StandardCharsets.UTF_8);
        } catch (Exception e) {
            return "";
        }
    }

    private void readManifest() throws Exception {
        File mf = new File(guestRoot(), "manifest.json");
        StringBuilder sb = new StringBuilder();
        try (InputStream in = new FileInputStream(mf)) {
            byte[] buf = new byte[4096];
            int n;
            while ((n = in.read(buf)) > 0) {
                sb.append(new String(buf, 0, n, StandardCharsets.UTF_8));
            }
        }
        JSONObject o = new JSONObject(sb.toString());
        guestName = o.optString("guestOs", "One UI 9.0 guest");
        String init = o.optString("init", "/system/bin/samos-init");
        File root = guestRoot();
        String rel = init.startsWith("/") ? init.substring(1) : init;
        if (rel.isEmpty()) {
            throw new IOException("manifest.json: empty init path");
        }
        String rootCanon = root.getCanonicalPath().replace('\\', '/');
        String initCanon = new File(root, rel).getCanonicalPath().replace('\\', '/');
        if (!initCanon.startsWith(rootCanon + "/")) {
            throw new IOException("manifest.json init path escapes guest root: " + init);
        }
        initPath = initCanon.substring(rootCanon.length());
    }

    private void download(String url, File dest) throws IOException {
        HttpURLConnection conn = (HttpURLConnection) new URL(url).openConnection();
        conn.setConnectTimeout(10000);
        conn.setReadTimeout(30000);
        try {
            int code = conn.getResponseCode();
            if (code < 200 || code >= 300) {
                throw new IOException("Download failed: HTTP " + code);
            }
            int total = conn.getContentLength();
            try (InputStream in = new BufferedInputStream(conn.getInputStream());
                 OutputStream out = new FileOutputStream(dest)) {
                byte[] buf = new byte[16384];
                long done = 0;
                int n;
                while ((n = in.read(buf)) > 0) {
                    out.write(buf, 0, n);
                    done += n;
                    if (total > 0) {
                        notifyListeners(STATE_BOOTING, "Downloading guest image\u2026",
                                (int) (5 + 75 * done / total));
                    }
                }
            }
        } finally {
            conn.disconnect();
        }
    }

    private void copyAsset(String name, File dest) throws IOException {
        try (InputStream in = ctx.getAssets().open(name);
             OutputStream out = new FileOutputStream(dest)) {
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
            }
        }
    }

    private void extract(File zip, File destDir) throws IOException {
        File tmp = new File(destDir.getParentFile(), "system.extracting");
        deleteRecursive(tmp);
        tmp.mkdirs();
        try (ZipFile zf = new ZipFile(zip)) {
            if (zf.getEntry("manifest.json") == null) {
                throw new IOException("Invalid guest image: manifest.json missing");
            }
            Enumeration<? extends ZipEntry> entries = zf.entries();
            int count = 0;
            while (entries.hasMoreElements()) {
                ZipEntry e = entries.nextElement();
                File out = new File(tmp, e.getName());
                String canon = out.getCanonicalPath();
                if (!canon.startsWith(tmp.getCanonicalPath() + File.separator)
                        && !canon.equals(tmp.getCanonicalPath())) {
                    throw new IOException("Zip entry escapes image root: " + e.getName());
                }
                if (e.isDirectory()) {
                    out.mkdirs();
                } else {
                    out.getParentFile().mkdirs();
                    try (InputStream in = zf.getInputStream(e);
                         OutputStream o = new FileOutputStream(out)) {
                        byte[] b = new byte[16384];
                        int n;
                        while ((n = in.read(b)) > 0) {
                            o.write(b, 0, n);
                        }
                    }
                    out.setExecutable(true, false);
                }
                count++;
                if (count % 8 == 0) {
                    notifyListeners(STATE_BOOTING, "Unpacking guest image\u2026",
                            80 + Math.min(15, count));
                }
            }
        }
        // Swap in the new image; keep the previously working image if the swap fails.
        File old = new File(destDir.getParentFile(), "system.old");
        deleteRecursive(old);
        boolean hadOld = destDir.isDirectory();
        if (hadOld && !destDir.renameTo(old)) {
            deleteRecursive(tmp);
            throw new IOException("Could not stage previous image for replacement");
        }
        if (!tmp.renameTo(destDir)) {
            if (hadOld) {
                old.renameTo(destDir); // best-effort restore of the working image
            }
            deleteRecursive(tmp);
            throw new IOException("Could not finalize image install");
        }
        deleteRecursive(old);
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        File[] kids = f.listFiles();
        if (kids != null) {
            for (File k : kids) deleteRecursive(k);
        }
        f.delete();
    }
}
