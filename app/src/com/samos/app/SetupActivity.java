package com.samos.app;

import android.os.Bundle;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

/** First-run setup: obtain the guest system image (bundled test image or download URL). */
public class SetupActivity extends SamosActivity {
    private EditText url;
    private TextView status;
    private ProgressBar bar;
    private Button bundledBtn;
    private Button downloadBtn;
    private boolean working;

    private final GuestBootManager.Listener listener = (state, message, progress) -> {
        bar.setVisibility(state == GuestBootManager.STATE_BOOTING ? View.VISIBLE : View.GONE);
        bar.setProgress(progress);
        status.setText(message);
        if (state == GuestBootManager.STATE_READY) {
            new Prefs(this).setSetupDone(true);
            Toast.makeText(this, message, Toast.LENGTH_SHORT).show();
            finish();
        } else if (state == GuestBootManager.STATE_FAILED) {
            working = false;
            bundledBtn.setEnabled(true);
            downloadBtn.setEnabled(true);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_setup);
        url = findViewById(R.id.setup_url);
        status = findViewById(R.id.setup_status);
        bar = findViewById(R.id.setup_progress);
        bundledBtn = findViewById(R.id.setup_bundled);
        downloadBtn = findViewById(R.id.setup_download);
        Button skip = findViewById(R.id.setup_skip);

        bundledBtn.setOnClickListener(v -> {
            if (working) return;
            working = true;
            bundledBtn.setEnabled(false);
            downloadBtn.setEnabled(false);
            GuestBootManager.get(this).acquireBundledImage(listener);
        });
        downloadBtn.setOnClickListener(v -> {
            if (working) return;
            String u = url.getText().toString().trim();
            if (u.isEmpty()) {
                status.setText(R.string.setup_url_hint);
                return;
            }
            working = true;
            bundledBtn.setEnabled(false);
            downloadBtn.setEnabled(false);
            GuestBootManager.get(this).acquireFromUrl(u, listener);
        });
        skip.setOnClickListener(v -> {
            new Prefs(this).setSetupDone(true);
            finish();
        });
    }
}
