package com.samos.app;

import android.content.Intent;
import android.os.Bundle;
import android.widget.Button;
import android.widget.TextView;

/**
 * One UI style boot screen. On first run it installs the bundled One UI 9.0 guest
 * image automatically (no URL, no user choice needed), then boots the guest and
 * hands over to the fullscreen guest display (which shows the guest's own boot
 * animation from its framebuffer).
 */
public class BootActivity extends SamosActivity {
    private ProgressRingView ring;
    private TextView stage;
    private Button action;
    private boolean launchedDisplay;

    private final GuestBootManager.Listener listener = (state, message, progress) -> {
        ring.setProgress(progress);
        stage.setText(message);
        if (state == GuestBootManager.STATE_RUNNING && !launchedDisplay) {
            launchedDisplay = true;
            startActivity(new Intent(this, GuestDisplayActivity.class));
            finish();
        } else if (state == GuestBootManager.STATE_FAILED) {
            action.setText(R.string.boot_close);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_boot);
        ring = findViewById(R.id.boot_ring);
        stage = findViewById(R.id.boot_stage);
        action = findViewById(R.id.boot_action);

        GuestBootManager gb = GuestBootManager.get(this);
        action.setOnClickListener(v -> finish());

        if (gb.getState() == GuestBootManager.STATE_RUNNING) {
            // guest is already alive: straight to the display
            launchedDisplay = true;
            startActivity(new Intent(this, GuestDisplayActivity.class));
            finish();
            return;
        }
        gb.addListener(listener);
        if (!gb.hasImage()) {
            // first run: auto-install the bundled image, then boot it
            stage.setText(R.string.boot_installing);
            gb.installAndBoot(listener);
        } else if (gb.getState() != GuestBootManager.STATE_BOOTING) {
            gb.boot();
        }
    }

    @Override
    protected void onDestroy() {
        GuestBootManager.get(this).removeListener(listener);
        super.onDestroy();
    }
}
