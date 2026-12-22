package com.example.fm1looper;

import android.annotation.SuppressLint;
import android.content.Context;
import android.media.*;
import android.media.midi.*;
import android.os.Handler;
import android.os.Looper;
import java.io.IOException;

/** MIDI clock, USB recording and loop playback. System.nanoTime() is the master clock. */
final class Engine {
    interface Listener { void status(String text); }

    static final int RATE = 48000;
    static final int IDLE = 0, COUNT_IN = 1, RECORDING = 2, PLAYING = 3;
    private volatile int state = IDLE;
    private volatile float level = 1f;
    private volatile float[] peaks;
    private volatile long anchorNs, loopNs;
    private int beats = 16, loopBpm;

    private final AudioManager audio;
    private final MidiManager midi;
    private final Listener listener;
    private final Handler main = new Handler(Looper.getMainLooper());

    private MidiDevice device;
    private MidiInputPort port;
    private String midiName = "none";

    private volatile boolean running;
    private volatile short[] loop;
    private volatile int shiftMs;
    private Thread clockThread, recordThread, playThread;
    private long startNs;   // time of the first MIDI clock
    private int bpm;

    Engine(Context context, Listener listener) {
        audio = (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
        midi = (MidiManager) context.getSystemService(Context.MIDI_SERVICE);
        this.listener = listener;
    }

    void setShiftMs(int ms) { shiftMs = ms; }
    void setLevel(float v) { level = v; }
    int state() { return state; }
    boolean hasLoop() { return loop != null; }
    int loopBpm() { return loopBpm; }
    /** Loudest sample in each slice of the loop, 0 to 1, for drawing. */
    float[] peaks() { return peaks; }

    /** 0 to 1 through the loop, or through the take being recorded. */
    float progress() {
        long len = loopNs;
        if ((state != PLAYING && state != RECORDING) || len <= 0) return 0;
        return Math.floorMod(System.nanoTime() - anchorNs, len) / (float) len;
    }

    void clear() {
        stop();
        loop = null;
        peaks = null;
        say("Loop cleared");
    }

    /** Start the FM-1 again from the top, with the loop in the same place as when recorded. */
    void replay() {
        stop();
        if (loop == null) { say("No loop yet. Press record."); return; }
        if (port == null) { say("Connect the FM-1 first."); return; }
        bpm = loopBpm;
        startNs = System.nanoTime() + LoopMath.NS / 2;
        anchorNs = startNs + 4 * LoopMath.beatNs(bpm);
        running = true;
        state = PLAYING;
        clockThread = new Thread(this::clock, "clock");
        playThread = new Thread(() -> play(anchorNs, loopNs), "play");
        clockThread.start();
        playThread.start();
        say("Playing");
    }

    private void say(String text) { main.post(() -> listener.status(text)); }

    private AudioDeviceInfo usbInput() {
        for (AudioDeviceInfo d : audio.getDevices(AudioManager.GET_DEVICES_INPUTS)) {
            if (d.getType() == AudioDeviceInfo.TYPE_USB_DEVICE
                    || d.getType() == AudioDeviceInfo.TYPE_USB_HEADSET) return d;
        }
        return null;
    }

    private AudioDeviceInfo speaker() {
        for (AudioDeviceInfo d : audio.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            if (d.getType() == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER) return d;
        }
        return null;
    }

    void connect() {
        AudioDeviceInfo in = usbInput();
        String audioText = in == null ? "not found" : String.valueOf(in.getProductName());
        MidiDeviceInfo pick = null;
        for (MidiDeviceInfo info : midi.getDevices()) {
            if (info.getType() == MidiDeviceInfo.TYPE_USB && info.getInputPortCount() > 0) {
                pick = info;
                break;
            }
        }
        closeMidi();
        if (pick == null) {
            say("USB audio: " + audioText + "\nMIDI: not found");
            return;
        }
        String name = pick.getProperties().getString(MidiDeviceInfo.PROPERTY_NAME);
        midi.openDevice(pick, opened -> {
            if (opened != null) {
                device = opened;
                port = opened.openInputPort(0);   // "input" = into the FM-1
                if (port != null) midiName = name;
            }
            say("USB audio: " + audioText + "\nMIDI: " + midiName);
        }, main);
    }

    private void send(int status, long timeNs) {
        MidiInputPort p = port;
        if (p == null) return;
        try {
            p.send(new byte[] {(byte) status}, 0, 1, timeNs);
        } catch (IOException e) {
            say("MIDI send failed. Reconnect the FM-1.");
        }
    }

    @SuppressLint("MissingPermission")
    void record(int tempo, int bars) {
        stop();
        AudioDeviceInfo in = usbInput();
        if (in == null || port == null) {
            say("Connect the FM-1 first (audio and MIDI are both needed).");
            return;
        }
        bpm = tempo;
        beats = bars * 4;
        AudioFormat format = new AudioFormat.Builder()
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(RATE)
                .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
                .build();
        AudioRecord rec = new AudioRecord.Builder()
                .setAudioSource(MediaRecorder.AudioSource.UNPROCESSED)
                .setAudioFormat(format)
                .setBufferSizeInBytes(RATE)   // 250 ms
                .build();
        if (rec.getState() != AudioRecord.STATE_INITIALIZED || !rec.setPreferredDevice(in)) {
            rec.release();
            say("Could not open the FM-1's audio.");
            return;
        }
        running = true;
        rec.startRecording();
        // Half a second for the stream to settle, then Start.
        startNs = System.nanoTime() + LoopMath.NS / 2;
        clockThread = new Thread(this::clock, "clock");
        anchorNs = startNs + 4 * LoopMath.beatNs(bpm);
        loopNs = beats * LoopMath.beatNs(bpm);
        loop = null;
        peaks = null;
        state = COUNT_IN;
        recordThread = new Thread(() -> capture(rec), "record");
        clockThread.start();
        recordThread.start();
    }

    private void clock() {
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);
        send(0xFA, startNs - 1_000_000);   // Start
        long tick = 0;
        while (running) {
            long horizon = System.nanoTime() + 30_000_000;   // schedule 30 ms ahead
            for (long t; (t = LoopMath.tickNs(startNs, tick, bpm)) < horizon; tick++) {
                send(0xF8, t);
            }
            try { Thread.sleep(10); } catch (InterruptedException e) { return; }
        }
    }

    private void capture(AudioRecord rec) {
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);
        long beat = LoopMath.beatNs(bpm);
        long from = startNs + 4 * beat;            // one bar count-in
        long to = from + beats * beat;
        int capacity = (int) ((to - startNs + 2 * LoopMath.NS) * RATE / LoopMath.NS);
        short[] all = new short[capacity * 2];
        short[] block = new short[960];
        AudioTimestamp ts = new AudioTimestamp();
        int frames = 0, lastBeat = -100;
        long first = -1, last = -1;
        try {
            while (running) {
                int n = rec.read(block, 0, block.length);
                if (n <= 0) { say("Recording failed (" + n + ")."); running = false; break; }
                int room = Math.min(n, all.length - frames * 2);
                System.arraycopy(block, 0, all, frames * 2, room);
                frames += room / 2;

                int b = (int) Math.floorDiv(System.nanoTime() - startNs, beat);
                if (b != lastBeat && b >= 0) {
                    lastBeat = b;
                    if (b < 4) say("Count-in " + (b + 1));
                    else if (b < 4 + beats) { state = RECORDING; say("Recording bar " + ((b - 4) / 4 + 1)
                            + " beat " + (b % 4 + 1)); }
                }
                if (rec.getTimestamp(ts, AudioTimestamp.TIMEBASE_MONOTONIC)
                        == AudioRecord.SUCCESS) {
                    first = LoopMath.frameAt(from, ts.framePosition, ts.nanoTime, RATE);
                    last = LoopMath.frameAt(to, ts.framePosition, ts.nanoTime, RATE);
                    if (frames >= last) break;
                }
                if (room < n) break;
            }
            AudioDeviceInfo routed = rec.getRoutedDevice();
            boolean fromUsb = routed != null && (routed.getType() == AudioDeviceInfo.TYPE_USB_DEVICE
                    || routed.getType() == AudioDeviceInfo.TYPE_USB_HEADSET);
            if (!running) return;
            if (!fromUsb) { say("Android recorded from the wrong input, not the FM-1."); running = false; return; }
            if (first < 0 || last <= first || last > frames) {
                say("Could not time the recording. Try again."); running = false; return;
            }
            short[] take = java.util.Arrays.copyOfRange(all, (int) first * 2, (int) last * 2);
            int peak = 0;
            for (short s : take) peak = Math.max(peak, Math.abs((int) s));
            LoopMath.fadeEdges(take, RATE / 300);
            float[] shape = new float[160];
            for (int i = 0; i < take.length; i++) {
                int slot = (int) ((long) i * shape.length / take.length);
                shape[slot] = Math.max(shape[slot], Math.abs(take[i]) / 32768f);
            }
            peaks = shape;
            loopBpm = bpm;
            loop = take;
            state = PLAYING;
            say("Looping. Level " + (peak * 100 / 32768) + "%"
                    + (peak < 300 ? " (silent: check USB AUDIO and the FM-1)" : ""));
            playThread = new Thread(() -> play(from, beats * beat), "play");
            playThread.start();
        } finally {
            rec.stop();
            rec.release();
            if (state != PLAYING) state = IDLE;
        }
    }

    private void play(long anchorNs, long loopNs) {
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);
        short[] data = loop;
        int loopFrames = data.length / 2;
        AudioTrack track = new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build())
                .setAudioFormat(new AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(RATE)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                        .build())
                .setBufferSizeInBytes(RATE / 10 * 4)   // 100 ms
                .build();
        AudioDeviceInfo out = speaker();
        if (out != null) track.setPreferredDevice(out);
        track.play();

        short[] block = new short[960];   // 10 ms
        AudioTimestamp ts = new AudioTimestamp();
        long written = 0;
        double pos = 0;
        boolean synced = false;
        while (running) {
            double error = 0;
            if (track.getTimestamp(ts)) {
                long heardNs = ts.nanoTime
                        + (written - ts.framePosition) * LoopMath.NS / RATE;
                double target = LoopMath.target(heardNs + shiftMs * 1_000_000L,
                        anchorNs, loopNs, loopFrames);
                error = LoopMath.error(target, pos, loopFrames);
                if (!synced) { pos = target; error = 0; synced = true; }
            }
            pos = LoopMath.render(data, block, pos, error);
            track.setVolume(level);
            // Silent until the output can tell us its timing.
            if (!synced || System.nanoTime() < startNs) java.util.Arrays.fill(block, (short) 0);
            int n = track.write(block, 0, block.length);
            if (n < 0) break;
            written += n / 2;
        }
        track.pause();
        track.flush();
        track.release();
    }

    void stop() {
        // Stop is always sent, so it also works after a failed take.
        running = false;
        state = IDLE;
        for (Thread t : new Thread[] {clockThread, recordThread, playThread}) {
            if (t == null) continue;
            try { t.join(1000); } catch (InterruptedException ignored) { }
        }
        clockThread = recordThread = playThread = null;
        // After any clocks already scheduled.
        send(0xFC, System.nanoTime() + 40_000_000);
    }

    private void closeMidi() {
        try {
            if (port != null) port.close();
            if (device != null) device.close();
        } catch (IOException ignored) { }
        port = null;
        device = null;
        midiName = "none";
    }
}
