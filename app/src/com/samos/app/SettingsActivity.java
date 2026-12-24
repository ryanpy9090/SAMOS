package com.samos.app;

import android.app.AlertDialog;
import android.os.Bundle;
import android.view.View;
import android.widget.Button;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;

/** SAMOS Settings: dark mode, wallpaper, grid size, About. */
public class SettingsActivity extends SamosActivity {
    private Prefs prefs;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = new Prefs(this);
        setContentView(R.layout.activity_settings);

        RadioGroup dark = findViewById(R.id.dark_mode_group);
        String mode = prefs.darkMode();
        dark.check("dark".equals(mode) ? R.id.dark_on
                : "light".equals(mode) ? R.id.dark_off : R.id.dark_system);
        dark.setOnCheckedChangeListener((g, id) -> {
            prefs.setDarkMode(id == R.id.dark_on ? "dark"
                    : id == R.id.dark_off ? "light" : "system");
            recreate();
        });

        View w0 = findViewById(R.id.wallpaper_0);
        View w1 = findViewById(R.id.wallpaper_1);
        View w2 = findViewById(R.id.wallpaper_2);
        View.OnClickListener pick = v -> {
            int i = v.getId() == R.id.wallpaper_0 ? 0
                    : v.getId() == R.id.wallpaper_1 ? 1 : 2;
            prefs.setWallpaper(i);
            Toast.makeText(this, R.string.toast_wallpaper, Toast.LENGTH_SHORT).show();
        };
        w0.setOnClickListener(pick);
        w1.setOnClickListener(pick);
        w2.setOnClickListener(pick);

        RadioGroup grid = findViewById(R.id.grid_size_group);
        grid.check(prefs.gridSize() == 5 ? R.id.grid_5 : R.id.grid_4);
        grid.setOnCheckedChangeListener((g, id) ->
                prefs.setGridSize(id == R.id.grid_5 ? 5 : 4));

        Button license = findViewById(R.id.open_license);
        license.setOnClickListener(v -> showLicense());
    }

    private void showLicense() {
        String text;
        try (BufferedReader r = new BufferedReader(
                new InputStreamReader(getAssets().open("gpl-3.0.txt")))) {
            StringBuilder sb = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null) {
                sb.append(line).append('\n');
            }
            text = sb.toString();
        } catch (IOException e) {
            text = "License file missing: " + e;
        }
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextSize(11);
        int p = dp(16);
        tv.setPadding(p, p, p, p);
        ScrollView sv = new ScrollView(this);
        sv.addView(tv);
        new AlertDialog.Builder(this)
                .setTitle("GNU GPL-3.0")
                .setView(sv)
                .setPositiveButton(android.R.string.ok, null)
                .show();
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }
}
