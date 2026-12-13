// Linez - an MPC insert effect plugin by GreasyCratez (formerly "Expiriment Lines", same uid GRxD)
//
// SPDX-License-Identifier: MIT
//
// A telephone / data-line impairment simulator turned feedback instrument,
// modelled on the feature set of a 1970s analog "line simulator" test unit:
// band-limiting line filters, phase jitter, frequency shift, 2nd/3rd harmonic
// non-linear distortion, random noise, intermittent pulses, phase/amplitude
// hits and drop-outs, all inside a patchable feedback loop. Fed back into
// itself it becomes a synthesizer: liquid rhythms, throbbing basses, chirps.
//
// SIGNAL FLOW (per channel, per sample)
//
//   in --> Input gain --(+)--> Hits (phase / amp / drop) --(+ pulses)--> LINE FILTERS
//                       ^                                                (HP+LP, A/B/C/D/Out,
//                       |                                                 Width, HP Q, LP Q)
//                       |                                                        |
//                       |                                                        v
//                       |                                        PHASE JITTER + FREQ SHIFT
//                       |                                        (analytic signal rotation,
//                       |                                         Leakage = unshifted bleed)
//                       |                                                        |
//                       |                                                        v
//                       |                                        NON-LINEAR DIST 2nd / 3rd
//                       |                                        (+ diode drift, optional 2x OS)
//                       |                                        line amp soft limit, DC block
//                       |                                                        |
//                       |                                          + NOISE (+env gate) + HUM
//                       |                                                        |
//                       |                                                      CODEC
//                       |                                                        |
//                       +-- x Feedback <-- Loop Delay <-- FB LP <---------- line out
//                                                                                |
//   dry ---------------------------------------------------------------- Mix ----+
//                                                                         |
//                                                            Output gain --> Limiter --> out
//
//   PULSE SEQUENCER: 8 steps, length 1-8, free rate or host-synced division;
//                    each active step fires a short pulse into the line.
//   TRIP:            an LFO (sine/tri/saws/square/S&H/drift, free or synced)
//                    with bipolar amounts to jitter freq, shift, 2nd, 3rd,
//                    feedback and noise.
//
// Added beyond the original feature set: Stereo spread, Loop Delay (free ms
// or synced division) inside the feedback loop, Auto Hits (random hits),
// Codec (mu-law 8 kHz / 6-bit / 4-bit digital line) and mains Hum.
//
//   BENT (1.1.0):    phone-line and exchange bends (linez_bend.h), appended
//                    as parameters 60-67. While Bend is down none of that
//                    code runs: the output is bit-identical to the stock
//                    plugin (tests/dsp_test.cpp proves it).
//
// THREADS (1.1.0 crash hardening, see docs/DESIGN.md):
//   * The MPC may call prepare() and reset() on its UI thread while process()
//     runs on the audio thread. Here they only leave a note (atomics); the
//     audio thread applies the new sample rate and the reset at the start of
//     its next block. Nothing else touches DSP state from outside process().
//   * Every buffer is allocated once, in the constructor, for 96 kHz. Nothing
//     is (re)allocated afterwards; reset() is O(1) (no buffer clears).
//   * No threads, no MIDI out, no I/O, no host calls (the exception: after a preset pick, gc_preset_report.h reports the new values).
//   * A finite tail (4 s) is reported instead of 0.
//   * Non-finite values never enter the feedback loop (guarded writes), never
//     reach the MPC (guarded outputs), and any non-finite filter state is
//     healed by an O(1) reset at the end of the block.
//
// Real-time rules: no allocation, locks, I/O or logging in process().
// Parameter 0 (Output) has no side effects, because the MPC nudges it on every
// prepare.

#include "mpc_plugin.h"
#include "gc_preset_report.h"   // the MPC's knobs follow a preset pick
#include "dsp/tempo.h"
#include "linez_dsp.h"
#include "linez_bend.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <utility>

namespace {

using lz::clampv;

// ---------------------------------------------------------------------------
// Parameter indices. ORDER IS PERMANENT once released (saved projects and the
// MPC Sample Knob FX mapping refer to these). Append new parameters at the end.
// ---------------------------------------------------------------------------
enum ParamIndex
{
    // Master
    kOutput = 0,     // dB, final output gain (parameter 0: harmless when nudged)
    kInput,          // dB, drive into the line
    kMix,            // %, dry / wet
    kLimiter,        // bool, output limiter emulation
    // Line selector
    kLine,           // A / B / C / D / Out: line filter configuration
    kWidth,          // %, bandwidth of the line filters (50 % = nominal)
    kHpQ,            // Q of the high-pass edge
    kLpQ,            // Q of the low-pass edge
    // Feedback
    kFeedback,       // %, amount of line output fed back to the input
    kFbLp,           // Hz, low-pass filter inside the feedback loop
    // Noise
    kNoise,          // %, random noise generator level
    kNoiseEnv,       // bool, noise only while input signal is present
    // Jitter
    kJitterOn,       // bool
    kJitterDeg,      // degrees of phase jitter
    kJitterHz,       // Hz, rate of the jitter
    // Frequency shift
    kShiftOn,        // bool
    kShiftDir,       // Down / Up
    kShiftHz,        // Hz of shift
    kLeakage,        // %, unshifted signal bleeding through
    // Non-linear distortion
    k2ndOn,          // bool
    k2nd,            // %, 2nd harmonic
    k3rdOn,          // bool
    k3rd,            // %, 3rd harmonic
    k3rdPol,         // - / +, phase of the 3rd harmonic saturation
    // Pulse sequencer
    kPulseOn,        // bool
    kPulseTrig,      // Free / Sync
    kPulseRate,      // Hz (Free)
    kPulseDiv,       // note division (Sync)
    kPulseLen,       // 1..8 steps
    kPulseVol,       // %, pulse level
    kStep1, kStep2, kStep3, kStep4, kStep5, kStep6, kStep7, kStep8,
    // Trip modulation
    kTripOn,         // bool
    kTripWave,       // waveform
    kTripDiv,        // Free or a note division
    kTripSpeed,      // Hz (Free)
    kModJitter,      // %, bipolar amounts
    kModShift,
    kMod2nd,
    kMod3rd,
    kModFb,
    kModNoise,
    // Momentary hits (latching on the MPC: effects receive no MIDI)
    kPhaseHit,       // invert the line input
    kAmpHit,         // +9 dB on the line input
    kDropOut,        // -34 dB on the line input
    // Original menu options
    kDiodeDrift,     // bool, temperature drift of the 2nd-harmonic diode
    kOversample,     // Off / 2x around the distortion stage
    // Additions
    kStereo,         // %, L/R spread of jitter, shift, trip and noise
    kLoopDiv,        // Free or a note division for the loop delay
    kLoopDelay,      // ms, delay inside the feedback loop (Free)
    kAutoHits,       // %, density of random phase/amp/drop hits
    kCodec,          // Off / uLaw / 6bit / 4bit digital line
    kHum,            // %, mains hum level
    kHumHz,          // 50 / 60 Hz
    // BENT page (1.1.0). Appended: saved projects keep their order. All inert while Bend is down.
    kBXtalk,         // %, crosstalk: another conversation bleeding in
    kBWet,           // %, wet cable: drowned highs, crackle, fry
    kBRing,          // %, ringing voltage (+ the bell) in the exchange's cadence
    kBDial,          // %, rotary-dial breaks and clicks (Digi: touch tones)
    kBCoil,          // %, saturating loading coils
    kBClatter,       // %, the exchange's own noise
    kBExchange,      // Step / Xbar / Digi
    kBBend,          // bool, master: down = the stock plugin, bit for bit
    kNumParams
};

constexpr int kMaxCh = 2;
constexpr int kSub = 32;                 // control-rate sub-block (frames)
constexpr int kNumSteps = 8;
constexpr float kMaxLoopSeconds = 2.5f;
constexpr float kMaxRate = 96000.0f;     // buffers are sized for this rate, once, in the constructor
constexpr int kTailSamples = 4 * 44100;  // 4 s at the MPC's 44.1 kHz: feedback rings out (self-oscillation aside)
static_assert(std::atomic<float>::is_always_lock_free, "the deferred-prepare flag must be lock-free on every MPC");
static_assert(std::atomic<bool>::is_always_lock_free, "the deferred-reset flag must be lock-free on every MPC");

// Nominal line filter edges (Hz) for lines A-D: low edge, high edge.
//   A: voice-grade telephone channel     B: narrow, worst-case line
//   C: wide programme / broadcast loop   D: long loaded cable, dark and boomy
const float kLineEdges[4][2] = { {300.0f, 3400.0f}, {600.0f, 2400.0f}, {150.0f, 7000.0f}, {70.0f, 1300.0f} };

// Trip / Loop division choice lists put "Free" in front of the SDK's table.
std::vector<std::string> freeAndDivisions()
{
    std::vector<std::string> v;
    v.push_back("Free");
    for (const std::string& s : mpc::dsp::divisionNames()) v.push_back(s);
    return v;
}

inline float dbToGain(float db) { return std::pow(10.0f, db * 0.05f); }

inline float wrapNear(float p)            // p in [-1, 2) -> [0, 1)
{
    if (p >= 1.0f) p -= 1.0f;
    else if (p < 0.0f) p += 1.0f;
    return p;
}

} // namespace

class Linez : public mpc::Plugin
{
public:
    Linez() : mpc::Plugin(makeInfo())
    {
        using mpc::floatParam; using mpc::logParam; using mpc::intParam; using mpc::boolParam; using mpc::choiceParam;
        // Master
        addParam(floatParam("output",     "Output",     -24.0f, 12.0f,   0.0f, "dB", 1));
        addParam(floatParam("input",      "Input",      -24.0f, 24.0f,   0.0f, "dB", 1));
        addParam(floatParam("mix",        "Mix",          0.0f, 100.0f, 100.0f, "%", 0));
        addParam(boolParam ("limiter",    "Limiter", true));
        // Line selector
        addParam(choiceParam("line",      "Line", {"A", "B", "C", "D", "Out"}, 0));
        addParam(floatParam("width",      "Width",        0.0f, 100.0f,  50.0f, "%", 0));
        addParam(logParam  ("hp_q",       "HP Q",         0.5f, 10.0f,   0.71f, "", 2));
        addParam(logParam  ("lp_q",       "LP Q",         0.5f, 10.0f,   0.71f, "", 2));
        // Feedback
        addParam(floatParam("feedback",   "Feedback",     0.0f, 150.0f,   0.0f, "%", 0));
        addParam(logParam  ("fb_lp",      "FB LP",      100.0f, 20000.0f, 6000.0f, "Hz", 0));
        // Noise
        addParam(floatParam("noise",      "Noise",        0.0f, 100.0f,   0.0f, "%", 0));
        addParam(boolParam ("noise_env",  "Noise Env", false));
        // Jitter
        addParam(boolParam ("jitter",     "Jitter", true));
        addParam(floatParam("jitter_deg", "Jitter Deg",   0.0f, 180.0f,   0.0f, "deg", 1));
        addParam(logParam  ("jitter_hz",  "Jitter Hz",    0.1f, 300.0f,   6.0f, "Hz", 2));
        // Frequency shift
        addParam(boolParam ("shift",      "Shift", true));
        addParam(choiceParam("shift_dir", "Shift Dir", {"Down", "Up"}, 1));
        addParam(floatParam("shift_hz",   "Shift Hz",     0.0f, 2000.0f,  0.0f, "Hz", 2, 0.3f));
        addParam(floatParam("leakage",    "Leakage",      0.0f, 100.0f,   0.0f, "%", 0));
        // Non-linear distortion
        addParam(boolParam ("dist2_on",   "2nd On", true));
        addParam(floatParam("dist2",      "2nd Dist",     0.0f, 100.0f,   0.0f, "%", 0));
        addParam(boolParam ("dist3_on",   "3rd On", true));
        addParam(floatParam("dist3",      "3rd Dist",     0.0f, 100.0f,   0.0f, "%", 0));
        addParam(choiceParam("dist3_pol", "3rd Pol", {"-", "+"}, 1));
        // Pulse sequencer
        addParam(boolParam ("pulses",     "Pulses", false));
        addParam(choiceParam("pulse_trig","Pulse Trig", {"Free", "Sync"}, 0));
        addParam(logParam  ("pulse_rate", "Pulse Rate",   0.1f, 50.0f,    4.0f, "Hz", 2));
        addParam(choiceParam("pulse_div", "Pulse Div", mpc::dsp::divisionNames(), mpc::dsp::kDivisionSixteenth));
        addParam(intParam  ("pulse_len",  "Pulse Len",    1, 8, 8));
        addParam(floatParam("pulse_vol",  "Pulse Vol",    0.0f, 100.0f,  50.0f, "%", 0));
        static const bool kDefaultSteps[kNumSteps] = {true, false, false, true, false, false, true, false};
        static const char* kStepIds[kNumSteps]   = {"step1", "step2", "step3", "step4", "step5", "step6", "step7", "step8"};
        static const char* kStepNames[kNumSteps] = {"Step 1", "Step 2", "Step 3", "Step 4", "Step 5", "Step 6", "Step 7", "Step 8"};
        for (int s = 0; s < kNumSteps; ++s) addParam(boolParam(kStepIds[s], kStepNames[s], kDefaultSteps[s]));
        // Trip
        addParam(boolParam ("trip",       "Trip", false));
        addParam(choiceParam("trip_wave", "Trip Wave", {"Sine", "Triangle", "Saw Up", "Saw Down", "Square", "S&H", "Drift"}, 0));
        addParam(choiceParam("trip_div",  "Trip Div", freeAndDivisions(), 0));
        addParam(logParam  ("trip_speed", "Trip Speed",   0.01f, 30.0f,   0.5f, "Hz", 2));
        addParam(floatParam("mod_jitter", "Mod Jitter", -100.0f, 100.0f,  0.0f, "%", 0));
        addParam(floatParam("mod_shift",  "Mod Shift",  -100.0f, 100.0f,  0.0f, "%", 0));
        addParam(floatParam("mod_2nd",    "Mod 2nd",    -100.0f, 100.0f,  0.0f, "%", 0));
        addParam(floatParam("mod_3rd",    "Mod 3rd",    -100.0f, 100.0f,  0.0f, "%", 0));
        addParam(floatParam("mod_fb",     "Mod FB",     -100.0f, 100.0f,  0.0f, "%", 0));
        addParam(floatParam("mod_noise",  "Mod Noise",  -100.0f, 100.0f,  0.0f, "%", 0));
        // Hits
        addParam(boolParam ("phase_hit",  "Phase Hit", false));
        addParam(boolParam ("amp_hit",    "Amp Hit", false));
        addParam(boolParam ("drop_out",   "Drop Out", false));
        // Original menu options
        addParam(boolParam ("diode_drift","Diode Drift", false));
        addParam(choiceParam("oversample","Oversample", {"Off", "2x"}, 0));
        // Additions
        addParam(floatParam("stereo",     "Stereo",       0.0f, 100.0f,   0.0f, "%", 0));
        addParam(choiceParam("loop_div",  "Loop Div", freeAndDivisions(), 0));
        addParam(floatParam("loop_delay", "Loop Delay",   0.0f, 1000.0f,  0.0f, "ms", 1, 0.4f));
        addParam(floatParam("auto_hits",  "Auto Hits",    0.0f, 100.0f,   0.0f, "%", 0));
        addParam(choiceParam("codec",     "Codec", {"Off", "uLaw", "6bit", "4bit"}, 0));
        addParam(floatParam("hum",        "Hum",          0.0f, 100.0f,   0.0f, "%", 0));
        addParam(choiceParam("hum_hz",    "Hum Freq", {"50 Hz", "60 Hz"}, 1));
        // BENT page (1.1.0)
        addParam(floatParam("b_xtalk",    "Crosstalk",    0.0f, 100.0f,   0.0f, "%", 0));
        addParam(floatParam("b_wet",      "Wet Cable",    0.0f, 100.0f,   0.0f, "%", 0));
        addParam(floatParam("b_ring",     "Ring",         0.0f, 100.0f,   0.0f, "%", 0));
        addParam(floatParam("b_dial",     "Dial",         0.0f, 100.0f,   0.0f, "%", 0));
        addParam(floatParam("b_coil",     "Coil",         0.0f, 100.0f,   0.0f, "%", 0));
        addParam(floatParam("b_clatter",  "Clatter",      0.0f, 100.0f,   0.0f, "%", 0));
        addParam(choiceParam("b_exchange","Exchange", {"Step", "Xbar", "Digi"}, 0));
        addParam(boolParam ("b_bend",     "Bend", false));

        addPresets();

        const lz::HalfbandDesign hb(0.08);
        for (int c = 0; c < kMaxCh; ++c) { up_[c].setCoefs(hb.c); down_[c].setCoefs(hb.c); }

        // The only allocations: the feedback loop (2.5 s) and the crosstalk memory (1 s), sized for 96 kHz.
        for (int c = 0; c < kMaxCh; ++c) loop_[c].allocate((int)(kMaxLoopSeconds * kMaxRate) + 8);
        bend_.allocate(kMaxRate);
        applySampleRate(44100.0f);
        audioReset();
    }

    // -----------------------------------------------------------------------
    // prepare() and reset() may arrive on the MPC's UI thread while process() runs (and the framework may also call
    // prepare() lazily from the audio thread). They only leave a note; process() does the work on the audio thread.
    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        const double sr = (sampleRate > 1000.0 && sampleRate < 1.0e6) ? sampleRate : 44100.0;
        pendingSr_.store((float)sr, std::memory_order_release);
        resetPending_.store(true, std::memory_order_release);
    }

    void reset() override { resetPending_.store(true, std::memory_order_release); }

    // Test hook: what the audio thread currently runs at.
    float runningSampleRate() const { return sr_; }

private:
    // Audio thread (or the constructor): sample-rate dependent coefficients only. No allocation: the buffers were
    // sized for kMaxRate in the constructor, and the loop delay is clamped to what fits.
    void applySampleRate(float sr)
    {
        sr_ = sr;
        invSr_ = 1.0f / sr_;
        for (int c = 0; c < kMaxCh; ++c)
        {
            dc_[c].setHz(8.0f, sr_);
            noiseHp_[c].setHz(300.0f, sr_);
            noiseLp_[c].setHz(3400.0f, sr_);
        }
        limiter_.prepare(sr_);
        smooth_ = 1.0f - std::exp(-1.0f / (0.015f * sr_));       // 15 ms parameter smoothing
        fastSmooth_ = 1.0f - std::exp(-1.0f / (0.0008f * sr_));  // hits
        delaySmooth_ = 1.0f - std::exp(-1.0f / (0.090f * sr_));  // loop delay glide (tape-like)
        envAtt_ = 1.0f - std::exp(-1.0f / (0.003f * sr_));
        envRel_ = 1.0f - std::exp(-1.0f / (0.150f * sr_));
        pulseDecay_ = std::exp(-1.0f / (0.0012f * sr_));
        maxLoopDelay_ = std::fmin(kMaxLoopSeconds * sr_ - 4.0f, (float)loop_[0].capacity() - 4.0f);
        bend_.setRate(sr_);
        codecMode_ = -1;                                         // re-derive the codec's rate on the next block
    }

    // Audio thread only. O(1): the delay lines forget their contents instead of being cleared.
    void audioReset()
    {
        for (int c = 0; c < kMaxCh; ++c)
        {
            hpSvf_[c].reset(); lpSvf_[c].reset(); hp1_[c].reset(); lp1_[c].reset();
            fbSvf_[c].reset(); hil_[c].reset(); up_[c].reset(); down_[c].reset();
            dc_[c].reset(); noiseHp_[c].reset(); noiseLp_[c].reset(); codec_[c].reset();
            loop_[c].reset();
            shiftPhase_[c] = 0.0f; shiftHzEff_[c] = 0.0f;
            trip_[c].phase = 0.0f; trip_[c].held = 0.0f; trip_[c].prev = 0.0f; trip_[c].next = 0.0f; trip_[c].value = 0.0f;
            drift_[c] = 0.0f; driftVel_[c] = 0.0f;
            a2_[c] = a3_[c] = fbg_[c] = noiseG_[c] = 0.0f;
        }
        trip_[0].rng.seed(0x1234567u); trip_[1].rng.seed(0x89ABCDEu);
        noiseRng_[0].seed(0xC0FFEEu); noiseRng_[1].seed(0xBADF00Du);
        hitRng_.seed(0x51A7E5u); seedRng_.seed(0x7E57u);
        limiter_.reset();
        jitPhase_[0] = jitPhase_[1] = 0.0f; humPhase_ = 0.0f; pulseEnv_ = 0.0f; env_ = 0.0f;
        stepPos_ = 0.0; lastStepIdx_ = 0; stepInit_ = false;
        autoHitLeft_ = 0; autoHitType_ = -1;

        // Snap smoothed values to their targets so a preset load does not glide.
        inGain_ = dbToGain(get(kInput));
        outGain_ = dbToGain(get(kOutput));
        mix_ = get(kMix) * 0.01f;
        lineWet_ = getInt(kLine) == 4 ? 0.0f : 1.0f;
        jitAmt_ = getBool(kJitterOn) ? get(kJitterDeg) / 360.0f : 0.0f;
        shiftGate_ = getBool(kShiftOn) ? 1.0f : 0.0f;
        leak_ = get(kLeakage) * 0.01f;
        hitPol_ = getBool(kPhaseHit) ? -1.0f : 1.0f;
        hitGain_ = targetHitGain(getBool(kAmpHit), getBool(kDropOut));
        loopDelay_ = targetLoopDelay(120.0);
        lineInit_ = false;
        updateLineFilters(true);
        fbLpLog_ = std::log(get(kFbLp));
        fbCoef_.set(get(kFbLp), 0.6f, sr_);
        codecMode_ = -1;
        os_ = getInt(kOversample) == 1;
        bend_.reset();
        bendWasOn_ = false;
    }

public:

    // -----------------------------------------------------------------------
    void process(mpc::ProcessContext& ctx) override
    {
        // ---- deferred prepare / reset (requested from any thread, done here) ----
        const float newSr = pendingSr_.exchange(0.0f, std::memory_order_acq_rel);
        if (newSr > 0.0f) applySampleRate(newSr);
        if (resetPending_.exchange(false, std::memory_order_acq_rel)) audioReset();

        const int numFrames = ctx.numFrames;
        int numOut = clampv(ctx.numOutputs, 0, kMaxCh);
        if (ctx.outputs == nullptr) return;
        for (int c = 0; c < numOut; ++c)
            if (ctx.outputs[c] == nullptr) { numOut = c; break; }
        if (numOut == 0 || numFrames <= 0) return;

        // ---- block-rate parameter reads ---------------------------------
        const double bpm = mpc::dsp::safeBpm(ctx.transport.tempoValid ? ctx.transport.bpm : 120.0);
        const double ppq0 = std::isfinite(ctx.transport.ppqPos) ? ctx.transport.ppqPos : 0.0;
        const bool playing = ctx.transport.valid && ctx.transport.playing && ctx.transport.ppqValid
                             && std::isfinite(ctx.transport.ppqPos);
        const double ppqPerSample = bpm / 60.0 / (double)sr_;

        const float tInGain  = dbToGain(get(kInput));
        const float tOutGain = dbToGain(get(kOutput));
        const float tMix     = get(kMix) * 0.01f;
        const bool  limitOn  = getBool(kLimiter);
        const float tLineWet = getInt(kLine) == 4 ? 0.0f : 1.0f;
        const float fbAmt    = get(kFeedback) * 0.01f;
        const float noiseAmt = get(kNoise) * 0.01f;
        const bool  noiseEnv = getBool(kNoiseEnv);
        const bool  jitOn    = getBool(kJitterOn);
        const float tJitAmt  = jitOn ? get(kJitterDeg) / 360.0f : 0.0f;
        const float jitHz    = get(kJitterHz);
        const bool  shiftOn  = getBool(kShiftOn);
        const float shiftSigned = (getInt(kShiftDir) == 1 ? 1.0f : -1.0f) * get(kShiftHz);
        const float tLeak    = get(kLeakage) * 0.01f;
        const float amt2     = getBool(k2ndOn) ? get(k2nd) * 0.01f : 0.0f;
        const float amt3     = getBool(k3rdOn) ? get(k3rd) * 0.01f : 0.0f;
        const bool  on2      = getBool(k2ndOn), on3 = getBool(k3rdOn);
        const float pol3     = getInt(k3rdPol) == 1 ? 1.0f : -1.0f;
        const bool  pulsesOn = getBool(kPulseOn);
        const bool  pulseSync = getInt(kPulseTrig) == 1;
        const float pulseRate = get(kPulseRate);
        const float pulseBeats = mpc::dsp::divisionBeats(getInt(kPulseDiv));
        const int   pulseLen = clampv(getInt(kPulseLen), 1, kNumSteps);
        const float pulseAmp = get(kPulseVol) * 0.01f * 1.6f;
        bool steps[kNumSteps];
        for (int s = 0; s < kNumSteps; ++s) steps[s] = getBool(kStep1 + s);
        const bool  tripOn   = getBool(kTripOn);
        const int   tripWave = getInt(kTripWave);
        const int   tripDiv  = getInt(kTripDiv);
        const float tripHz   = tripDiv == 0 ? get(kTripSpeed)
                                            : mpc::dsp::beatsToHz(mpc::dsp::divisionBeats(tripDiv - 1), bpm);
        const float mJit = get(kModJitter) * 0.01f, mShift = get(kModShift) * 0.01f;
        const float m2 = get(kMod2nd) * 0.01f, m3 = get(kMod3rd) * 0.01f;
        const float mFb = get(kModFb) * 0.01f, mNoise = get(kModNoise) * 0.01f;
        const bool  phaseHit = getBool(kPhaseHit), ampHit = getBool(kAmpHit), dropOut = getBool(kDropOut);
        const bool  driftOn  = getBool(kDiodeDrift);
        const bool  wantOs   = getInt(kOversample) == 1;
        const float stereo   = get(kStereo) * 0.01f;
        const float autoHits = get(kAutoHits) * 0.01f;
        const int   codecMode = getInt(kCodec);
        const float humAmt   = get(kHum) * 0.01f;
        const float humHz    = getInt(kHumHz) == 0 ? 50.0f : 60.0f;
        const float tLoopDelay = targetLoopDelay(bpm);

        // BENT: read only while Bend is up. Turning it up starts the bends from a clean state.
        lz::BendParams bp;
        bp.on = getBool(kBBend);
        if (bp.on)
        {
            bp.xtalk = get(kBXtalk) * 0.01f; bp.wet = get(kBWet) * 0.01f; bp.ring = get(kBRing) * 0.01f;
            bp.dial = get(kBDial) * 0.01f; bp.coil = get(kBCoil) * 0.01f; bp.clatter = get(kBClatter) * 0.01f;
            bp.exchange = getInt(kBExchange);
            if (!bendWasOn_) bend_.reset();
        }
        bendWasOn_ = bp.on;
        const bool bendOn = bp.on;

        if (wantOs != os_) { os_ = wantOs; for (int c = 0; c < kMaxCh; ++c) { up_[c].reset(); down_[c].reset(); } }
        if (codecMode != codecMode_) { codecMode_ = codecMode; for (int c = 0; c < kMaxCh; ++c) codec_[c].setMode(codecMode, sr_); }

        bool sick = false;
        const float humGain = humAmt * humAmt * 0.22f;
        const float humInc = humHz * invSr_;
        const float jitInc = jitHz * invSr_;

        for (int start = 0; start < numFrames; start += kSub)
        {
            const int len = (numFrames - start) < kSub ? (numFrames - start) : kSub;
            const float invLen = 1.0f / (float)len;

            // ---- control rate -------------------------------------------
            updateLineFilters(false);
            if (bendOn) bend_.control(bp, getInt(kLine) == 4 ? 0.0f : std::exp(hiLog_), len);
            {
                const float target = std::log(get(kFbLp));
                fbLpLog_ += 0.25f * (target - fbLpLog_);
                fbCoef_.set(std::exp(fbLpLog_), 0.6f, sr_);
            }

            // Trip LFO (L, then R = blend of L and an offset copy by Stereo)
            const double ppqSub = ppq0 + ppqPerSample * (double)start;
            float tripVal[kMaxCh] = {0.0f, 0.0f};
            if (tripOn)
            {
                const float inc = tripHz * invSr_ * (float)len;
                if (tripDiv > 0 && playing)
                    advanceTrip(0, mpc::dsp::ppqPhase(ppqSub, mpc::dsp::divisionBeats(tripDiv - 1)), true);
                else
                    advanceTrip(0, trip_[0].phase + inc, false);
                advanceTrip(1, trip_[0].phase + 0.25f, true);
                const float vL = tripValue(0, tripWave);
                const float vR = tripValue(1, tripWave);
                tripVal[0] = vL;
                tripVal[1] = vL + stereo * (vR - vL);
            }

            // Diode temperature drift: slow bounded random walk per channel.
            for (int c = 0; c < kMaxCh; ++c)
            {
                if (driftOn)
                {
                    driftVel_[c] += 0.004f * seedRng_.bi() - 0.002f * drift_[c] - 0.01f * driftVel_[c];
                    drift_[c] = clampv(drift_[c] + driftVel_[c] * 0.05f, -1.0f, 1.0f);
                }
                else drift_[c] *= 0.98f;
            }

            // Auto hits: Poisson-ish random phase / amp / drop events.
            if (autoHitLeft_ > 0) autoHitLeft_ -= len;
            if (autoHitLeft_ <= 0)
            {
                autoHitType_ = -1;
                const float rate = autoHits * autoHits * 6.0f;              // hits per second
                if (rate > 0.0f && hitRng_.uni() < rate * (float)len * invSr_)
                {
                    autoHitType_ = (int)(hitRng_.uni() * 3.0f) % 3;
                    const float r = hitRng_.uni();
                    autoHitLeft_ = (int)((0.03f + 0.35f * r * r) * sr_);
                }
            }
            const float tHitPol = (phaseHit != (autoHitType_ == 0)) ? -1.0f : 1.0f;
            const float tHitGain = targetHitGain(ampHit || autoHitType_ == 1, dropOut || autoHitType_ == 2);

            // Per-channel modulated targets, ramped linearly across the sub-block.
            float a2Inc[kMaxCh], a3Inc[kMaxCh], fbInc[kMaxCh], nInc[kMaxCh], bias[kMaxCh], biasClip[kMaxCh];
            float jitIncCh[kMaxCh];
            for (int c = 0; c < kMaxCh; ++c)
            {
                const float m = tripVal[c];
                const float e2 = on2 ? clampv(amt2 + m2 * m, 0.0f, 1.0f) : 0.0f;
                const float e3 = on3 ? clampv(amt3 + m3 * m, 0.0f, 1.0f) : 0.0f;
                float ta2 = 1.6f * e2 * e2;
                if (driftOn) ta2 *= 1.0f + 0.45f * drift_[c];
                const float ta3 = pol3 * 1.2f * e3 * e3;
                const float tfb = clampv(fbAmt + mFb * m * 0.75f, 0.0f, 1.6f);
                const float tn  = clampv(noiseAmt + mNoise * m, 0.0f, 1.0f);
                const float tnG = tn * tn * 0.35f;
                a2Inc[c] = (ta2 - a2_[c]) * invLen;
                a3Inc[c] = (ta3 - a3_[c]) * invLen;
                fbInc[c] = (tfb - fbg_[c]) * invLen;
                nInc[c]  = (tnG - noiseG_[c]) * invLen;
                bias[c] = (driftOn && on2) ? 0.12f * drift_[c] : 0.0f;
                biasClip[c] = lz::softClip(bias[c]);

                // Jitter rate (Trip "Jitter Freq") and frequency shift (Trip "Freq Shift").
                jitIncCh[c] = jitInc * std::exp2(4.0f * mJit * m);
                float shiftTarget = 0.0f;
                if (shiftOn)
                {
                    const float spread = (c == 1) ? 1.0f + 0.12f * stereo : 1.0f;
                    shiftTarget = (shiftSigned + mShift * m * (50.0f + std::fabs(shiftSigned))) * spread;
                }
                shiftHzEff_[c] += 0.35f * (shiftTarget - shiftHzEff_[c]);
                if (!shiftOn && std::fabs(shiftHzEff_[c]) < 0.05f)
                {
                    // Unwind the residual phase rotation so "off" is transparent again.
                    float d = shiftPhase_[c] - std::floor(shiftPhase_[c] + 0.5f);
                    shiftPhase_[c] = lz::wrap01(shiftPhase_[c] - d * 0.08f);
                }
            }
            const float shiftInc[kMaxCh] = { shiftHzEff_[0] * invSr_, shiftHzEff_[1] * invSr_ };
            const float jitOffR = 0.5f * stereo;
            const float noiseCorr = 1.0f - stereo;
            const float thermal = (fbAmt + std::fabs(mFb) > 0.4f) ? 2.0e-5f : 0.0f;

            // ---- audio rate ---------------------------------------------
            for (int i = start; i < start + len; ++i)
            {
                // Read every input of this frame before writing any output (in-place host).
                float x[kMaxCh];
                for (int c = 0; c < numOut; ++c)
                {
                    const int ic = ctx.numInputs > 0 ? (c < ctx.numInputs ? c : ctx.numInputs - 1) : -1;
                    x[c] = (ic >= 0 && ctx.inputs && ctx.inputs[ic]) ? ctx.inputs[ic][i] : 0.0f;
                }

                // Smoothed globals
                inGain_  += smooth_ * (tInGain - inGain_);
                outGain_ += smooth_ * (tOutGain - outGain_);
                mix_     += smooth_ * (tMix - mix_);
                lineWet_ += smooth_ * (tLineWet - lineWet_);
                jitAmt_  += smooth_ * (tJitAmt - jitAmt_);
                leak_    += smooth_ * (tLeak - leak_);
                shiftGate_ += smooth_ * ((shiftOn ? 1.0f : 0.0f) - shiftGate_);
                hitPol_  += fastSmooth_ * (tHitPol - hitPol_);
                hitGain_ += fastSmooth_ * (tHitGain - hitGain_);
                loopDelay_ += delaySmooth_ * (tLoopDelay - loopDelay_);

                // Pulse sequencer (shared by both channels)
                float pulse = 0.0f;
                if (pulsesOn)
                {
                    if (pulseSync && playing)
                        stepPos_ = (ppq0 + ppqPerSample * (double)i) / (double)pulseBeats;
                    else if (pulseSync)
                        stepPos_ += ppqPerSample / (double)pulseBeats;
                    else
                        stepPos_ += (double)pulseRate / (double)sr_;
                    const long long idx = (long long)std::floor(stepPos_);
                    if (!stepInit_) { lastStepIdx_ = idx - 1; stepInit_ = true; }
                    if (idx != lastStepIdx_)
                    {
                        lastStepIdx_ = idx;
                        long long st = idx % pulseLen; if (st < 0) st += pulseLen;
                        if (steps[st]) pulseEnv_ = pulseAmp;
                    }
                }
                else stepInit_ = false;
                pulse = pulseEnv_;
                pulseEnv_ *= pulseDecay_;

                // Noise sources
                const float nA = noiseRng_[0].bi();
                const float nB = noiseRng_[1].bi();
                float hum = 0.0f;
                if (humGain > 0.0f)
                {
                    humPhase_ += humInc; if (humPhase_ >= 1.0f) humPhase_ -= 1.0f;
                    const float s = sine_.sin01(humPhase_);
                    hum = (0.75f * s + 0.5f * (std::fabs(s) - 0.6366f)) * humGain;
                }

                // Input envelope (linked) for the noise gate
                {
                    float pk = 0.0f;
                    for (int c = 0; c < numOut; ++c) { const float a = std::fabs(x[c]) * inGain_; if (a > pk) pk = a; }
                    env_ += (pk > env_ ? envAtt_ : envRel_) * (pk - env_);
                }
                const float noiseGate = noiseEnv ? clampv(env_ * 6.0f, 0.0f, 1.0f) : 1.0f;

                if (bendOn) bend_.frame(numOut > 1 ? 0.5f * (x[0] + x[1]) : x[0], sine_);

                float y[kMaxCh];
                for (int c = 0; c < numOut; ++c)
                {
                    a2_[c] += a2Inc[c]; a3_[c] += a3Inc[c]; fbg_[c] += fbInc[c]; noiseG_[c] += nInc[c];

                    // 1. line input: input + feedback, hits, pulses
                    const float fbIn = loop_[c].read(loopDelay_) * fbg_[c];
                    float v = (x[c] * inGain_ + fbIn) * hitPol_ * hitGain_ + pulse
                              + thermal * (c == 0 ? nA : nB);
                    if (bendOn) v = bend_.lineIn(v);

                    // 2. line filters: 18 dB/oct edges (resonant 2-pole + 1-pole each side)
                    {
                        float f = hpSvf_[c].highpass(hpCoef_, v);
                        f = hp1_[c].hp(f);
                        f = lpSvf_[c].lowpass(lpCoef_, f);
                        f = lp1_[c].lp(f);
                        v += lineWet_ * (f - v);
                    }
                    if (bendOn) v = bend_.coil(c, v);

                    // 3. phase jitter + frequency shift (analytic signal rotation)
                    {
                        float I, Q;
                        hil_[c].process(v, I, Q);
                        float jp = 0.0f;
                        if (jitAmt_ > 1.0e-5f)
                        {
                            const float ph = c == 0 ? jitPhase_[0] : wrapNear(jitPhase_[1] + jitOffR);
                            jp = jitAmt_ * sine_.sin01(ph);
                        }
                        const float p = wrapNear(shiftPhase_[c] + jp);
                        const float cs = sine_.sin01(wrapNear(p + 0.25f));
                        const float sn = sine_.sin01(p);
                        // Q lags I by 90 degrees, so I cos + Q sin rotates the spectrum upwards.
                        v = I * cs + Q * sn + leak_ * shiftGate_ * I;
                        shiftPhase_[c] = wrapNear(shiftPhase_[c] + shiftInc[c]);
                        jitPhase_[c] += jitIncCh[c];
                        if (jitPhase_[c] >= 1.0f) jitPhase_[c] -= 1.0f;
                    }

                    // 4. non-linear distortion + line amplifier (optionally 2x oversampled)
                    if (os_)
                    {
                        float u0, u1;
                        up_[c].process(v, u0, u1);
                        u0 = shape(u0, a2_[c], a3_[c], bias[c], biasClip[c]);
                        u1 = shape(u1, a2_[c], a3_[c], bias[c], biasClip[c]);
                        v = down_[c].process(u0, u1);
                    }
                    else
                    {
                        v = shape(v, a2_[c], a3_[c], bias[c], biasClip[c]);
                    }
                    v = dc_[c].process(v);

                    // 5. random noise generator + hum
                    {
                        const float n = (c == 0) ? nA : (noiseCorr * nA + stereo * nB);
                        const float nb = noiseLp_[c].lp(noiseHp_[c].hp(n));
                        v += nb * 2.2f * noiseG_[c] * noiseGate + hum;
                    }

                    if (bendOn) v = bend_.beforeCodec(c, v);

                    // 6. digital line codec
                    v = codec_[c].process(v);

                    // 7. feedback tap. Nothing non-finite (or absurd) ever enters the loop memory.
                    const float fbw = fbSvf_[c].lowpass(fbCoef_, v);
                    loop_[c].write(std::fabs(fbw) < 64.0f ? fbw : 0.0f);

                    y[c] = v;
                }

                // Output: mix, output gain, then the limiter last so nothing passes 0 dBFS.
                float o[kMaxCh];
                float pk = 0.0f;
                for (int c = 0; c < numOut; ++c)
                {
                    o[c] = (x[c] + mix_ * (y[c] - x[c])) * outGain_;
                    const float a = std::fabs(o[c]); if (a > pk) pk = a;
                }
                const float lg = limitOn ? limiter_.gain(pk) : 1.0f;
                for (int c = 0; c < numOut; ++c)
                {
                    const float out = limitOn ? lz::Limiter::knee(o[c] * lg) : o[c];
                    if (std::isfinite(out)) ctx.outputs[c][i] = out;
                    else { ctx.outputs[c][i] = 0.0f; sick = true; }     // never hand the MPC a NaN / Inf
                }
                if (bendOn) bend_.endFrame();
            }

            // Keep the jitter phases sane (an increment can exceed 1 only at absurd rates).
            for (int c = 0; c < kMaxCh; ++c)
                if (!(jitPhase_[c] >= 0.0f && jitPhase_[c] < 1.0f)) jitPhase_[c] = lz::wrap01(jitPhase_[c]);
        }

        // Self-healing (cheap): a non-finite output or state means a filter blew up (e.g. a NaN fed in by the host).
        // The loop memory cannot hold one (guarded writes), so an O(1) reset of the small states heals it.
        if (!sick)
            for (int c = 0; c < kMaxCh; ++c)
                if (!std::isfinite(shiftPhase_[c]) || !std::isfinite(jitPhase_[c]) || !hpSvf_[c].finite() || !lpSvf_[c].finite()
                    || !fbSvf_[c].finite() || !std::isfinite(a2_[c]) || !std::isfinite(fbg_[c]) || !std::isfinite(trip_[c].value))
                    sick = true;
        if (sick || !std::isfinite(loopDelay_) || !std::isfinite(limiter_.reduction()) || (bendOn && !bend_.finite()))
        {
            audioReset();
            ++heals_;
        }
    }

    // Test hook: how many times process() healed itself.
    int heals() const { return heals_; }

    // -----------------------------------------------------------------------
    bool formatValue(int index, float v, std::string& out) override
    {
        char b[32];
        switch (index)
        {
            case kOutput: case kInput:
                if (std::fabs(v) < 0.05f) v = 0.0f;
                std::snprintf(b, sizeof(b), "%.1f dB", (double)v); break;
            case kMix: case kWidth: case kFeedback: case kNoise: case kLeakage: case k2nd: case k3rd:
            case kPulseVol: case kStereo: case kAutoHits: case kHum:
            case kBXtalk: case kBWet: case kBRing: case kBDial: case kBCoil: case kBClatter:
                std::snprintf(b, sizeof(b), "%.0f %%", (double)v); break;
            case kHpQ: case kLpQ:
                std::snprintf(b, sizeof(b), "Q %.2f", (double)v); break;
            case kFbLp: case kJitterHz: case kShiftHz: case kPulseRate: case kTripSpeed:
                formatHz(v, b, sizeof(b)); break;
            case kJitterDeg:
                std::snprintf(b, sizeof(b), v < 99.95f ? "%.1f deg" : "%.0f deg", (double)v); break;
            case kModJitter: case kModShift: case kMod2nd: case kMod3rd: case kModFb: case kModNoise:
                if (std::fabs(v) < 0.5f) std::snprintf(b, sizeof(b), "0 %%");
                else std::snprintf(b, sizeof(b), "%+.0f %%", (double)v);
                break;
            case kLoopDelay:
                if (v >= 999.5f) std::snprintf(b, sizeof(b), "%.2f s", (double)(v * 0.001f));
                else if (v < 9.95f) std::snprintf(b, sizeof(b), "%.1f ms", (double)v);
                else std::snprintf(b, sizeof(b), "%.0f ms", (double)v);
                break;
            case kPulseLen:
                std::snprintf(b, sizeof(b), "%d", (int)std::lround(v)); break;
            default:
                return false;
        }
        out = b;
        return true;
    }

private:
    struct TripLfo
    {
        float phase = 0.0f, held = 0.0f, prev = 0.0f, next = 0.0f, value = 0.0f;
        lz::Rng rng;
    };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Linez";
        info.vendor       = "GreasyCratez";     // must match plugin.json "manufacturer"
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);   // must match plugin.json "uid" (kept from Expiriment Lines)
        info.version      = 11020;
        info.isInstrument = false;
        info.numInputs    = 2;
        info.numOutputs   = 2;
        info.tailSamples  = kTailSamples;       // 1.0.0 said 0 ("unknown"); a real, finite tail since 1.1.0
        return info;
    }

    static constexpr char kUid[5] = "GRxD";

    // ---- presets -----------------------------------------------------------
    void preset(const char* name, std::initializer_list<std::pair<int, float>> overrides)
    {
        std::vector<float> v((size_t)numParams());
        for (int i = 0; i < numParams(); ++i) v[(size_t)i] = param(i).def;
        for (const auto& o : overrides) v[(size_t)o.first] = o.second;
        addProgram(name, v);
    }

    void addPresets()
    {
        using mpc::dsp::kDivisionSixteenth; using mpc::dsp::kDivisionEighth;
        const float kDiv18D = 1 + 9;     // "1/8D" in a Free + divisions list
        // Program 0 is also what the MPC Sample keeps for parameters off its six knobs.
        preset("Telephone",     { {kInput, 6}, {kOutput, 7}, {k2nd, 18}, {k3rd, 10}, {kNoise, 8}, {kNoiseEnv, 1}, {kJitterDeg, 3} });
        preset("Barber Phase",  { {kLine, 4}, {kShiftHz, 0.35f}, {kLeakage, 100}, {kFeedback, 35}, {kFbLp, 9000},
                                  {kStereo, 70}, {kInput, -3}, {kOutput, -2} });
        preset("Acid Parrots",  { {kOutput, -8}, {kLine, 1}, {kWidth, 60}, {kLpQ, 3.0f}, {kFeedback, 108}, {kFbLp, 4000},
                                  {kShiftHz, 180}, {kJitterDeg, 25}, {kJitterHz, 7}, {k3rd, 40},
                                  {kPulseOn, 1}, {kPulseTrig, 1}, {kPulseDiv, (float)kDivisionSixteenth}, {kPulseVol, 70},
                                  {kTripOn, 1}, {kTripWave, 6}, {kTripSpeed, 0.3f}, {kModShift, 40}, {kModFb, 15},
                                  {kStereo, 50} });
        preset("Liquid Rhythm", { {kOutput, -3}, {kLine, 3}, {kWidth, 45}, {kFeedback, 96}, {kFbLp, 1500}, {kShiftDir, 0},
                                  {kShiftHz, 2.5f}, {k2nd, 50}, {kPulseOn, 1}, {kPulseTrig, 1},
                                  {kPulseDiv, (float)kDivisionSixteenth}, {kPulseVol, 85},
                                  {kStep1, 1}, {kStep2, 0}, {kStep3, 1}, {kStep4, 1}, {kStep5, 0}, {kStep6, 1},
                                  {kStep7, 0}, {kStep8, 1}, {kStereo, 30} });
        preset("Throb Bass",    { {kOutput, -12}, {kLine, 3}, {kWidth, 25}, {kHpQ, 2.0f}, {kFeedback, 106}, {kFbLp, 450},
                                  {kJitterDeg, 40}, {kJitterHz, 3}, {k2nd, 60}, {kTripOn, 1}, {kTripWave, 4},
                                  {kTripDiv, 1.0f + (float)kDivisionEighth}, {kModFb, -30}, {kModJitter, 25} });
        preset("Dub Line Echo", { {kOutput, 4}, {kWidth, 40}, {kFeedback, 78}, {kFbLp, 2500}, {kLoopDiv, kDiv18D}, {k2nd, 30},
                                  {kHum, 12}, {kNoise, 5}, {kMix, 45}, {kStereo, 60} });
        preset("Broken Modem",  { {kInput, 9}, {kOutput, 12}, {kLine, 1}, {kCodec, 1}, {kAutoHits, 45}, {kJitterDeg, 60}, {kJitterHz, 120},
                                  {kNoise, 18}, {kPulseOn, 1}, {kPulseRate, 9}, {kPulseVol, 40}, {kFeedback, 55},
                                  {kShiftHz, 15}, {k3rd, 25} });
        preset("Dead Air Drone",{ {kOutput, 6}, {kLine, 2}, {kWidth, 20}, {kNoise, 22}, {kFeedback, 118}, {kFbLp, 3000},
                                  {kShiftHz, 0.8f}, {kTripOn, 1}, {kTripWave, 6}, {kTripSpeed, 0.08f}, {kModShift, 30},
                                  {kModNoise, 40}, {kStereo, 100}, {kLoopDelay, 330} });
        // BENT programs (1.1.0), appended so programs 0-7 keep their numbers.
        preset("Bent: Party Line",   { {kInput, 6}, {kOutput, 7}, {k2nd, 20}, {k3rd, 8}, {kNoise, 6}, {kNoiseEnv, 1},
                                       {kFeedback, 30}, {kFbLp, 3500}, {kLoopDiv, kDiv18D},
                                       {kBBend, 1}, {kBXtalk, 70}, {kBClatter, 35}, {kBExchange, 1} });
        preset("Bent: Flooded Duct", { {kInput, 4}, {kOutput, 2}, {kLine, 3}, {kWidth, 60}, {k2nd, 35}, {kNoise, 10},
                                       {kFeedback, 62}, {kFbLp, 2200}, {kLoopDelay, 140}, {kStereo, 40},
                                       {kBBend, 1}, {kBWet, 78}, {kBCoil, 55} });
        preset("Bent: Ringback Loop",{ {kInput, 6}, {kOutput, 4}, {kLine, 0}, {kWidth, 65}, {kFeedback, 88}, {kFbLp, 3000}, {kLoopDiv, 1.0f + (float)kDivisionEighth},
                                       {kShiftHz, 1.2f}, {kJitterDeg, 12}, {kStereo, 50},
                                       {kBBend, 1}, {kBRing, 72}, {kBDial, 35}, {kBExchange, 1} });
        preset("Bent: Rotary Riddim",{ {kInput, 6}, {kOutput, 8}, {kMix, 80}, {kLine, 0}, {kWidth, 70}, {kFeedback, 70}, {kFbLp, 2600},
                                       {kLoopDiv, 1.0f + (float)kDivisionSixteenth}, {k2nd, 30}, {kHum, 10},
                                       {kBBend, 1}, {kBDial, 85}, {kBCoil, 30}, {kBClatter, 25} });
        preset("Bent: Digital Ghosts",{ {kOutput, 2}, {kLine, 2}, {kCodec, 2}, {kShiftHz, 35}, {kLeakage, 40}, {kFeedback, 55},
                                       {kFbLp, 5000}, {kStereo, 70}, {kTripOn, 1}, {kTripWave, 5}, {kTripSpeed, 2.0f}, {kModShift, 30},
                                       {kBBend, 1}, {kBXtalk, 55}, {kBClatter, 60}, {kBDial, 40}, {kBExchange, 2} });
    }

    // ---- helpers -----------------------------------------------------------
    static float targetHitGain(bool ampHit, bool drop)
    {
        return (ampHit ? 2.8f : 1.0f) * (drop ? 0.02f : 1.0f);
    }

    float targetLoopDelay(double bpm)
    {
        const int div = getInt(kLoopDiv);
        float samples;
        if (div == 0) samples = get(kLoopDelay) * 0.001f * sr_;
        else samples = mpc::dsp::beatsToSamples(mpc::dsp::divisionBeats(div - 1), bpm, sr_);
        return clampv(samples, 1.0f, maxLoopDelay_);
    }

    // Distortion: 2nd harmonic from a squared term, 3rd from a cubic term, both on
    // a soft-clipped copy so they stay bounded; then the line amplifier's soft limit.
    static inline float shape(float v, float a2, float a3, float bias, float biasClip)
    {
        const float xc = lz::softClip(v + bias) - biasClip;
        const float xc2 = xc * xc;
        const float d = v + a2 * xc2 + a3 * xc2 * xc;
        // Line amp: linear to 0.7, then a smooth knee to a 1.2 ceiling.
        const float a = std::fabs(d);
        if (a <= 0.7f) return d;
        const float y = 0.7f + 0.5f * lz::fastTanh((a - 0.7f) * 2.0f);
        return d < 0.0f ? -y : y;
    }

    void updateLineFilters(bool snap)
    {
        const int line = getInt(kLine);
        if (line < 4)
        {
            const float lo = kLineEdges[line][0], hi = kLineEdges[line][1];
            const float centre = std::log(std::sqrt(lo * hi));
            const float half = 0.5f * std::log(hi / lo) * std::exp2((get(kWidth) * 0.01f - 0.5f) * 2.0f);
            tLoLog_ = centre - half;
            tHiLog_ = centre + half;
        }
        if (snap || !lineInit_) { loLog_ = tLoLog_; hiLog_ = tHiLog_; lineInit_ = true; }
        else { loLog_ += 0.2f * (tLoLog_ - loLog_); hiLog_ += 0.2f * (tHiLog_ - hiLog_); }
        const float hpQ = get(kHpQ), lpQ = get(kLpQ);
        if (snap || std::fabs(loLog_ - lastLo_) > 1e-4f || std::fabs(hiLog_ - lastHi_) > 1e-4f || hpQ != lastHpQ_ || lpQ != lastLpQ_)
        {
            const float loHz = clampv(std::exp(loLog_), 20.0f, 0.4f * sr_);
            const float hiHz = clampv(std::exp(hiLog_), 40.0f, 0.45f * sr_);
            hpCoef_.set(loHz, hpQ, sr_);
            lpCoef_.set(hiHz, lpQ, sr_);
            for (int c = 0; c < kMaxCh; ++c) { hp1_[c].setHz(loHz * 0.7f, sr_); lp1_[c].setHz(hiHz * 1.4f, sr_); }
            lastLo_ = loLog_; lastHi_ = hiLog_; lastHpQ_ = hpQ; lastLpQ_ = lpQ;
        }
    }

    // Sets channel c's phase (wrapping counts as a new cycle for S&H / Drift).
    void advanceTrip(int c, float newPhase, bool absolute)
    {
        TripLfo& t = trip_[c];
        float p = newPhase;
        bool wrapped = false;
        if (absolute)
        {
            p = lz::wrap01(p);
            wrapped = p < t.phase - 0.5f;   // jumped back round
        }
        else if (p >= 1.0f) { p -= std::floor(p); wrapped = true; }
        t.phase = p;
        if (wrapped)
        {
            t.prev = t.next;
            t.next = t.rng.bi();
            t.held = t.next;
        }
    }

    float tripValue(int c, int wave)
    {
        const TripLfo& t = trip_[c];
        const float p = t.phase;
        switch (wave)
        {
            case 0: return sine_.sin01(p);
            case 1: return 1.0f - 4.0f * std::fabs(lz::wrap01(p + 0.25f) - 0.5f);
            case 2: return 2.0f * p - 1.0f;
            case 3: return 1.0f - 2.0f * p;
            case 4: return p < 0.5f ? 1.0f : -1.0f;
            case 5: return t.held;
            case 6: { const float s = p * p * (3.0f - 2.0f * p); return t.prev + s * (t.next - t.prev); }
            default: return 0.0f;
        }
    }

    static void formatHz(float v, char* b, size_t n)
    {
        if (v >= 999.5f)      std::snprintf(b, n, "%.2f kHz", (double)(v * 0.001f));
        else if (v >= 99.95f) std::snprintf(b, n, "%.0f Hz", (double)v);
        else if (v >= 9.995f) std::snprintf(b, n, "%.1f Hz", (double)v);
        else                  std::snprintf(b, n, "%.2f Hz", (double)v);
    }

    // ---- state -------------------------------------------------------------
    lz::SineTable sine_;
    float sr_ = 44100.0f, invSr_ = 1.0f / 44100.0f;
    float smooth_ = 0.0015f, fastSmooth_ = 0.03f, delaySmooth_ = 0.0003f;
    float envAtt_ = 0.007f, envRel_ = 0.00015f, pulseDecay_ = 0.98f;

    // line filters
    lz::SvfCoef hpCoef_, lpCoef_, fbCoef_;
    lz::SvfState hpSvf_[kMaxCh], lpSvf_[kMaxCh], fbSvf_[kMaxCh];
    lz::OnePole hp1_[kMaxCh], lp1_[kMaxCh];
    float loLog_ = 0.0f, hiLog_ = 0.0f, tLoLog_ = 5.7f, tHiLog_ = 8.1f;
    float lastLo_ = -1.0f, lastHi_ = -1.0f, lastHpQ_ = -1.0f, lastLpQ_ = -1.0f;
    bool lineInit_ = false;
    float fbLpLog_ = 8.7f;

    // phase section
    lz::Hilbert hil_[kMaxCh];
    float shiftPhase_[kMaxCh] = {0.0f, 0.0f};
    float shiftHzEff_[kMaxCh] = {0.0f, 0.0f};
    float jitPhase_[kMaxCh] = {0.0f, 0.0f};

    // distortion
    lz::Upsampler2x up_[kMaxCh];
    lz::Downsampler2x down_[kMaxCh];
    lz::DcBlock dc_[kMaxCh];
    bool os_ = false;
    float a2_[kMaxCh] = {0, 0}, a3_[kMaxCh] = {0, 0};
    float drift_[kMaxCh] = {0, 0}, driftVel_[kMaxCh] = {0, 0};

    // noise, hum, codec
    lz::Rng noiseRng_[kMaxCh];
    lz::OnePole noiseHp_[kMaxCh], noiseLp_[kMaxCh];
    float noiseG_[kMaxCh] = {0, 0};
    float env_ = 0.0f, humPhase_ = 0.0f;
    lz::Codec codec_[kMaxCh];
    int codecMode_ = -1;

    // feedback loop
    lz::DelayLine loop_[kMaxCh];
    float fbg_[kMaxCh] = {0, 0};
    float loopDelay_ = 1.0f;

    // pulses
    double stepPos_ = 0.0;
    long long lastStepIdx_ = 0;
    bool stepInit_ = false;
    float pulseEnv_ = 0.0f;

    // trip, hits
    TripLfo trip_[kMaxCh];
    lz::Rng hitRng_, seedRng_;
    int autoHitLeft_ = 0, autoHitType_ = -1;

    // smoothed globals
    float inGain_ = 1.0f, outGain_ = 1.0f, mix_ = 1.0f, lineWet_ = 1.0f, jitAmt_ = 0.0f, leak_ = 0.0f;
    float shiftGate_ = 1.0f, hitPol_ = 1.0f, hitGain_ = 1.0f;

    lz::Limiter limiter_;

    // BENT
    lz::Bender bend_;
    bool bendWasOn_ = false;

    // deferred prepare / reset (set from any thread, applied by process() on the audio thread)
    std::atomic<float> pendingSr_{ 0.0f };
    std::atomic<bool> resetPending_{ true };
    float maxLoopDelay_ = 2.5f * 44100.0f - 4.0f;
    int heals_ = 0;
};

// This macro creates the exported VSTPluginMain entry point. Keep it last.
GC_PLUGIN_ENTRY(Linez)
