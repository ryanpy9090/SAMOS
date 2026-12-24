package com.samos.app;

import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Bundle;
import android.provider.Settings;
import android.view.GestureDetector;
import android.view.MotionEvent;
import android.view.View;
import android.widget.BaseAdapter;
import android.widget.GridView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * One UI style home shell: paged app icons, dock, swipe-up drawer with search,
 * long-press menu, clock widget. The guest OS boot is one dock tap away.
 */
public class LauncherActivity extends SamosActivity {
    private WorkspaceView workspace;
    private LinearLayout dock;
    private DrawerView drawer;
    private Prefs prefs;
    private GestureDetector gestures;
    private final List<AppInfo> apps = new ArrayList<>();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = new Prefs(this);
        setContentView(R.layout.activity_launcher);
        workspace = findViewById(R.id.workspace);
        dock = findViewById(R.id.dock);
        drawer = findViewById(R.id.drawer);
        drawer.setIconListener(this::onIconLongPress);

        gestures = new GestureDetector(this, new GestureDetector.SimpleOnGestureListener() {
            @Override
            public boolean onFling(MotionEvent e1, MotionEvent e2, float vx, float vy) {
                if (drawer.isOpen() || e2 == null) return false;
                if (vy < -900 && e2.getY() > workspace.getHeight() * 0.5f) {
                    drawer.open();
                    return true;
                }
                return false;
            }
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyWallpaper();
        buildHome();
        // First run: no guest image yet — auto-install and boot the bundled
        // One UI 9.0 guest (replaces the old manual setup/download flow).
        GuestBootManager gb = GuestBootManager.get(this);
        if (!gb.hasImage() && gb.getState() == GuestBootManager.STATE_NO_IMAGE) {
            startActivity(new Intent(this, BootActivity.class));
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        gestures.onTouchEvent(ev);
        return super.dispatchTouchEvent(ev);
    }

    @Override
    public void onBackPressed() {
        if (drawer.isOpen()) {
            drawer.close();
        } else {
            moveTaskToBack(true);
        }
    }

    private void applyWallpaper() {
        int[] walls = {R.drawable.wallpaper_0, R.drawable.wallpaper_1, R.drawable.wallpaper_2};
        findViewById(R.id.launcher_root).setBackgroundResource(
                walls[Math.max(0, Math.min(2, prefs.wallpaper()))]);
    }

    private void buildHome() {
        workspace.removeAllViews();
        dock.removeAllViews();
        loadApps();

        int cols = prefs.gridSize();
        int rows = 6;
        int perPage = cols * rows;

        List<List<AppInfo>> pages = chunk(apps, perPage);
        if (pages.isEmpty()) pages.add(new ArrayList<>());

        float d = getResources().getDisplayMetrics().density;
        for (int p = 0; p < pages.size(); p++) {
            LinearLayout page = new LinearLayout(this);
            page.setOrientation(LinearLayout.VERTICAL);
            if (p == 0) {
                ClockWidgetView clock = new ClockWidgetView(this, null);
                page.addView(clock, new LinearLayout.LayoutParams(-1, (int) (230 * d)));
            }
            GridView grid = new GridView(this);
            grid.setNumColumns(cols);
            grid.setSelector(new android.graphics.drawable.ColorDrawable(0));
            grid.setVerticalSpacing((int) (8 * d));
            grid.setHorizontalSpacing((int) (4 * d));
            grid.setAdapter(new PageAdapter(pages.get(p)));
            page.addView(grid, new LinearLayout.LayoutParams(-1, 0, 1f));
            workspace.addView(page);
        }

        buildDock();
        drawer.setColumns(cols);
        drawer.setApps(apps);
    }

    private void buildDock() {
        int count = Math.min(4, apps.size());
        for (int i = 0; i < count; i++) {
            dock.addView(dockIcon(apps.get(i)));
        }
        dock.addView(guestStartButton());
        dock.addView(settingsButton());
    }

    private ImageView dockIcon(final AppInfo app) {
        ImageView iv = new ImageView(this);
        int s = dp(52);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(s, s);
        lp.setMargins(dp(10), 0, dp(10), 0);
        iv.setLayoutParams(lp);
        iv.setImageDrawable(app.icon);
        iv.setOnClickListener(v -> {
            Intent i = getPackageManager().getLaunchIntentForPackage(app.packageName);
            if (i != null) startActivity(i);
        });
        iv.setOnLongClickListener(v -> {
            showAppMenu(iv, app);
            return true;
        });
        return iv;
    }

    private View guestStartButton() {
        ImageView iv = new ImageView(this);
        int s = dp(56);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(s, s);
        lp.setMargins(dp(16), 0, dp(16), 0);
        iv.setLayoutParams(lp);
        iv.setImageResource(android.R.drawable.ic_media_play);
        iv.setBackgroundResource(R.drawable.guest_start_bg);
        iv.setContentDescription(getString(R.string.guest_start));
        iv.setOnClickListener(v -> startActivity(new Intent(this, BootActivity.class)));
        return iv;
    }

    private View settingsButton() {
        ImageView iv = new ImageView(this);
        int s = dp(44);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(s, s);
        lp.setMargins(dp(14), 0, dp(14), 0);
        iv.setLayoutParams(lp);
        iv.setImageResource(android.R.drawable.ic_menu_preferences);
        iv.setContentDescription(getString(R.string.settings_title));
        iv.setOnClickListener(v -> startActivity(new Intent(this, SettingsActivity.class)));
        return iv;
    }

    private void onIconLongPress(AppInfo app, AppIconView view) {
        showAppMenu(view, app);
    }

    private void showAppMenu(View anchor, final AppInfo app) {
        PopupMenu pm = new PopupMenu(this, anchor);
        pm.getMenu().add(getString(R.string.app_info)).setOnMenuItemClickListener(i -> {
            startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                    Uri.parse("package:" + app.packageName)));
            return true;
        });
        pm.getMenu().add(getString(R.string.uninstall)).setOnMenuItemClickListener(i -> {
            startActivity(new Intent(Intent.ACTION_DELETE,
                    Uri.parse("package:" + app.packageName)));
            return true;
        });
        pm.show();
    }

    private void loadApps() {
        apps.clear();
        PackageManager pm = getPackageManager();
        Intent main = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER);
        List<ResolveInfo> ris = pm.queryIntentActivities(main, 0);
        String self = getPackageName();
        for (ResolveInfo ri : ris) {
            if (ri.activityInfo == null || self.equals(ri.activityInfo.packageName)) continue;
            CharSequence label = ri.loadLabel(pm);
            Drawable icon = ri.loadIcon(pm);
            if (label != null && icon != null) {
                apps.add(new AppInfo(label.toString(), ri.activityInfo.packageName, icon));
            }
        }
        Collections.sort(apps, (a, b) -> a.label.compareToIgnoreCase(b.label));
    }

    private static List<List<AppInfo>> chunk(List<AppInfo> src, int size) {
        List<List<AppInfo>> out = new ArrayList<>();
        for (int i = 0; i < src.size(); i += size) {
            out.add(new ArrayList<>(src.subList(i, Math.min(src.size(), i + size))));
        }
        return out;
    }

    private class PageAdapter extends BaseAdapter {
        private final List<AppInfo> pageApps;

        PageAdapter(List<AppInfo> a) {
            pageApps = a;
        }

        @Override public int getCount() { return pageApps.size(); }
        @Override public Object getItem(int position) { return pageApps.get(position); }
        @Override public long getItemId(int position) { return position; }

        @Override
        public View getView(int position, View convertView, android.view.ViewGroup parent) {
            AppIconView v = convertView instanceof AppIconView
                    ? (AppIconView) convertView
                    : new AppIconView(LauncherActivity.this);
            v.bind(pageApps.get(position), LauncherActivity.this::onIconLongPress);
            return v;
        }
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }
}
