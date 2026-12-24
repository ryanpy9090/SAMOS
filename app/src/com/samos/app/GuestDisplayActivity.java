package com.samos.app;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.MappedByteBuffer;
import java.nio.channels.FileChannel;

/**
 * Fullscreen SurfaceView showing the guest display. The guest OS renders its own
 * framebuffer into a shared memory file (guestRoot/dev/fb0, header + RGBA pixels);
 * this activity maps that file, blits new frames to the Surface (letterboxed to
 * the guest aspect ratio), and forwards touch input into guestRoot/dev/input/touch
 * as 16-byte little-endian events (type, x, y, seq). Until the guest framebuffer
 * appears (and if the guest exits), it shows the live guest boot log instead.
 */
public class GuestDisplayActivity extends SamosActivity {
    private static final int FB_W = 1440;
    private static final int FB_H = 2304;
    private static final int FB_HDR = 64;
    private static final int FB_MAGIC = 0x53414D46; // "SAMF"
    private static final long FB_SIZE = FB_HDR + (long) FB_W * FB_H * 4;

    private static final int EV_DOWN = 0;
    private static final int EV_MOVE = 1;
    private static final int EV_UP = 2;

    private SurfaceHolder holder;
    private volatile boolean rendering;
    private Thread renderThread;

    private MappedByteBuffer fbMap;
    private int lastSeq = -1;
    private Bitmap frameBitmap;

    private RandomAccessFile touchRaf;
    private long touchPos;
    private int evSeq = 1;

    // current letterbox geometry (for touch coordinate mapping)
    private volatile float drawScale = 1f;
    private volatile float drawDx = 0f;
    private volatile float drawDy = 0f;
    private volatile String failMessage = null;

    private final SurfaceHolder.Callback surfaceCb = new SurfaceHolder.Callback() {
        @Override public void surfaceCreated(SurfaceHolder h) {
            holder = h;
            startRender();
        }

        @Override public void surfaceChanged(SurfaceHolder h, int format, int width, int height) { }

        @Override public void surfaceDestroyed(SurfaceHolder h) {
            rendering = false;
        }
    };

    private void startRender() {
        if (rendering) return;
        rendering = true;
        renderThread = new Thread(this::renderLoop, "samos-guest-display");
        renderThread.start();
    }

    private boolean tryMapFramebuffer() {
        File fb = GuestBootManager.get(this).fbFile();
        if (!fb.isFile() || fb.length() != FB_SIZE) return false;
        try (RandomAccessFile raf = new RandomAccessFile(fb, "r")) {
            MappedByteBuffer map = raf.getChannel().map(FileChannel.MapMode.READ_ONLY, 0, FB_SIZE);
            map.order(ByteOrder.LITTLE_ENDIAN);
            if (map.getInt(0) != FB_MAGIC) return false;
            fbMap = map;
            frameBitmap = Bitmap.createBitmap(FB_W, FB_H, Bitmap.Config.ARGB_8888);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    private void renderLoop() {
        Paint bg = new Paint();
        bg.setColor(0xFF0A0A0C);
        Paint header = new Paint(Paint.ANTI_ALIAS_FLAG);
        header.setColor(Color.WHITE);
        header.setTextSize(64);
        header.setFakeBoldText(true);
        Paint sub = new Paint(Paint.ANTI_ALIAS_FLAG);
        sub.setColor(0xFF9AA7B5);
        sub.setTextSize(30);
        Paint mono = new Paint(Paint.ANTI_ALIAS_FLAG);
        mono.setColor(0xFF8FDBB2);
        mono.setTextSize(26);
        mono.setTypeface(Typeface.MONOSPACE);
        Paint bitmapPaint = new Paint(Paint.FILTER_BITMAP_FLAG);

        while (rendering) {
            Surface s = holder == null ? null : holder.getSurface();
            if (s == null || !s.isValid()) {
                try { Thread.sleep(120); } catch (InterruptedException e) { return; }
                continue;
            }
            if (fbMap == null && !tryMapFramebuffer()) {
                drawConsole(s, bg, header, sub, mono);
                try { Thread.sleep(250); } catch (InterruptedException e) { return; }
                continue;
            }
            Canvas c = null;
            try {
                c = holder.lockCanvas();
                if (c != null) {
                    int seq = fbMap.getInt(FB_HDR + 5 * 4);
                    if (seq != lastSeq) {
                        lastSeq = seq;
                        ByteBuffer px = fbMap.duplicate();
                        px.position(FB_HDR);
                        px.order(ByteOrder.LITTLE_ENDIAN);
                        frameBitmap.copyPixelsFromBuffer(px);
                    }
                    c.drawColor(Color.BLACK);
                    float scale = Math.min(c.getWidth() / (float) FB_W, c.getHeight() / (float) FB_H);
                    float dx = (c.getWidth() - FB_W * scale) / 2f;
                    float dy = (c.getHeight() - FB_H * scale) / 2f;
                    drawScale = scale;
                    drawDx = dx;
                    drawDy = dy;
                    c.drawBitmap(frameBitmap, null,
                            new RectF(dx, dy, dx + FB_W * scale, dy + FB_H * scale), bitmapPaint);
                }
            } finally {
                if (c != null) holder.unlockCanvasAndPost(c);
            }
            try { Thread.sleep(24); } catch (InterruptedException e) { return; }
        }
    }

    /** Fallback view: live boot log console (also used if the guest exits). */
    private void drawConsole(Surface s, Paint bg, Paint header, Paint sub, Paint mono) {
        Canvas c = null;
        try {
            c = s.lockCanvas(null);
            if (c == null) return;
            c.drawRect(0, 0, c.getWidth(), c.getHeight(), bg);
            c.drawText("One UI 9.0", 48, 140, header);
            String msg = failMessage != null ? failMessage
                    : GuestBootManager.get(this).getGuestName() + "  \u2014  SAMOS guest";
            c.drawText(msg, 48, 190, sub);
            String log = GuestBootManager.get(this).readBootLogTail();
            String[] lines = log.split("\n");
            int max = lines.length > 18 ? 18 : lines.length;
            float y = c.getHeight() - 220 - (max - 1) * 36;
            for (int i = lines.length - max; i < lines.length; i++) {
                if (lines[i].length() > 90) lines[i] = lines[i].substring(0, 90);
                c.drawText(lines[i], 48, y, mono);
                y += 36;
            }
        } finally {
            if (c != null) s.unlockCanvasAndPost(c);
        }
    }

    private void writeTouchEvent(int type, float fbX, float fbY) {
        try {
            if (touchRaf == null) {
                File tf = GuestBootManager.get(this).touchFile();
                if (!tf.isFile()) return;
                touchRaf = new RandomAccessFile(tf, "rws");
                touchPos = 0;
            }
            // the guest recreates the file on boot; detect reset by size
            if (touchRaf.length() < touchPos) {
                touchRaf.close();
                touchRaf = new RandomAccessFile(GuestBootManager.get(this).touchFile(), "rws");
                touchPos = 0;
            }
            ByteBuffer buf = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN);
            buf.putInt(type);
            buf.putInt(Math.max(0, Math.min(FB_W - 1, (int) fbX)));
            buf.putInt(Math.max(0, Math.min(FB_H - 1, (int) fbY)));
            buf.putInt(evSeq++);
            touchRaf.seek(touchPos);
            touchRaf.write(buf.array());
            touchPos += 16;
        } catch (IOException e) {
            // guest went away; ignore
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        int type;
        int action = ev.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) type = EV_DOWN;
        else if (action == MotionEvent.ACTION_MOVE) type = EV_MOVE;
        else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) type = EV_UP;
        else type = -1;
        if (type >= 0 && fbMap != null) {
            float fx = (ev.getX() - drawDx) / drawScale;
            float fy = (ev.getY() - drawDy) / drawScale;
            writeTouchEvent(type, fx, fy);
        }
        return super.dispatchTouchEvent(ev);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_guest_display);
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        SurfaceView surface = findViewById(R.id.guest_surface);
        surface.getHolder().addCallback(surfaceCb);
        TextView status = findViewById(R.id.guest_status);
        status.setText(getString(R.string.guest_status_running));
        status.setOnClickListener(v -> finish());
        GuestBootManager.get(this).addListener((state, message, progress) -> {
            if (state == GuestBootManager.STATE_FAILED) {
                failMessage = message;
            }
        });
    }

    @Override
    protected void onDestroy() {
        rendering = false;
        GuestBootManager.get(this); // keep the manager alive; guest keeps running
        if (touchRaf != null) {
            try { touchRaf.close(); } catch (IOException ignored) { }
            touchRaf = null;
        }
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        // back leaves the guest display; the guest keeps running in the container
        finish();
    }
}
