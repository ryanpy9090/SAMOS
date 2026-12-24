package com.samos.app;

import android.content.Context;
import android.content.SharedPreferences;

/** Typed wrapper around the app single SharedPreferences file. */
public final class Prefs {
    public static final String FILE = "samos_prefs";
    public static final String KEY_DARK_MODE = "dark_mode";   // system | dark | light
    public static final String KEY_WALLPAPER = "wallpaper";   // 0..2
    public static final String KEY_GRID_SIZE = "grid_size";   // 4 | 5 columns
    public static final String KEY_SETUP_DONE = "setup_done";

    private final SharedPreferences p;

    public Prefs(Context c) {
        p = c.getApplicationContext().getSharedPreferences(FILE, Context.MODE_PRIVATE);
    }

    public String darkMode() { return p.getString(KEY_DARK_MODE, "system"); }
    public void setDarkMode(String m) { p.edit().putString(KEY_DARK_MODE, m).apply(); }

    public int wallpaper() { return p.getInt(KEY_WALLPAPER, 0); }
    public void setWallpaper(int w) { p.edit().putInt(KEY_WALLPAPER, w).apply(); }

    public int gridSize() { return p.getInt(KEY_GRID_SIZE, 4); }
    public void setGridSize(int g) { p.edit().putInt(KEY_GRID_SIZE, g).apply(); }

    public boolean setupDone() { return p.getBoolean(KEY_SETUP_DONE, false); }
    public void setSetupDone(boolean d) { p.edit().putBoolean(KEY_SETUP_DONE, d).apply(); }
}
