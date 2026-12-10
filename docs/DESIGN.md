# Linez design notes

Linez 1.1.0 is Expiriment Lines 1.0.0 renamed (same uid `GRxD`, same parameter ids and order, same Knob FX
mapping), hardened against the crash the user saw on an MPC Key 61, given a new skin modelled on the 1970s line
simulator and on AudioThing's Lines, and given a BENT page. With Bend down it is the 1.0.0 sound, bit for bit.

## Files

* `src/Linez.cpp`: parameters, programs, the per-sample signal path, the threading rules (top-of-file comment).
* `src/linez_dsp.h`: filters (TPT SVF, one-poles, DC block), the 90-degree Hilbert pair, the 2x half-band
  oversampler, the codec, the limiter, the O(1)-reset delay line.
* `src/linez_bend.h`: the BENT bends (crosstalk, wet cable, ring, dial, coil, clatter, exchange type).
* `tests/dsp_test.cpp`: offline DSP checks, crash-hardening checks, Bend Off bit-identity, program levels, CPU.
* `tests/plugin_e2e.cpp`: the built library through VST2, plus the threaded stress test.
* `tools/make_skin.py`: the whole skin from code (one layout table drives TUI.json, Q-Links.json and the previews).
* `tools/bent_board.py` (house master copy, unmodified) and `tools/bent_spec.py` (this plugin's board).
* `tools/check_sanitizers.py`: dsp_test and plugin_e2e under ASan + UBSan, then plugin_e2e under TSan.

## Signal path (per channel, per sample; control rate every 32 frames)

```
in -> Input -> (+ feedback) -> Hits -> (+ pulses) -> LINE FILTERS -> JITTER / SHIFT (+ Leakage)
   -> 2nd / 3rd DIST (+ diode drift, optional 2x OS) -> line amp -> DC block -> + NOISE + HUM -> CODEC --+-> wet
                     ^                                                                                  |
                     +-- x Feedback <- Loop Delay <- FB LP <-----------------------------------------------+
dry / wet Mix -> Output -> Limiter -> out        Trip LFO: jitter rate, shift, 2nd, 3rd, feedback, noise
```

* **Line filters.** A voice line 300-3400 Hz, B narrow 600-2400, C wide 150-7000, D loaded cable 70-1300,
  Out = bypass. 18 dB/oct edges (SVF + one-pole); Width scales the band around its centre; HP Q / LP Q shape the edges.
* **Phase jitter and frequency shift** both act on the analytic signal from a polyphase IIR Hilbert pair (Olli
  Niemitalo's coefficients): jitter is a phase rotation by a sine at Jitter Hz, the shift a running rotation.
  Leakage mixes the unshifted signal back (barber-pole phasing at low shifts).
* **2nd / 3rd harmonic distortion**: an asymmetric and a symmetric rational shaper with level-matched amounts;
  3rd Pol flips the cubic term; Diode Drift wanders the 2nd harmonic's bias like a warming diode; Oversample 2x
  runs the shapers inside a half-band polyphase up/down pair (design after Laurent de Soras' HIIR, re-implemented).
* **Noise**: C-message-like band-limited noise; Noise Env gates it with an envelope of the input.
* **Pulse sequencer**: 8 steps, length 1-8, Free Hz or a note division locked to the MPC transport.
* **Trip**: one LFO (sine, triangle, saw up / down, square, S&H, drift; Free Hz or a division) with bipolar depths.
* **Hits**: Phase Hit (inverts the line input), Amp Hit (+9 dB), Drop Out (-34 dB), all latching (an MPC effect gets
  no MIDI and the touch UI has no momentary buttons); Auto Hits fires random ones.
* **Loop Delay**: a delay inside the feedback loop, 0-1000 ms or a division (up to 2.5 s), gliding like tape.
* **Codec**: 8 kHz mu-law, 6-bit 6 kHz or 4-bit 4 kHz, inside the loop. **Hum**: 50 / 60 Hz with buzz harmonics.
* **Limiter**: after Output, so nothing passes 0 dBFS while it is on.
* No per-sample transcendental functions: table sines, polynomial / rational shapers, rational tanh; `exp` only at
  control rate.

## Crash hardening (1.1.0)

**What the user saw.** Expiriment Lines 1.0.0 "keeps crashing" on an MPC Key 61 (32-bit ARM, MPC OS 3.10.1.12).
No device log exists. 1.0.0 passes host_sim (block 32 / 128 / 512, 30 s, several seeds, 48 kHz).

**What 1.0.0 did wrong (read in its source).**
1. `prepare()` called `DelayLine::allocate()` (`std::vector::assign`) for the two 2.5 s feedback-loop buffers, so a
   prepare frees and reallocates memory that `process()` may be reading or writing.
2. `prepare()` and `reset()` rewrote filter, LFO, codec, smoothing and loop state. The MPC calls them on its UI thread
   while `process()` may be running (SDK `docs/host-contract.md`), and the SDK framework also runs a lazy `prepare()`
   on the audio thread after `effSetSampleRate` / `effSetBlockSize`, so two threads could be inside `prepare()` at once.
3. `tailSamples` was 0 ("unknown"), although the feedback loop rings for seconds.
4. A non-finite value healed by clearing the whole loop memory on the audio thread.

**Proven on this Mac (not on the MPC).** `tests/plugin_e2e.cpp --stress-only` runs audio on one thread while a second
thread suspends / resumes, changes sample rate and block size, writes parameters, switches programs, asks for value
text and saves / loads chunks. Built from the unchanged 1.0.0 source in a scratch folder:
* plain `-O2` build: crashed in 5 of 5 five-second runs (SIGSEGV 4 times, SIGABRT once);
* ASan build: `heap-use-after-free` in `el::DelayLine::reset()` (audio thread, framework's deferred reset) on memory
  freed by `std::vector::assign` in `el::DelayLine::allocate()` called from `ExpirimentLines::prepare()` via
  `mpc::Plugin::internalResume()` on the other thread; one run ended in a `double-free` (two threads in `prepare()`);
* without the sample-rate / block-size changes the same stress run does not crash 1.0.0 (3 plain + 1 ASan runs), but
  TSan reports 151 data races in 1.0.0's own code (UI-thread `reset()` against `process()`).

So 1.0.0 has a real memory-safety bug whenever the host re-prepares (new sample rate or block size, then resume)
while audio runs. **Hypothesis, not proven:** that this is what crashes the Key 61. The MPC re-prepares with different
block sizes (host_sim imitates that), but whether it does so while the audio thread is running, and how often, is
not documented, and no device log exists. The tail of 0 is a second, weaker hypothesis: a host that treats 0 as "no
tail" may suspend / resume far more often, which is exactly when the race fires. The three GreasyCratez plugins with
crash reports all had a 0 / 1 tail; the two without reports had real tails.

**What 1.1.0 changes.**
1. `prepare()` and `reset()` only leave a note: `pendingSr_` (`std::atomic<float>`) and `resetPending_`
   (`std::atomic<bool>`), both asserted lock-free at compile time for every target. `process()` applies them at the start of its
   next block on the audio thread. Nothing else touches DSP state from outside `process()`; state load stays deferred
   by the framework.
2. Every buffer is allocated once, in the constructor, for 96 kHz (loop 2.5 s x 2 channels, crosstalk memory 1 s).
   A higher rate still runs: the loop delay is clamped to what fits.
3. `reset()` is O(1): the delay line forgets its contents (`filled_ = 0`: unread history reads as silence) instead of
   clearing 2 x 960 000 bytes.
4. A finite tail: 4 s at 44.1 kHz (176 400 samples).
5. Self-heal: nothing non-finite or absurd (|x| >= 64) is ever written into the loop; any non-finite output sample is
   replaced by 0; if a filter, phase or LFO state went non-finite, the block ends with the O(1) reset.
6. No threads, no host calls (no `audioMasterAutomate`, no MIDI out), no I/O, no allocation in `process()`.

**Checked here.** `tests/dsp_test.cpp` (deferred prepare / reset from another thread, 96 kHz with 1 s loop and 120 %
feedback, NaN / Inf input self-heal, tail) and `tests/plugin_e2e.cpp` against the built library: identity, Bend Off
inert, all 13 programs, sample rates 8 k to 192 k, blocks 1 to 4096, rate changes without suspend, extreme and random
settings, NaN / Inf / 1e30 input, chunk round trip, and the threaded stress test (1.1.0 passes it with any build).
`tools/check_sanitizers.py`: dsp_test and plugin_e2e clean under ASan + UBSan; under TSan no race in plugin code.

**Known races inside the SDK framework (not fixed here; shared by every SDK plugin).** TSan reports, all in
`framework/mpc_plugin.h`: `prepared_`, `sampleRate_` and `blockSize_` written by `internalSetSampleRate`,
`internalSetBlockSize` and `internalResume` on the host's thread while `internalProcess` reads them (and writes
`prepared_` / `blockSize_` itself), and `numMidiIn_` reset by `internalResume` while `internalProcess` uses it. With
1.1.0's flag-only `prepare()` these are benign for Linez (a stale sample rate is corrected on the next block; an
effect gets no MIDI), but the SDK should make them atomics.

**Not verified on hardware.** Nothing here has run on an MPC. The fix removes the one memory-safety bug the desktop
stress test finds; whether it was the Key 61 crash is unknown until the user runs 1.1.0 there.

## BENT (1.1.0, REV GC-29)

Parameters 60-67 are appended (saved projects keep their order). While **Bend** is down none of the bend code runs:
`tests/dsp_test.cpp` checks that moving every bend knob changes nothing (programs 0-7, blocks 32 / 128 / 512, 0 of 24
renders differ), plugin_e2e checks the same through the built library, and a scratch render of all 8 programs x 4
block sizes x 4 s with random automation was byte-identical to Expiriment Lines 1.0.0. The bends have their own
random generator, so stock randomness never moves.

| Bend | What it does |
|---|---|
| Crosstalk | another conversation from the next pair: the input from a moment ago, voice-band, coming and going like a call. Step: plain crosstalk; Xbar / Digi: carrier crosstalk, speech-inverted around 3.3 kHz and drifting ("monkey chatter") |
| Wet Cable | water in the cable: the highs drown (down to about 1 kHz), the pair crackles and fries, the line sags |
| Ring | ringing voltage in the exchange's cadence: a 20 / 25 Hz trapezoid (buzz once the line filters strip it); past 35 % the bell gongs join; high settings speed the cadence into a stutter |
| Dial | someone dialling: rotary pulses break the line (10 pps Step, 20 pps Xbar) with contact clicks and bell tinkle; Digi dials touch tones |
| Coil | saturating loading coils: a resonant bump at the line's top edge and grit from the cores |
| Clatter | the exchange itself: Step = selector ratchets and battery buzz; Xbar = relay pairs and a distant dial tone; Digi = frame slips (the line freezes for a few ms) and hiss bursts |
| Exchange | Step / Xbar / Digi: the era of the network (changes Ring, Dial, Crosstalk and Clatter) |
| Bend | master: down = the stock plugin, bit for bit |

The board (orange solder mask, parrot on a telephone wire) is drawn by the house `bent_board.py`, unmodified;
`bent_spec.py` registers the "mustard" mask and the parrot mascot at import time. Both could be folded into the
master `bent_board.py` later.

## The skin

**Research (2026-12-05).** AudioThing's Lines page and manual, and their photo of the hardware it models, a 1970s
line simulator test set built in Jamaica, New York ("a yellow thing", "golden disco look"):
<https://www.audiothing.net/effects/lines/>, <https://www.audiothing.net/docs/AudioThing_Lines.pdf>,
<https://synthanatomy.com/2023/10/audiothing-x-hainbach-lines-first-look-new-multi-fx-plugin-turns-feedback-in-singing-birds.html>.
What the photos show and the skin takes (no names or logos): a mustard-yellow lacquered panel with black print and
thin black section outlines with the title printed inside the top edge; black knurled knobs with spun-aluminium caps;
chrome bat-handle toggles labelled ON / OFF above and below; hex push buttons for PHASE HIT / AMP HIT / DROP OUT; a
cream VU meter marked CAL with a black lower housing and a zero screw ("INPUT CAL"); a drum counter for the shift in
Hz; a black LINE SELECTOR plate with A / B / C / D / OUT legends round a rotary; red binding posts; a red POWER jewel.
Lines puts its Trip modulation on a dark strip; so does the TRIP page here.

**Decisions.**
* No native MenuOverlay (blank on the MPC). Line is a rotary on the selector plate with five tappable legends (the lit
  one is the current line); every other choice (Loop Div, Pulse Div, Trip Wave, Trip Div, Codec) is a knob with a
  value readout; Trip Wave also lights its waveform in the amber window.
* The VU meter's needle follows **Input** (-24..+24 dB, CAL = 0 dB): a skin cannot show live audio levels, and a
  calibration meter that shows the input trim is honest about that.
* Every Q-Link row is one black frame, and that frame is the Q-Link rectangle (so the MPC's orange bank frame lands
  exactly on it). Switches that are not on a Q-Link sit in a bay on the right, outside every rectangle, and are
  touch buttons. Rows of the same width share edges.
* Pages: LINE (the controls touched most: Feedback, LP, Delay, Div on the top row), SHIFT, PULSE, TRIP, BENT; five
  function keys.
* Fonts: Barlow Semi Condensed and Sedgwick Ave (both OFL, `tools/fonts/`). The MPC draws its live value text in its
  own font, so the previews are close, not exact.
* Translucent drawing goes through a mask (Pillow's ImageDraw overwrites RGBA pixels instead of blending, which left
  holes in highlights and turned soft shadows opaque).
