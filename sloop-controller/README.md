# SLOOP with controller mode

[SLOOP](https://github.com/isod89/sloop-fm1) 2.8.5 (GPL-3.0) with one addition: the FM-1 can act as the
control surface of the [FM1 Sampler app](https://github.com/ferluht/fm1-sampler). Keys, buttons and knobs
go to the phone, and the app draws on the FM-1's screen. When the app is not running, SLOOP behaves as usual.

The controller code follows that project's `firmware/app/ctrl.c` (GPL-3.0). `controller-mode.patch`
applies to SLOOP commit `bac9c05`. GitHub Actions builds it (`.github/workflows/firmware.yml`); each
release carries the package, an installer page and the complete source.

**Not yet tried on a real FM-1.** It has passed computer tests only. Custom firmware is at your own risk.

## Install

1. Back up first with the [SLOOP editor](https://isod89.github.io/sloop-fm1/) (Backup).
2. On a computer, download `install-sloop-sampler.html` from the release and open it in Chrome or Edge.
3. Connect the FM-1 with a USB data cable, directly. Press **Install**, allow MIDI, wait for *Done*.
4. Unplug and replug the FM-1. ABOUT should show **SLOOP 2.8.5 CTL**.

## Use

1. Install `fm1sampler-v0.37.apk` from the [app's releases](https://github.com/ferluht/fm1-sampler/releases).
2. Connect the FM-1 to the phone by USB, open the app, allow the microphone.
3. The FM-1 shows SAMPLER and then the app's screen. Sound comes from the phone.

Closing the app or unplugging returns the FM-1 to SLOOP within a few seconds.

## Going back and rescue

- **To normal SLOOP:** install it with [SLOOP's own installer](https://isod89.github.io/sloop-fm1/).
- **The FM-1 does not start:** hold **OCT−** alone while switching it on (SLOOP USB RESCUE), then install again.
- **An install was cut off:** press Install again; it finishes.
- If neither works, recovery needs [FM-1-transporter](https://github.com/kurogedelic/FM-1-transporter).
