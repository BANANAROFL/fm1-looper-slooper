# FM1 Looper: connection test

## On the FM-1 (SLOOP 2.5 or later, for 48 kHz USB audio)
- GLO > SYSTEM > SYNC = USB
- Hold HOME > AUDIO > USB AUDIO = FULL
- Make a simple pattern first, or play live while it records

## Run it
1. Unzip, then open the FM1Looper folder in Android Studio and let it sync.
2. Turn on Developer options and USB debugging on the phone (Android 10 or later).
3. The FM-1 uses the phone's USB port, so either use Wireless debugging,
   or install over a cable first, then unplug and connect the FM-1.
4. Run. Plug in the FM-1, tap Connect, then the red record button.

## What should happen
The FM-1 starts, one bar of count-in, 4 bars recorded, then the loop plays on the
phone speaker while the FM-1 keeps playing. Drag the TIMING knob until they line up.
Stop stops both.

## Report back
- What the two lines after Connect say
- Whether the FM-1 started by itself
- The level shown after recording
- The timing value that lined up, and whether it stayed lined up for 5 minutes
