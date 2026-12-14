# Linez

**GreasyCratez** · insert effect for Akai MPC standalone · version 1.1.3 · formerly **Expiriment Lines**

A telephone-line simulator that doubles as a feedback synthesizer. Line filters, phase jitter, frequency shift,
2nd / 3rd harmonic distortion, noise, a pulse sequencer, the Trip LFO and phase / amp / drop-out hits all sit inside a
feedback loop. Turn the feedback up and it plays on its own: liquid rhythms, throbbing bass and chirping "birds",
even with no input. The BENT page adds phone-line and exchange faults: crosstalk, a wet cable, ringing voltage,
dialling, saturating loading coils and exchange clatter.

It is modelled on AudioThing's *Lines*, which is itself modelled on a 1970s telephone line simulator test set; the
skin is modelled on both and drawn as a rack unit (mustard faceplate between rack ears, black knurled knobs, the
line selector plate, a switchboard LINE PATCH jackfield). This is an
independent project, not affiliated with or endorsed by AudioThing or Hainbach, and it uses none of their code,
artwork or presets.

![The LINE page](docs/screenshots/linez.png)

## Install

1. The MPC must run **MPC OS 3.10.1 or later**.
2. On the MPC: **Preferences → Enhancements (Beta)**, turn on **Enable Enhancements** and **External Plugin Support**.
3. **Remove the old `GreasyCratez - VST - Expiriment Lines` folder** from the `VST2 Plugins` folder on your MPC drive.
   Linez keeps its identity (uid `GRxD`, the same parameters in the same order), so projects that used Expiriment
   Lines open with Linez, but the MPC must not see both folders at once.
4. Copy `GreasyCratez - VST - Linez` into the `VST2 Plugins` folder at the top level of the drive (the zip from
   `dist/` holds that folder plus `INSTALL.txt`).
5. On a track: **External Plugins → Linez**. The function keys switch pages; touching a control banks the Q-Links to
   its row.

The folder holds both builds, `VST/linez-arm32.so` (32-bit MPCs: X, X SE, Live, Live II, One, One+, Key 61,
Key 37, Force) and `VST/linez-arm64.so` (64-bit: Live III, XL and the MPC Sample); each MPC loads the one it needs
(per the SDK's `docs/supported-devices.md`).

**MPC Sample (Knob FX).** Linez also runs on the MPC Sample as a Knob FX: firmware **v1.4.0 or later**, then
**MIDI Config → Dev Enhancements (Beta) → Custom Plug-In Support**. Install through the MPC Sample's microSD card in
**SD Card Access** mode (copy the plugin folder into `VST2 Plugins` on the card; remove the old Expiriment Lines folder
there too). The knobs are **Feedback · Shift Hz · Line**, and with SHIFT held **Jitter · 2nd Dist · Mix**. Everything
else stays at program 0 ("Telephone"). The MPC Sample shows no skin.

Third-party plugins run unprotected inside the MPC. Save your project before experimenting.

## Pages

Every Q-Link row is one framed set of four; switches outside the frames are touch buttons.

| Page | Q-Link rows | Touch controls |
|---|---|---|
| **LINE** | Feedback · FB LP · Loop Delay · Loop Div / Line · Width · HP Q · LP Q / Input · Mix · Output · Limiter | the five Line legends (A B C D OUT); the LINE PATCH jackfield: its red cord runs from IN to the chosen line's jack and lights that line's lamp, and tapping a line jack picks that line (1.1.1; it replaced the VU meter) |
| **SHIFT** | Jitter Deg · Jitter Hz · Shift Hz · Leakage / 2nd Dist · 3rd Dist · Noise · Hum / Stereo · Codec · Diode Drift · Oversample | Jitter, Shift, Shift Dir, 2nd On, 3rd On, 3rd Pol, Noise Env, Hum Freq |
| **PULSE** | Pulse Rate · Pulse Div · Pulse Len · Pulse Vol | Pulses, Pulse Trig, Steps 1-8 (lamps show the length) |
| **TRIP** | Trip Speed · Trip Div · Trip Wave · Trip / Mod Jitter · Mod Shift · Mod 2nd · Mod 3rd / Mod FB · Mod Noise · Auto Hits | Phase Hit, Amp Hit, Drop Out (the window shows the wave) |
| **BENT** | Crosstalk · Wet Cable · Ring · Dial / Coil · Clatter · Exchange · Bend | |

Program-mode Q-Links: Feedback, FB LP, Shift Hz, Jitter Deg / Input, Mix, Output, Line / 2nd Dist, 3rd Dist, Noise,
Loop Delay / Trip Speed, Mod FB, Leakage, Hum. Pulse Rate works when Pulse Trig is Free, Pulse Div when it is Sync;
Trip Speed and Loop Delay work when their division is Free. Renders of every page: `docs/skin-preview/`.

## Parameters

Indices are permanent (saved projects and the MPC Sample knobs use them).

| # | Name | Range (default) |
|---|---|---|
| 0-3 | Output, Input, Mix, Limiter | -24..+12 dB (0), -24..+24 dB (0), 0-100 % (100), Off/On (On) |
| 4-7 | Line, Width, HP Q, LP Q | A/B/C/D/Out (A), 0-100 % (50), 0.5-10 (0.71), 0.5-10 (0.71) |
| 8-9 | Feedback, FB LP | 0-150 % (0), 100 Hz-20 kHz (6 kHz) |
| 10-11 | Noise, Noise Env | 0-100 % (0), Off/On (Off) |
| 12-14 | Jitter, Jitter Deg, Jitter Hz | Off/On (On), 0-180° (0), 0.1-300 Hz (6) |
| 15-18 | Shift, Shift Dir, Shift Hz, Leakage | Off/On (On), Down/Up (Up), 0-2000 Hz (0), 0-100 % (0) |
| 19-23 | 2nd On, 2nd Dist, 3rd On, 3rd Dist, 3rd Pol | On, 0-100 % (0), On, 0-100 % (0), -/+ (+) |
| 24-29 | Pulses, Pulse Trig, Pulse Rate, Pulse Div, Pulse Len, Pulse Vol | Off, Free/Sync (Free), 0.1-50 Hz (4), 1/64-2/1 (1/16), 1-8 (8), 0-100 % (50) |
| 30-37 | Step 1-8 | Off/On (1, 4, 7 on) |
| 38-41 | Trip, Trip Wave, Trip Div, Trip Speed | Off, Sine/Triangle/Saw Up/Saw Down/Square/S&H/Drift, Free or 1/64-2/1 (Free), 0.01-30 Hz (0.5) |
| 42-47 | Mod Jitter, Mod Shift, Mod 2nd, Mod 3rd, Mod FB, Mod Noise | -100..+100 % (0) |
| 48-50 | Phase Hit, Amp Hit, Drop Out | Off/On (latching) |
| 51-52 | Diode Drift, Oversample | Off/On (Off), Off/2x (Off) |
| 53-59 | Stereo, Loop Div, Loop Delay, Auto Hits, Codec, Hum, Hum Freq | 0-100 %, Free or 1/64-2/1, 0-1000 ms, 0-100 %, Off/uLaw/6bit/4bit, 0-100 %, 50/60 Hz (60) |
| **60** | **Crosstalk** (`b_xtalk`) | 0-100 % (0): another conversation bleeding in from the next pair |
| **61** | **Wet Cable** (`b_wet`) | 0-100 % (0): water in the cable, drowned highs, crackle and fry |
| **62** | **Ring** (`b_ring`) | 0-100 % (0): ringing voltage in the exchange's cadence, then the bell |
| **63** | **Dial** (`b_dial`) | 0-100 % (0): rotary-dial pulses breaking the line (Digi: touch tones) |
| **64** | **Coil** (`b_coil`) | 0-100 % (0): saturating loading coils, a resonant bump and grit |
| **65** | **Clatter** (`b_clatter`) | 0-100 % (0): the exchange's own noise (ratchets, relays or frame slips) |
| **66** | **Exchange** (`b_exchange`) | Step / Xbar / Digi (Step): the era of the network |
| **67** | **Bend** (`b_bend`) | Off/On (Off): master; Off = the stock plugin, bit for bit |

Parameters 60-67 are new in 1.1.0 (appended; projects saved with Expiriment Lines load with Bend off).

## Programs

0 Telephone · 1 Barber Phase · 2 Acid Parrots · 3 Liquid Rhythm · 4 Throb Bass · 5 Dub Line Echo · 6 Broken Modem ·
7 Dead Air Drone · 8 Bent: Party Line · 9 Bent: Flooded Duct · 10 Bent: Ringback Loop · 11 Bent: Rotary Riddim ·
12 Bent: Digital Ghosts

Levels land within about 4.5 dB of the input. Program 0 is a usable telephone line and silent on silence (it sets
every parameter that is not on a knob on the MPC Sample).

## What is verified, and what is not

Verified offline (`python tools/build_all.py`, `python tools/check_sanitizers.py`):
* SDK validator: 0 errors, 0 warnings. host_sim: PASS (20 passed, 0 warnings).
* DSP tests: shift direction, oversampler stopband, silence, clean bypass, parameter-0 nudge, in-place processing,
  random-patch fuzz, deferred prepare / reset, 96 kHz, NaN / Inf self-heal, Bend Off bit-identical, every bend audible.
* End-to-end test of the built library: identity, no host calls, no threads, every program, sample rates 8-192 kHz,
  blocks 1-4096, hostile input, state round trip, and a threaded stress test (audio thread against suspend / resume,
  rate and block-size changes, parameter writes, program switches and chunk save / load). Clean under ASan + UBSan and
  under TSan (the only TSan reports are known races inside the SDK framework).
* The same stress test crashes the 1.0.0 code (use-after-free in the feedback loop's buffer); 1.1.0 removes that bug.
  See `docs/DESIGN.md`, "Crash hardening (1.1.0)".

**On hardware:** 1.1.1 tested on an MPC Key 61 (MPC OS 3.10.1.12, 2026-12-10). The skin previews are renders; the MPC draws live values in its own font.

## CPU

On a desktop Apple CPU (quiet machine): host_sim 0.40-0.42 % of a 128-frame block on average (worst 0.7-1.2 %);
`tests/dsp_test.cpp` 0.38 % of one core for Telephone, 0.59 % with every feature and Oversample 2x on, 0.82 % with
every feature and every bend on (a busy machine measured up to 3x more). The SDK's rule of thumb is that the 32-bit
MPCs are 10-30x slower for scalar code like this: expect roughly 4-12 % of the Key 61 for a typical program, more
with Oversample 2x and the BENT page. No per-sample transcendental functions. **Not measured on hardware:** check the
MPC's CPU meter the first time.

## Building

```
python tools/build_all.py            # tests, native build, skin + previews, arm32 + arm64, e2e, host_sim, dist/ zip
python tools/build_all.py test       # DSP tests only
python tools/check_sanitizers.py     # macOS / Linux: ASan + UBSan and TSan
```

Run it with a Python that has Pillow (and numpy); the skin is drawn by `tools/make_skin.py` from
`build/params.json` into `skins/`, with renders in `docs/skin-preview/` and `docs/screenshots/linez.png`. The folder
lives in `<sdk>/plugins/Linez`, or set `MPC_SDK`. `ui.json` is a minimal fallback the SDK build uses only before the
skin exists. Design notes: `docs/DESIGN.md`.

## Changes

* **1.1.3** (2026-12-14): the Greasy.wtf mark replaces the old logo on the panel; refreshed screenshot. Sound and parameters unchanged.
* **1.1.2** (2026-12-12): picking a preset in the MPC's PRESET menu now moves the knobs on the screen to the preset's values. Before, the sound changed but the knobs kept showing the old settings. Sound and parameters unchanged.
* **1.1.1** first public release: rack-unit skin with the LINE PATCH jackfield, BENT page, MPC Sample Knob FX.

## Identity (do not change)

uid **GRxD** (kept from Expiriment Lines). Parameter ids and order and the MPC Sample knob mapping are permanent;
append new parameters at the end.

## Release

`python tools/release.py` checks `catalog/linez.json` and makes the OpenMPC release zips, SHA-256 sums and the catalog pull-request text in `release/linez/`; `tools/check_linux.sh` (Linux or WSL) adds the arm32 libc-import check and the sanitizer runs. The steps from version bump to catalog pull request are in [docs/RELEASING.md](docs/RELEASING.md).

## Contact

Found a bug? Open an issue here with the plugin version, your MPC model and MPC OS version.
Anything else: [support@greasy.wtf](mailto:support@greasy.wtf). New releases and announcements:
[Discord](https://greasy.wtf/discord). Made something with it? We love being tagged:
[X @GreasyCratez](https://x.com/GreasyCratez) · [Instagram @greasy.wtf](https://instagram.com/greasy.wtf),
or post it in #show-and-tell on [Discord](https://greasy.wtf/discord).
All GreasyCratez plugins: [greasy.wtf/cratez](https://greasy.wtf/cratez).

## Licence and credits

MIT, Copyright (c) 2026 GreasyCratez (`LICENSE`). The 90-degree phase-difference IIR coefficients are by Olli
Niemitalo (public domain); the half-band design follows Laurent de Soras' HIIR (WTFPL), re-implemented; the TPT
state-variable filter follows Andrew Simper's (Cytomic) papers. Framework: the inMusic MPC Plugin SDK (MIT). Fonts:
Barlow Semi Condensed and Sedgwick Ave (SIL Open Font License, `tools/fonts/`). Modelled on AudioThing's *Lines*
and the 1970s line simulator it imitates.
