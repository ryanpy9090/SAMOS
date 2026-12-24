package com.samos.app;

import android.app.Application;
import android.util.Log;

/** Application entry point. Initializes the guest image manager. */
public class SamosApp extends Application {
    @Override
    public void onCreate() {
        super.onCreate();
        GuestBootManager.get(this);
        Log.i("SAMOS", "SAMOS v0.1-beta starting; runner: " + GuestRunner.nativeVersion());
    }
}
