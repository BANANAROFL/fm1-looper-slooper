package com.example.fm1looper;

import android.Manifest;
import android.app.Activity;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.view.WindowManager;
import android.widget.*;

public class MainActivity extends Activity {
    private Engine engine;
    private TextView status;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (24 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad * 2, pad, pad);
        root.setFitsSystemWindows(true);

        status = label(root, "Plug in the FM-1, then tap Connect.");
        status.setTextSize(22);
        status.setMinLines(3);
        engine = new Engine(this, status::setText);

        button(root, "Connect", () -> engine.connect());

        TextView tempo = label(root, "Tempo 90");
        SeekBar bpm = slider(root, 180, 50);   // 40 to 220
        bpm.setOnSeekBarChangeListener(on(v -> tempo.setText("Tempo " + (v + 40))));

        button(root, "Record 4 bars", () -> {
            if (checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                    != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, 1);
            } else {
                engine.record(bpm.getProgress() + 40);
            }
        });
        button(root, "Stop", () -> {
            engine.stop();
            status.setText("Stopped.");
        });

        TextView shift = label(root, "Loop timing: 0 ms");
        SeekBar timing = slider(root, 600, 200);   // -200 to +400
        timing.setOnSeekBarChangeListener(on(v -> {
            int ms = v - 200;
            engine.setShiftMs(ms);
            shift.setText("Loop timing: " + ms + " ms (raise it if the loop is late)");
        }));

        setContentView(root);
    }

    @Override
    protected void onStop() {
        engine.stop();
        super.onStop();
    }

    private TextView label(LinearLayout root, String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setPadding(0, 24, 0, 8);
        root.addView(t);
        return t;
    }

    private void button(LinearLayout root, String text, Runnable action) {
        Button b = new Button(this);
        b.setText(text);
        b.setOnClickListener(v -> action.run());
        root.addView(b);
    }

    private SeekBar slider(LinearLayout root, int max, int value) {
        SeekBar s = new SeekBar(this);
        s.setMax(max);
        s.setProgress(value);
        root.addView(s);
        return s;
    }

    private SeekBar.OnSeekBarChangeListener on(java.util.function.IntConsumer change) {
        return new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar s, int v, boolean fromUser) { change.accept(v); }
            public void onStartTrackingTouch(SeekBar s) { }
            public void onStopTrackingTouch(SeekBar s) { }
        };
    }
}
