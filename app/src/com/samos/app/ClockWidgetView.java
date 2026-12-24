package com.samos.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.util.AttributeSet;
import android.view.View;

import java.util.Calendar;
import java.util.Locale;

/** One UI style large clock + date widget (original implementation). */
public class ClockWidgetView extends View {
    private final Paint timePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint datePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            invalidate();
            postDelayed(this, 15000);
        }
    };

    public ClockWidgetView(Context c, AttributeSet a) {
        super(c, a);
        timePaint.setColor(Color.WHITE);
        timePaint.setTextAlign(Paint.Align.CENTER);
        timePaint.setFakeBoldText(true);
        datePaint.setColor(0xB3FFFFFF);
        datePaint.setTextAlign(Paint.Align.CENTER);
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        post(tick);
    }

    @Override
    protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        removeCallbacks(tick);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        int w = getWidth();
        if (w == 0) return;
        Calendar cal = Calendar.getInstance();
        Locale locale = Locale.getDefault();
        int h24 = cal.get(Calendar.HOUR_OF_DAY);
        String ampm;
        String time;
        if (android.text.format.DateFormat.is24HourFormat(getContext())) {
            time = String.format(locale, "%02d:%02d", h24, cal.get(Calendar.MINUTE));
            ampm = "";
        } else {
            int h12 = h24 % 12;
            if (h12 == 0) h12 = 12;
            time = String.format(locale, "%d:%02d", h12, cal.get(Calendar.MINUTE));
            String ap = cal.getDisplayName(Calendar.AM_PM, Calendar.SHORT, locale);
            ampm = ap == null ? (h24 < 12 ? "AM" : "PM") : ap.toUpperCase(locale);
        }

        float ts = w / 6.0f;
        timePaint.setTextSize(ts);
        datePaint.setTextSize(ts * 0.30f);
        float gap = ts * 0.18f;
        float timeW = timePaint.measureText(time);
        float ampmW = datePaint.measureText(ampm);
        float total = timeW + gap + ampmW;
        float startX = (w - total) / 2f;
        float baseY = ts * 1.05f;

        Paint.Align tAlign = timePaint.getTextAlign();
        Paint.Align dAlign = datePaint.getTextAlign();
        timePaint.setTextAlign(Paint.Align.LEFT);
        datePaint.setTextAlign(Paint.Align.LEFT);
        canvas.drawText(time, startX, baseY, timePaint);
        canvas.drawText(ampm, startX + timeW + gap, baseY, datePaint);

        String day = cal.getDisplayName(Calendar.DAY_OF_WEEK, Calendar.LONG, locale);
        String month = cal.getDisplayName(Calendar.MONTH, Calendar.LONG, locale);
        String date = String.format(locale, "%s, %s %d",
                day == null ? "" : day, month == null ? "" : month, cal.get(Calendar.DAY_OF_MONTH));
        datePaint.setTextAlign(Paint.Align.CENTER);
        canvas.drawText(date, w / 2f, baseY + ts * 0.72f, datePaint);
        timePaint.setTextAlign(tAlign);
        datePaint.setTextAlign(dAlign);
    }
}
