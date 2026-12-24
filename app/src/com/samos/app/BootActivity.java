package com.samos.app;

import android.content.Intent;
import android.os.Bundle;
import android.widget.Button;
import android.widget.TextView;

/** One UI style boot screen: progress ring + "Starting One UI 9.0". */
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
            action.setText(GuestBootManager.get(this).hasImage()
                    ? R.string.boot_close : R.string.boot_setup);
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
        action.setOnClickListener(v -> {
            if (gb.hasImage() && gb.getState() != GuestBootManager.STATE_FAILED) {
                finish();
            } else if (gb.hasImage()) {
                finish();
            } else {
                startActivity(new Intent(this, SetupActivity.class));
                finish();
            }
        });

        if (!gb.hasImage()) {
            stage.setText(R.string.boot_no_image);
            action.setText(R.string.boot_setup);
            ring.setProgress(0);
            return;
        }
        if (gb.getState() == GuestBootManager.STATE_RUNNING) {
            launchedDisplay = true;
            startActivity(new Intent(this, GuestDisplayActivity.class));
            finish();
            return;
        }
        gb.addListener(listener);
        gb.boot();
    }

    @Override
    protected void onDestroy() {
        GuestBootManager.get(this).removeListener(listener);
        super.onDestroy();
    }
}
