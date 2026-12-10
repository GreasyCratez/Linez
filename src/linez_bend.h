// linez_bend.h - the BENT page of Linez: phone-line and telephone-exchange bends (1.1.0).
//
// SPDX-License-Identifier: MIT
//
// The line simulator after a bender got into the exchange. Every bend is a fault a real telephone line or exchange
// had, pushed until it plays:
//
//   CROSSTALK  another conversation bleeding in from the next pair: the input from a moment ago, band-limited to the
//              voice band, coming and going like a call. Step: plain (intelligible) crosstalk. Xbar / Digi: carrier
//              crosstalk, speech-inverted around ~3.3 kHz and slowly drifting, the "monkey chatter" of FDM systems.
//   WET CABLE  water in the cable: the highs drown (down to ~1 kHz), the pair crackles and fries.
//   RING       ringing voltage on the line: a 20 / 25 Hz trapezoid in the exchange's cadence (buzz once the line
//              filters strip its fundamental). Past ~35 % the phone's bell gongs join in; high settings speed the
//              cadence up into a stutter.
//   DIAL       someone dialling: rotary-dial pulses break the line (10 pps Step, 20 pps Xbar) with contact clicks and
//              the bell's tinkle; Digi dials touch tones instead.
//   COIL       saturating loading coils: a resonant bump at the line's top edge and grit from the cores.
//   CLATTER    the exchange itself: Step = selector ratchets + battery buzz; Xbar = relay pairs + a distant dial
//              tone; Digi = frame slips (the line freezes for a few ms) + hiss bursts.
//   EXCHANGE   Step / Xbar / Digi: the era of the network (changes Ring, Dial, Crosstalk and Clatter).
//   BEND       master. While it is down none of this code runs, so the output is bit-identical to the stock plugin.
//
// Real-time: no allocation after allocate() (constructor), its own random generator (stock randomness never moves),
// no transcendental functions per sample (tables, rational tanh); exp() / pow() only at control rate.

#ifndef LINEZ_BEND_H
#define LINEZ_BEND_H

#include "linez_dsp.h"

#include <cmath>

namespace lz {

struct BendParams
{
    bool  on = false;
    float xtalk = 0.0f, wet = 0.0f, ring = 0.0f, dial = 0.0f, coil = 0.0f, clatter = 0.0f;   // 0..1
    int   exchange = 0;                                                                     // 0 Step, 1 Xbar, 2 Digi
};

class Bender
{
public:
    enum { kStep = 0, kXbar = 1, kDigi = 2 };

    // Constructor only (allocates the crosstalk memory for the highest supported rate).
    void allocate(float maxSr) { xt_.allocate((int)(1.0f * maxSr) + 8); }

    // Audio thread: sample-rate dependent coefficients.
    void setRate(float sr)
    {
        sr_ = sr;
        inv_ = 1.0f / sr;
        xtBp_.set(1100.0f, 0.7f, sr);
        xtLp_.set(2900.0f, 0.7f, sr);
        bellA_.set(1180.0f, 260.0f, sr);
        bellB_.set(1655.0f, 300.0f, sr);
        clkBp_.set(2300.0f, 1.4f, sr);
        clkDecay_ = std::exp(-1.0f / (0.0016f * sr));
        crackDecay_ = std::exp(-1.0f / (0.00025f * sr));
        gateSmooth_ = 1.0f - std::exp(-1.0f / (0.0025f * sr));
        dialSmooth_ = 1.0f - std::exp(-1.0f / (0.0004f * sr));
        talkSmooth_ = 1.0f - std::exp(-1.0f / (0.040f * sr));
        delaySmooth_ = 1.0f - std::exp(-1.0f / (0.300f * sr));
        fryRamp_ = 1.0f - std::exp(-1.0f / (0.0010f * sr));
    }

    // Audio thread: forget everything (O(1)).
    void reset()
    {
        xt_.reset();
        rng_.seed(0xB3E7D1A1u);
        xtBpS_.reset(); xtLpS_.reset(); bellAS_.reset(); bellBS_.reset(); clkS_.reset();
        for (int c = 0; c < 2; ++c)
        {
            coilS_[c].reset(); wetLp_[c].reset(); crackEnv_[c] = 0.0f; held_[c] = 0.0f;
            crackRng_[c].seed(c ? 0x5EEDBEEFu : 0x0DDC0FFEu);
        }
        ringPh_ = 0.0f; ringGate_ = 0.0f; ringT_ = 0.0f; ringSeg_ = 0; lastHalf_ = 0;
        bellIn_ = 0.0f;
        dialState_ = 0; dialLeft_ = (int)(0.08f * sr_); dialPulses_ = 0; dialGain_ = 1.0f; dialTarget_ = 1.0f;
        clickEnv_ = 0.0f; dtmfA_ = dtmfB_ = 0.0f; dtmfIncA_ = dtmfIncB_ = 0.0f; dtmfOn_ = false; digitsLeft_ = 0;
        xtDelay_ = 0.5f * sr_; xtTarget_ = xtDelay_; xtTalk_ = 0.0f; xtTalkT_ = 1.0f; xtLeft_ = (int)(0.6f * sr_);
        xtCarPh_ = 0.0f; xtWander_ = 0.0f;
        clatLeft_ = (int)(0.05f * sr_); clatClicks_ = 0; clatGap_ = 0; clickClat_ = 0.0f; humPh_ = 0.0f;
        toneGate_ = 0.0f; toneT_ = 0.0f; tonePhA_ = tonePhB_ = 0.0f; toneLeft_ = 0;
        slipLeft_ = 0; hissEnv_ = 0.0f;
        fryLeft_ = 0; fryGain_ = 1.0f; fryTarget_ = 1.0f;
        p_ = BendParams();
    }

    // Control rate (every sub-block of up to 32 frames). hiHz = the line's current upper edge (0 = line Out).
    void control(const BendParams& p, float hiHz, int len)
    {
        p_ = p;
        const int ex = p.exchange < 0 ? 0 : (p.exchange > 2 ? 2 : p.exchange);
        p_.exchange = ex;
        // ring: 20 Hz Step, 25 Hz Xbar / Digi
        ringInc_ = (ex == kStep ? 20.0f : 25.0f) * inv_;
        ringSpeed_ = p.ring > 0.5f ? 1.0f + 6.0f * (p.ring - 0.5f) * (p.ring - 0.5f) * 4.0f : 1.0f;
        ringAmp_ = 0.9f * p.ring;
        bellAmp_ = p.ring > 0.35f ? (p.ring - 0.35f) * 0.9f : 0.0f;
        // dial
        dialDepth_ = 0.55f + 0.45f * p.dial;
        dialClickAmp_ = 0.30f * p.dial;
        // crosstalk: level and how often the "other call" talks
        xtAmp_ = 1.1f * p.xtalk * std::sqrt(p.xtalk);
        // coil: resonance just under the line's top edge, grit from the cores
        if (p.coil > 0.0f)
        {
            const float f = hiHz > 0.0f ? clampv(hiHz * 0.88f, 400.0f, 6000.0f) : 3000.0f;
            coilCoef_.set(f, 1.4f + 9.0f * p.coil, sr_);
            coilDrive_ = 1.0f + 7.0f * p.coil * p.coil;
            coilBias_ = 0.12f * p.coil;
            const float tb = fastTanh(coilBias_ * coilDrive_);
            coilBiasOut_ = tb;
            coilNorm_ = 1.0f / (coilDrive_ * (1.0f - tb * tb) + 1e-6f);
            coilPeak_ = 1.3f * p.coil;
        }
        // wet cable: the highs drown, the level sags
        if (p.wet > 0.0f)
        {
            const float fc = 16000.0f * std::pow(0.06f, p.wet);
            for (int c = 0; c < 2; ++c) wetLp_[c].setHz(fc, sr_);
            wetGain_ = 1.0f - 0.28f * p.wet;
            crackP_ = (3.0f + 160.0f * p.wet * p.wet) * inv_;
            crackAmp_ = 0.55f * p.wet;
            fryRate_ = (0.4f + 7.0f * p.wet) * inv_ * (float)len;     // per sub-block probability
            fryDepth_ = 0.85f * p.wet;
        }
        // clatter
        clatAmp_ = 0.75f * p.clatter;
        clatRate_ = (0.25f + 5.0f * p.clatter * p.clatter) * inv_;
        // the "other call" talks and pauses (control rate)
        xtLeft_ -= len;
        if (xtLeft_ <= 0)
        {
            const float talkProb = 0.35f + 0.6f * p.xtalk;
            xtTalkT_ = rng_.uni() < talkProb ? 1.0f : 0.0f;
            xtLeft_ = (int)((0.3f + 1.4f * rng_.uni()) * sr_);
            xtTarget_ = (0.30f + 0.50f * rng_.uni()) * sr_;          // 0.3 .. 0.8 s ago
        }
        xtWander_ += 0.02f * (rng_.bi() - 0.2f * xtWander_);
        xtWander_ = clampv(xtWander_, -1.0f, 1.0f);
        xtCarInc_ = (3300.0f + 70.0f * xtWander_) * inv_;
        // wet cable "fry": short level dips
        if (p.wet > 0.0f && fryLeft_ <= 0 && rng_.uni() < fryRate_)
        {
            fryLeft_ = (int)((0.003f + 0.022f * rng_.uni()) * sr_);
            fryTarget_ = 1.0f - fryDepth_ * (0.4f + 0.6f * rng_.uni());
        }
        if (fryLeft_ > 0) { fryLeft_ -= len; if (fryLeft_ <= 0) fryTarget_ = 1.0f; }
    }

    // Once per frame, before the channels: crosstalk read, ring, dial and clatter generators (shared, mono).
    inline void frame(float inMono, const SineTable& sine)
    {
        // ---- crosstalk: our own input, a moment ago, on the next pair ----
        xt_.write(inMono);
        xtSig_ = 0.0f;
        if (p_.xtalk > 0.0f)
        {
            xtDelay_ += delaySmooth_ * (xtTarget_ - xtDelay_);
            xtTalk_ += talkSmooth_ * (xtTalkT_ - xtTalk_);
            float s = xtBpS_.bandpass(xtBp_, xt_.read(xtDelay_));
            if (p_.exchange != kStep)
            {
                xtCarPh_ += xtCarInc_; if (xtCarPh_ >= 1.0f) xtCarPh_ -= 1.0f;
                s = xtLpS_.lowpass(xtLp_, s * 2.0f * sine.sin01(xtCarPh_));        // speech inversion
                if (p_.exchange == kDigi) s = std::floor(s * 24.0f + 0.5f) * (1.0f / 24.0f);
            }
            xtSig_ = s * xtTalk_ * xtAmp_;
        }

        // ---- ring: ringing voltage in the exchange's cadence ----
        ringSig_ = 0.0f;
        float bellExc = 0.0f;
        if (p_.ring > 0.0f)
        {
            ringT_ += inv_ * ringSpeed_;
            const float segLen = cadence(p_.exchange, ringSeg_);
            if (ringT_ >= segLen) { ringT_ -= segLen; ringSeg_ = (ringSeg_ + 1) & 3; if (cadence(p_.exchange, ringSeg_) <= 0.0f) ringSeg_ = 0; }
            const float gateT = (ringSeg_ & 1) ? 0.0f : 1.0f;                  // even segments ring
            ringGate_ += gateSmooth_ * (gateT - ringGate_);
            ringPh_ += ringInc_; if (ringPh_ >= 1.0f) ringPh_ -= 1.0f;
            const float sv = sine.sin01(ringPh_);
            ringSig_ = softClip(sv * 1.5f) * ringGate_ * ringAmp_;
            const int half = sv >= 0.0f ? 1 : 0;                                // the clapper hits each gong per half cycle
            if (half != lastHalf_ && ringGate_ > 0.5f) bellExc += bellAmp_;
            lastHalf_ = half;
        }

        // ---- dial: pulse breaks (Step 10 pps, Xbar 20 pps) or touch tones (Digi) ----
        dialClick_ = 0.0f;
        dtmfSig_ = 0.0f;
        if (p_.dial > 0.0f)
        {
            if (--dialLeft_ <= 0) advanceDial(bellExc);
            dialGain_ += dialSmooth_ * (dialTarget_ - dialGain_);
            clickEnv_ *= clkDecay_;
            dialClick_ = clickEnv_ * clickNoise();
            if (dtmfOn_)
            {
                dtmfA_ += dtmfIncA_; if (dtmfA_ >= 1.0f) dtmfA_ -= 1.0f;
                dtmfB_ += dtmfIncB_; if (dtmfB_ >= 1.0f) dtmfB_ -= 1.0f;
                dtmfSig_ = (sine.sin01(dtmfA_) + sine.sin01(dtmfB_)) * 0.16f * p_.dial;
            }
        }
        else { dialGain_ = 1.0f; dialTarget_ = 1.0f; }

        // ---- the phone's bell (rung by Ring, tinkled by Dial) ----
        bellIn_ = bellExc;
        bellSig_ = 0.0f;
        if (p_.ring > 0.35f || p_.dial > 0.0f)
            bellSig_ = (bellAS_.bandpass(bellA_, bellIn_) + 0.7f * bellBS_.bandpass(bellB_, bellIn_)) * 0.9f;

        // ---- clatter: the exchange's own noise ----
        clatSig_ = 0.0f;
        if (p_.clatter > 0.0f) clatter(sine);
    }

    // Line input (before the line filters): ring, crosstalk, dial clicks and tones; the dial breaks the line.
    inline float lineIn(float v) const
    {
        return (v + ringSig_ + xtSig_ + dialClick_ + dtmfSig_) * (p_.dial > 0.0f ? dialGain_ : 1.0f) + bellSig_;
    }

    // After the line filters: the loading coils.
    inline float coil(int c, float v)
    {
        if (p_.coil <= 0.0f) return v;
        const float bump = coilS_[c].bandpass(coilCoef_, v) * coilPeak_;
        const float x = v + bump;
        return (fastTanh((x + coilBias_) * coilDrive_) - coilBiasOut_) * coilNorm_;
    }

    // After noise and hum, before the codec: clatter, wet cable.
    inline float beforeCodec(int c, float v)
    {
        v += clatSig_ * (c == 0 ? 1.0f : 0.92f);
        if (p_.exchange == kDigi && p_.clatter > 0.0f)
        {
            if (slipLeft_ > 0) v = held_[c];                                    // frame slip: the line freezes
            else held_[c] = v;
        }
        if (p_.wet > 0.0f)
        {
            if (c == 0) fryGain_ += fryRamp_ * (fryTarget_ - fryGain_);
            v = wetLp_[c].lp(v) * wetGain_ * fryGain_;
            if (crackRng_[c].uni() < crackP_) crackEnv_[c] = crackRng_[c].bi() * crackAmp_;
            v += crackEnv_[c];
            crackEnv_[c] *= crackDecay_;
        }
        return v;
    }

    inline void endFrame() { if (slipLeft_ > 0) --slipLeft_; }

    bool finite() const
    {
        return std::isfinite(xtSig_) && std::isfinite(bellSig_) && std::isfinite(clatSig_) && xtBpS_.finite() &&
               xtLpS_.finite() && bellAS_.finite() && bellBS_.finite() && clkS_.finite() && coilS_[0].finite() &&
               coilS_[1].finite() && std::isfinite(wetLp_[0].z) && std::isfinite(wetLp_[1].z) &&
               std::isfinite(xtDelay_) && std::isfinite(fryGain_) && std::isfinite(dialGain_);
    }

private:
    // Ringing cadences (seconds; even = ring, odd = silence, 0 = back to the start).
    static float cadence(int ex, int seg)
    {
        static const float kCad[3][4] = { { 2.0f, 4.0f, 0.0f, 0.0f },      // Step: 2 s ring, 4 s off
                                          { 0.4f, 0.2f, 0.4f, 2.0f },      // Xbar: double ring
                                          { 1.0f, 2.0f, 0.0f, 0.0f } };    // Digi: 1 s ring, 2 s off
        return kCad[ex][seg & 3];
    }

    inline float clickNoise() { return rng_.bi(); }

    void click(float amp, float& bellExc)
    {
        clickEnv_ = amp * (0.6f + 0.4f * rng_.uni());
        bellExc += 0.10f * p_.dial;                                         // the bell tinkles as the dial pulses
    }

    // The dial's state machine (per sample, branches only at its edges).
    void advanceDial(float& bellExc)
    {
        const bool digi = p_.exchange == kDigi;
        const float pps = p_.exchange == kXbar ? 20.0f : 10.0f;
        switch (dialState_)
        {
            case 0:     // idle: start a digit
            {
                if (digi)
                {
                    static const float kRow[4] = { 697.0f, 770.0f, 852.0f, 941.0f };
                    static const float kCol[3] = { 1209.0f, 1336.0f, 1477.0f };
                    dtmfIncA_ = kRow[rng_.next() % 4] * inv_;
                    dtmfIncB_ = kCol[rng_.next() % 3] * inv_;
                    dtmfOn_ = true;
                    dialState_ = 3;
                    dialLeft_ = (int)(0.075f * sr_);
                }
                else
                {
                    dialPulses_ = 1 + (int)(rng_.next() % 10);              // 1..10 pulses ("0" = 10)
                    dialState_ = 1;
                    dialTarget_ = 1.0f - dialDepth_;
                    dialLeft_ = (int)(0.6f / pps * sr_);
                    click(dialClickAmp_, bellExc);
                }
                break;
            }
            case 1:     // break -> make
                dialState_ = 2;
                dialTarget_ = 1.0f;
                dialLeft_ = (int)(0.4f / pps * sr_);
                click(dialClickAmp_ * 0.7f, bellExc);
                break;
            case 2:     // make -> next break, or the digit is done
                if (--dialPulses_ > 0)
                {
                    dialState_ = 1;
                    dialTarget_ = 1.0f - dialDepth_;
                    dialLeft_ = (int)(0.6f / pps * sr_);
                    click(dialClickAmp_, bellExc);
                }
                else idle();
                break;
            case 3:     // touch tone on -> off
                dtmfOn_ = false;
                dialState_ = 4;
                dialLeft_ = (int)(0.075f * sr_);
                break;
            default:    // touch tone gap -> next digit or a pause
                idle();
                break;
        }
        if (dialLeft_ < 1) dialLeft_ = 1;
    }

    void idle()
    {
        dialState_ = 0;
        dialTarget_ = 1.0f;
        const float k = p_.dial;
        float gap = (0.25f + 0.6f * rng_.uni()) * (1.0f + 9.0f * (1.0f - k) * (1.0f - k));
        if (p_.exchange == kDigi)
        {
            if (digitsLeft_ <= 0) digitsLeft_ = 3 + (int)(rng_.next() % 5);
            if (--digitsLeft_ > 0) gap = 0.0f;                              // touch tones come in quick runs
        }
        dialLeft_ = (int)(gap * sr_) + 1;
    }

    // The exchange's noise: Step ratchets + battery buzz, Xbar relay pairs + distant dial tone, Digi slips + hiss.
    inline void clatter(const SineTable& sine)
    {
        const int ex = p_.exchange;
        if (clatGap_ > 0) --clatGap_;
        else if (clatClicks_ > 0)
        {
            --clatClicks_;
            clickClat_ = (0.5f + 0.5f * rng_.uni());
            clatGap_ = ex == kStep ? (int)((0.035f + 0.05f * rng_.uni()) * sr_) : (int)((0.02f + 0.04f * rng_.uni()) * sr_);
        }
        else if (rng_.uni() < clatRate_)
        {
            if (ex == kStep) clatClicks_ = 3 + (int)(rng_.next() % 9);
            else if (ex == kXbar) clatClicks_ = 2;
            else { slipLeft_ = (int)((0.001f + 0.005f * rng_.uni()) * sr_); hissEnv_ = 1.0f; }
        }
        float s = 0.0f;
        if (clickClat_ > 1e-4f)
        {
            const float n = rng_.bi() * clickClat_;
            s += clkS_.bandpass(clkBp_, ex == kXbar ? n * 1.4f : n) * 1.6f + (ex == kStep ? 0.25f * clickClat_ : 0.0f);
            clickClat_ *= ex == kStep ? clkDecay_ : clkDecay_ * clkDecay_;
        }
        if (ex == kStep)
        {
            humPh_ += 50.0f * inv_; if (humPh_ >= 1.0f) humPh_ -= 1.0f;
            s += softClip(sine.sin01(humPh_) * 1.4f) * 0.035f;                 // battery buzz
        }
        else if (ex == kXbar)
        {
            if (--toneLeft_ <= 0) { toneT_ = rng_.uni() < 0.45f ? 1.0f : 0.0f; toneLeft_ = (int)((0.8f + 2.5f * rng_.uni()) * sr_); }
            toneGate_ += 0.0004f * (toneT_ - toneGate_);
            if (toneGate_ > 1e-3f)
            {
                tonePhA_ += 350.0f * inv_; if (tonePhA_ >= 1.0f) tonePhA_ -= 1.0f;
                tonePhB_ += 440.0f * inv_; if (tonePhB_ >= 1.0f) tonePhB_ -= 1.0f;
                s += (sine.sin01(tonePhA_) + sine.sin01(tonePhB_)) * 0.03f * toneGate_;   // somebody's dial tone
            }
        }
        else if (hissEnv_ > 1e-4f)
        {
            s += rng_.bi() * hissEnv_ * 0.12f;
            hissEnv_ *= 0.9993f;
        }
        clatSig_ = s * clatAmp_;
    }

    float sr_ = 44100.0f, inv_ = 1.0f / 44100.0f;
    BendParams p_;
    Rng rng_;

    // crosstalk
    DelayLine xt_;
    SvfCoef xtBp_, xtLp_;
    SvfState xtBpS_, xtLpS_;
    float xtDelay_ = 22050.0f, xtTarget_ = 22050.0f, xtTalk_ = 0.0f, xtTalkT_ = 1.0f, xtAmp_ = 0.0f, xtSig_ = 0.0f;
    float xtCarPh_ = 0.0f, xtCarInc_ = 0.075f, xtWander_ = 0.0f;
    int xtLeft_ = 0;

    // ring + bell
    float ringPh_ = 0.0f, ringInc_ = 0.0f, ringGate_ = 0.0f, ringT_ = 0.0f, ringSpeed_ = 1.0f, ringAmp_ = 0.0f, ringSig_ = 0.0f;
    int ringSeg_ = 0, lastHalf_ = 0;
    SvfCoef bellA_, bellB_;
    SvfState bellAS_, bellBS_;
    float bellAmp_ = 0.0f, bellIn_ = 0.0f, bellSig_ = 0.0f;

    // dial
    int dialState_ = 0, dialLeft_ = 1, dialPulses_ = 0, digitsLeft_ = 0;
    float dialGain_ = 1.0f, dialTarget_ = 1.0f, dialDepth_ = 0.0f, dialClickAmp_ = 0.0f, dialClick_ = 0.0f;
    float clickEnv_ = 0.0f, clkDecay_ = 0.98f;
    bool dtmfOn_ = false;
    float dtmfA_ = 0.0f, dtmfB_ = 0.0f, dtmfIncA_ = 0.0f, dtmfIncB_ = 0.0f, dtmfSig_ = 0.0f;

    // coil
    SvfCoef coilCoef_;
    SvfState coilS_[2];
    float coilDrive_ = 1.0f, coilBias_ = 0.0f, coilBiasOut_ = 0.0f, coilNorm_ = 1.0f, coilPeak_ = 0.0f;

    // wet cable
    OnePole wetLp_[2];
    Rng crackRng_[2];
    float wetGain_ = 1.0f, crackP_ = 0.0f, crackAmp_ = 0.0f, crackEnv_[2] = { 0.0f, 0.0f }, crackDecay_ = 0.9f;
    float fryRate_ = 0.0f, fryDepth_ = 0.0f, fryGain_ = 1.0f, fryTarget_ = 1.0f, fryRamp_ = 0.02f;
    int fryLeft_ = 0;

    // clatter
    SvfCoef clkBp_;
    SvfState clkS_;
    float clatAmp_ = 0.0f, clatRate_ = 0.0f, clickClat_ = 0.0f, clatSig_ = 0.0f, humPh_ = 0.0f;
    int clatLeft_ = 0, clatClicks_ = 0, clatGap_ = 0;
    float toneGate_ = 0.0f, toneT_ = 0.0f, tonePhA_ = 0.0f, tonePhB_ = 0.0f;
    int toneLeft_ = 0;
    int slipLeft_ = 0;
    float hissEnv_ = 0.0f, held_[2] = { 0.0f, 0.0f };

    // smoothing
    float gateSmooth_ = 0.01f, dialSmooth_ = 0.05f, talkSmooth_ = 0.0005f, delaySmooth_ = 0.0001f;
};

} // namespace lz

#endif // LINEZ_BEND_H
