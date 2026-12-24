package com.samos.app;

import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.text.Editable;
import android.text.TextWatcher;
import android.util.AttributeSet;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.GridView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/** Swipe-up app drawer with search (original implementation, One UI style). */
public class DrawerView extends FrameLayout {
    private final View scrim;
    private final LinearLayout panel;
    private final EditText search;
    private final GridView grid;
    private final AppsAdapter adapter;
    private final List<AppInfo> all = new ArrayList<>();
    private AppIconView.Listener iconListener;

    public DrawerView(Context c, AttributeSet a) {
        super(c, a);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        int night = getResources().getConfiguration().uiMode
                & android.content.res.Configuration.UI_MODE_NIGHT_MASK;
        boolean darkUi = night == android.content.res.Configuration.UI_MODE_NIGHT_YES;

        scrim = new View(c);
        scrim.setBackgroundColor(0x99000000);
        scrim.setOnClickListener(v -> close());
        addView(scrim, new FrameLayout.LayoutParams(-1, -1));

        panel = new LinearLayout(c);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(darkUi ? 0xF71C2029 : 0xF7FFFFFF);
        panel.setPadding(pad, pad, pad, pad);
        panel.setElevation(12);
        addView(panel, new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM));

        search = new EditText(c);
        search.setHint(R.string.drawer_search_hint);
        search.setTextSize(16);
        search.setMaxLines(1);
        panel.addView(search, new LinearLayout.LayoutParams(-1, -2));

        grid = new GridView(c);
        grid.setNumColumns(4);
        grid.setVerticalSpacing(pad);
        grid.setHorizontalSpacing(pad / 2);
        grid.setSelector(new ColorDrawable(0));
        adapter = new AppsAdapter();
        grid.setAdapter(adapter);
        panel.addView(grid, new LinearLayout.LayoutParams(-1, 0, 1f));

        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c2) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int c2) { }
            @Override public void afterTextChanged(Editable s) { adapter.filter(s.toString()); }
        });

        setVisibility(GONE);
        scrim.setAlpha(0f);
        panel.setTranslationY(10000);
    }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        super.onSizeChanged(w, h, ow, oh);
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) panel.getLayoutParams();
        lp.height = (int) (h * 0.78f);
        panel.setLayoutParams(lp);
    }

    public void setIconListener(AppIconView.Listener l) {
        iconListener = l;
    }

    public void setApps(List<AppInfo> apps) {
        all.clear();
        all.addAll(apps);
        adapter.filter("");
    }

    public void setColumns(int cols) {
        grid.setNumColumns(cols);
    }

    public void open() {
        setVisibility(VISIBLE);
        panel.setTranslationY(panel.getHeight());
        panel.animate().translationY(0).setDuration(220).start();
        scrim.animate().alpha(1f).setDuration(220).start();
        post(() -> search.requestFocus());
    }

    public void close() {
        panel.animate().translationY(panel.getHeight()).setDuration(200)
                .withEndAction(() -> setVisibility(GONE)).start();
        scrim.animate().alpha(0f).setDuration(200).start();
        search.setText("");
    }

    public boolean isOpen() {
        return getVisibility() == VISIBLE;
    }

    private class AppsAdapter extends BaseAdapter {
        private final List<AppInfo> shown = new ArrayList<>();

        void filter(String q) {
            shown.clear();
            String needle = q == null ? "" : q.trim().toLowerCase(Locale.US);
            for (AppInfo a : all) {
                if (needle.isEmpty() || a.label.toLowerCase(Locale.US).contains(needle)) {
                    shown.add(a);
                }
            }
            notifyDataSetChanged();
        }

        @Override public int getCount() { return shown.size(); }
        @Override public Object getItem(int position) { return shown.get(position); }
        @Override public long getItemId(int position) { return position; }

        @Override
        public View getView(int position, View convertView, ViewGroup parent) {
            AppIconView v = convertView instanceof AppIconView
                    ? (AppIconView) convertView
                    : new AppIconView(getContext());
            v.bind(shown.get(position), iconListener);
            return v;
        }
    }
}
