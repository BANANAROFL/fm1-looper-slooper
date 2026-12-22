package com.example.fm1looper;

import android.Manifest;
import android.app.Activity;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.view.WindowManager;

public class MainActivity extends Activity {
    private Engine engine;
    private LooperView view;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        engine = new Engine(this, text -> view.setStatus(text));
        view = new LooperView(this, engine, new LooperView.Actions() {
            public void connect() { engine.connect(); }

            public void record(int bpm, int bars) {
                if (checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                        != PackageManager.PERMISSION_GRANTED) {
                    requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, 1);
                } else {
                    engine.record(bpm, bars);
                }
            }
        });
        view.setFitsSystemWindows(true);
        setContentView(view);
    }

    @Override
    protected void onStop() {
        engine.stop();
        view.invalidate();
        super.onStop();
    }
}
