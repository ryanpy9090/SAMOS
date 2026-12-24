package com.samos.app;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.os.Bundle;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.Button;
import android.widget.TextView;

/**
 * Full-screen SurfaceView showing the guest display. In v0.1-beta this renders the
 * live console output of the guest init process; the guest framebuffer bridge is staged.
 */
public class GuestDisplayActivity extends SamosActivity {
    private SurfaceHolder holder;
    private volatile boolean rendering;
    private Thread renderThread;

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
        rendering = true;
        renderThread = new Thread(this::renderLoop, "samos-guest-display");
        renderThread.start();
    }

    private void renderLoop() {
        Paint bg = new Paint();
        bg.setColor(0xFF0B0E14);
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
        mono.setTypeface(android.graphics.Typeface.MONOSPACE);

        while (rendering) {
            Surface s = holder == null ? null : holder.getSurface();
            if (s == null || !s.isValid()) {
                try { Thread.sleep(200); } catch (InterruptedException e) { return; }
                continue;
            }
            Canvas c = null;
            try {
                c = holder.lockCanvas();
                if (c != null) {
                    c.drawRect(0, 0, c.getWidth(), c.getHeight(), bg);
                    c.drawText("One UI 9.0", 48, 140, header);
                    c.drawText(GuestBootManager.get(this).getGuestName()
                            + "  \u2014  SAMOS guest", 48, 190, sub);
                    String log = GuestBootManager.get(this).readBootLogTail();
                    String[] lines = log.split("\n");
                    int max = lines.length > 18 ? 18 : lines.length;
                    float y = c.getHeight() - 220 - (max - 1) * 36;
                    for (int i = lines.length - max; i < lines.length; i++) {
                        if (lines[i].length() > 90) lines[i] = lines[i].substring(0, 90);
                        c.drawText(lines[i], 48, y, mono);
                        y += 36;
                    }
                }
            } finally {
                if (c != null) holder.unlockCanvasAndPost(c);
            }
            try { Thread.sleep(700); } catch (InterruptedException e) { return; }
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_guest_display);
        SurfaceView surface = findViewById(R.id.guest_surface);
        surface.getHolder().addCallback(surfaceCb);
        TextView status = findViewById(R.id.guest_status);
        status.setText(getString(R.string.guest_status_running));
        Button exit = findViewById(R.id.guest_exit);
        exit.setOnClickListener(v -> finish());
    }

    @Override
    protected void onDestroy() {
        rendering = false;
        super.onDestroy();
    }
}
