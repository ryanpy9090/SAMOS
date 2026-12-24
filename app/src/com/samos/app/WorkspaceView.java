package com.samos.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.widget.Scroller;

/** Horizontal paging container for home-screen pages (original implementation). */
public class WorkspaceView extends ViewGroup {
    private final Scroller scroller;
    private VelocityTracker velocity;
    private int currentPage;
    private int touchSlop;
    private float lastX;
    private float lastY;
    private float downX;
    private final Paint dotOn = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint dotOff = new Paint(Paint.ANTI_ALIAS_FLAG);

    public WorkspaceView(Context c, AttributeSet a) {
        super(c, a);
        scroller = new Scroller(c);
        touchSlop = ViewConfiguration.get(c).getScaledTouchSlop();
        dotOn.setColor(0xFFFFFFFF);
        dotOff.setColor(0x66FFFFFF);
        setWillNotDraw(false);
    }

    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        int mw = MeasureSpec.getSize(wSpec);
        int mh = MeasureSpec.getSize(hSpec);
        setMeasuredDimension(mw, mh);
        int cw = MeasureSpec.makeMeasureSpec(mw, MeasureSpec.EXACTLY);
        int ch = MeasureSpec.makeMeasureSpec(mh, MeasureSpec.EXACTLY);
        for (int i = 0; i < getChildCount(); i++) {
            getChildAt(i).measure(cw, ch);
        }
    }

    @Override
    protected void onLayout(boolean changed, int l, int t, int r, int b) {
        int w = r - l;
        int h = b - t;
        for (int i = 0; i < getChildCount(); i++) {
            View c = getChildAt(i);
            c.layout(i * w, 0, (i + 1) * w, h);
        }
        scrollTo(currentPage * w, 0);
    }

    @Override
    public boolean onInterceptTouchEvent(MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                lastX = e.getX();
                lastY = e.getY();
                downX = lastX;
                if (!scroller.isFinished()) scroller.abortAnimation();
                break;
            case MotionEvent.ACTION_MOVE:
                if (Math.abs(e.getX() - lastX) > touchSlop
                        && Math.abs(e.getX() - lastX) > Math.abs(e.getY() - lastY)) {
                    return true;
                }
                break;
            default:
                break;
        }
        return false;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (velocity == null) velocity = VelocityTracker.obtain();
        velocity.addMovement(e);
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                lastX = e.getX();
                break;
            case MotionEvent.ACTION_MOVE: {
                float dx = lastX - e.getX();
                scrollBy((int) dx, 0);
                lastX = e.getX();
                break;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL: {
                velocity.computeCurrentVelocity(1000);
                float vx = velocity.getXVelocity();
                int w = getWidth();
                int target;
                if (Math.abs(vx) > 1200) {
                    target = vx < 0 ? currentPage + 1 : currentPage - 1;
                } else {
                    target = Math.round((getScrollX() + (e.getX() - downX) * 0.4f) / (float) w);
                }
                target = Math.max(0, Math.min(getChildCount() - 1, target));
                smoothTo(target);
                velocity.recycle();
                velocity = null;
                break;
            }
            default:
                break;
        }
        return true;
    }

    private void smoothTo(int page) {
        currentPage = page;
        int w = getWidth();
        scroller.startScroll(getScrollX(), 0, page * w - getScrollX(), 0, 320);
        postInvalidateOnAnimation();
    }

    public int getCurrentPage() {
        return currentPage;
    }

    @Override
    public void computeScroll() {
        if (scroller.computeScrollOffset()) {
            scrollTo(scroller.getCurrX(), 0);
            postInvalidateOnAnimation();
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        int n = getChildCount();
        if (n < 2) return;
        int w = getWidth();
        float r = 4 * getResources().getDisplayMetrics().density;
        float totalW = n * (r * 3);
        float x0 = (w - totalW + r) / 2f;
        float y = getHeight() - r * 4;
        for (int i = 0; i < n; i++) {
            canvas.drawCircle(x0 + i * r * 3, y,
                    i == currentPage ? r : r * 0.6f,
                    i == currentPage ? dotOn : dotOff);
        }
    }
}
