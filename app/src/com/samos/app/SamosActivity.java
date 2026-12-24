package com.samos.app;

import android.app.Activity;
import android.content.Context;
import android.content.res.Configuration;
import android.os.Bundle;

/**
 * Base activity. Applies the user-selected app dark mode (follow system / dark / light)
 * by overriding the uiMode configuration at attach time (original implementation).
 */
public abstract class SamosActivity extends Activity {

    @Override
    protected void attachBaseContext(Context base) {
        Prefs prefs = new Prefs(base);
        String mode = prefs.darkMode();
        if (!"system".equals(mode)) {
            Configuration config = new Configuration(base.getResources().getConfiguration());
            int night = "dark".equals(mode)
                    ? Configuration.UI_MODE_NIGHT_YES
                    : Configuration.UI_MODE_NIGHT_NO;
            config.uiMode = (config.uiMode & ~Configuration.UI_MODE_NIGHT_MASK) | night;
            base = base.createConfigurationContext(config);
        }
        super.attachBaseContext(base);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
    }
}
