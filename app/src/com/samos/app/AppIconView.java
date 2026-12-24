package com.samos.app;

import android.content.Context;
import android.content.Intent;
import android.util.AttributeSet;
import android.view.Gravity;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Icon + label cell used on home pages and in the app drawer. */
public class AppIconView extends LinearLayout {

    public interface Listener {
        void onLongPress(AppInfo info, AppIconView view);
    }

    private AppInfo info;
    private final ImageView icon;
    private final TextView label;

    public AppIconView(Context c) {
        this(c, null);
    }

    public AppIconView(Context c, AttributeSet a) {
        super(c, a);
        setOrientation(VERTICAL);
        setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = dp(8);
        setPadding(pad, pad, pad, pad);
        icon = new ImageView(c);
        icon.setLayoutParams(new LayoutParams(dp(52), dp(52)));
        label = new TextView(c);
        label.setTextSize(11);
        label.setMaxLines(1);
        label.setGravity(Gravity.CENTER_HORIZONTAL);
        label.setPadding(0, dp(4), 0, 0);
        addView(icon);
        addView(label);
    }

    public void bind(final AppInfo app, final Listener listener) {
        info = app;
        icon.setImageDrawable(app.icon);
        label.setText(app.label);
        setOnClickListener(v -> {
            if (info != null) {
                Intent i = getContext().getPackageManager().getLaunchIntentForPackage(info.packageName);
                if (i != null) getContext().startActivity(i);
            }
        });
        setOnLongClickListener(v -> {
            if (listener != null) listener.onLongPress(info, this);
            return true;
        });
    }

    public AppInfo getApp() {
        return info;
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }
}
