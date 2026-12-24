package com.samos.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.SystemClock;
import android.util.AttributeSet;
import android.view.View;

/** Boot progress ring: indeterminate spinner, or determinate arc once progress is known. */
public class ProgressRingView extends View {
    private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint track = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF oval = new RectF();
    private volatile int progress = -1;

    public ProgressRingView(Context c, AttributeSet a) {
        super(c, a);
        float d = getResources().getDisplayMetrics().density;
        ring.setStrokeWidth(6 * d);
        ring.setStyle(Paint.Style.STROKE);
        ring.setStrokeCap(Paint.Cap.ROUND);
        ring.setColor(0xFF1259C3);
        track.setStrokeWidth(6 * d);
        track.setStyle(Paint.Style.STROKE);
        track.setColor(0x22FFFFFF);
    }

    public void setProgress(int p) {
        progress = p;
        postInvalidateOnAnimation();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float d = getResources().getDisplayMetrics().density;
        float inset = 8 * d;
        oval.set(inset, inset, getWidth() - inset, getHeight() - inset);
        canvas.drawArc(oval, 0, 360, false, track);
        if (progress < 0) {
            long t = SystemClock.uptimeMillis() % 1400;
            float start = (t / 1400f) * 360f;
            canvas.drawArc(oval, start, 110, false, ring);
            postInvalidateOnAnimation();
        } else {
            canvas.drawArc(oval, -90, Math.max(2, 3.6f * progress), false, ring);
        }
    }
}
