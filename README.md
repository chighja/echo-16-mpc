# ECHO-16

A 15-model delay for Akai MPC (standalone, VST2), by BIG1990. An original design (own name and artwork).

## Models
Tube, Tape, Multi-Head, Sweep, Analog, Analog Mod, Lo-Res, Digital, Digital Mod, Dual, Ping Pong, Pitch, Reverse, Ducked, Auto-Vol.

## Controls
**Model**, **Sync** (tap) with **Division**, **Time**, **Repeats**, **Tweak** and **Tweez** (two model-specific controls), **Mix**, **Output**. Reverse is a true reverse delay and a true crossfade: Mix at 100% removes the dry signal. 17 presets, Sync on by default.
The looper that used to be Model 16 is now its own plugin: [echo-loop-mpc](https://github.com/chighja/echo-loop-mpc).

## Install
Needs MPC OS 3.10.1 or later with External plugin support on (Preferences > Enhancements (Beta) > Enable Enhancements and External Plugin Support).
Unzip the hardware zip from `releases/` and copy the `BIG1990 - VST - ...` folder into a `VST2 Plugins` folder on a drive, or install it with the MPC Plugin SDK's `mpc_remote.py`. Then restart the MPC.
Effects also run on the MPC Sample as Knob FX (firmware 1.4.0 or later), through its microSD card.

Built with the MPC Plugin SDK. MIT license.
