// linez_dsp.h - DSP building blocks for Linez (formerly Expiriment Lines).
//
// SPDX-License-Identifier: MIT
//
// Everything here is allocation free after the plugin's constructor, uses no per-sample
// transcendental functions (tables and polynomials instead), and is cheap
// enough for the 32-bit MPCs (ARMv7 Cortex-A17 class).
//
// Third-party algorithms (all permissive):
//   * 90-degree phase-difference IIR pair: Olli Niemitalo, public domain
//     ("Hilbert transform 90-degree phase difference IIR filter").
//   * Polyphase half-band coefficient design: after Laurent de Soras' HIIR
//     (WTFPL), re-implemented here from the published formulas.
//   * TPT state-variable filter: Andrew Simper / Cytomic technical papers.

#ifndef LINEZ_DSP_H
#define LINEZ_DSP_H

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace lz {

constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

template <typename T> inline T clampv(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Wrap a phase in cycles to [0, 1).
inline float wrap01(float p) { return p - std::floor(p); }

// Pade tanh, |err| ~1e-3 in [-3, 3], hard +-1 beyond ~5.
inline float fastTanh(float x)
{
    if (x > 4.97f) return 1.0f;
    if (x < -4.97f) return -1.0f;
    const float x2 = x * x;
    const float a = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
    const float b = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + x2 * 28.0f));
    return a / b;
}

// Cubic soft clip, bounded to +-1 (reached at |x| = 1.5).
inline float softClip(float x)
{
    if (x >= 1.5f) return 1.0f;
    if (x <= -1.5f) return -1.0f;
    return x - (4.0f / 27.0f) * x * x * x;
}

// ---------------------------------------------------------------------------
// Sine table (phase in cycles). 2049 floats, linear interpolation.
// ---------------------------------------------------------------------------
class SineTable
{
public:
    static constexpr int N = 2048;
    SineTable()
    {
        for (int i = 0; i <= N; ++i) t_[i] = (float)std::sin(2.0 * 3.14159265358979323846 * (double)i / (double)N);
    }
    // p must be in [0, 1).
    float sin01(float p) const
    {
        const float x = p * (float)N;
        int i = (int)x;
        const float f = x - (float)i;
        i &= (N - 1);
        return t_[i] + f * (t_[i + 1] - t_[i]);
    }
    float sinAny(float p) const { return sin01(wrap01(p)); }
    float cosAny(float p) const { return sin01(wrap01(p + 0.25f)); }
private:
    float t_[N + 1];
};

// ---------------------------------------------------------------------------
// Small random generator (xorshift32).
// ---------------------------------------------------------------------------
struct Rng
{
    uint32_t s = 0x9E3779B9u;
    void seed(uint32_t v) { s = v ? v : 0x9E3779B9u; }
    uint32_t next() { uint32_t x = s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; s = x; return x; }
    float uni() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }            // [0, 1)
    float bi()  { return (float)(next() >> 8) * (2.0f / 16777216.0f) - 1.0f; }     // [-1, 1)
};

// ---------------------------------------------------------------------------
// One-pole low pass (y += a (x - y)); high pass is x - lp.
// ---------------------------------------------------------------------------
struct OnePole
{
    float a = 1.0f, z = 0.0f;
    void setHz(float hz, float sr)
    {
        hz = clampv(hz, 1.0f, 0.49f * sr);
        a = 1.0f - std::exp(-kTwoPi * hz / sr);
    }
    float lp(float x) { z += a * (x - z); return z; }
    float hp(float x) { z += a * (x - z); return x - z; }
    void reset() { z = 0.0f; }
};

// DC blocker: y = x - x1 + R y1.
struct DcBlock
{
    float r = 0.9995f, x1 = 0.0f, y1 = 0.0f;
    void setHz(float hz, float sr) { r = std::exp(-kTwoPi * hz / sr); }
    float process(float x) { const float y = x - x1 + r * y1; x1 = x; y1 = y; return y; }
    void reset() { x1 = y1 = 0.0f; }
};

// ---------------------------------------------------------------------------
// TPT state-variable filter with an explicit Q. Coefficients are shared
// between channels (SvfCoef), state is per channel (SvfState).
// ---------------------------------------------------------------------------
struct SvfCoef
{
    float k = 1.414f, a1 = 1.0f, a2 = 0.0f, a3 = 0.0f;
    void set(float hz, float q, float sr)
    {
        hz = clampv(hz, 5.0f, 0.47f * sr);
        q = clampv(q, 0.3f, 30.0f);
        const float g = std::tan(kPi * hz / sr);
        k = 1.0f / q;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
};

struct SvfState
{
    float ic1 = 0.0f, ic2 = 0.0f;
    inline void tick(const SvfCoef& c, float x, float& lp, float& bp, float& hp)
    {
        const float v3 = x - ic2;
        const float v1 = c.a1 * ic1 + c.a2 * v3;
        const float v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        lp = v2; bp = v1; hp = x - c.k * v1 - v2;
    }
    inline float lowpass(const SvfCoef& c, float x)  { float lp, bp, hp; tick(c, x, lp, bp, hp); return lp; }
    inline float highpass(const SvfCoef& c, float x) { float lp, bp, hp; tick(c, x, lp, bp, hp); return hp; }
    inline float bandpass(const SvfCoef& c, float x) { float lp, bp, hp; tick(c, x, lp, bp, hp); return bp; }
    void reset() { ic1 = ic2 = 0.0f; }
    bool finite() const { return std::isfinite(ic1) && std::isfinite(ic2); }
};

// ---------------------------------------------------------------------------
// Analytic signal: two chains of four 2nd-order allpasses whose outputs are
// ~90 degrees apart from ~15 Hz to ~20 kHz at 44.1 kHz.
// Coefficients: Olli Niemitalo (public domain).
// ---------------------------------------------------------------------------
class Hilbert
{
public:
    Hilbert()
    {
        static const float kA[4] = {0.6923878f, 0.9360654322959f, 0.9882295226860f, 0.9987488452737f};
        static const float kB[4] = {0.4021921162426f, 0.8561710882420f, 0.9722909545651f, 0.9952884791278f};
        for (int i = 0; i < 4; ++i) { ca_[i] = kA[i] * kA[i]; cb_[i] = kB[i] * kB[i]; }
        reset();
    }
    void reset()
    {
        std::memset(xa_, 0, sizeof(xa_)); std::memset(ya_, 0, sizeof(ya_));
        std::memset(xb_, 0, sizeof(xb_)); std::memset(yb_, 0, sizeof(yb_));
        delayedI_ = 0.0f;
    }
    // I = in-phase (allpassed original), Q = quadrature (+90 degrees).
    inline void process(float x, float& I, float& Q)
    {
        float a = x, b = x;
        for (int s = 0; s < 4; ++s)
        {
            // y[n] = c (x[n] + y[n-2]) - x[n-2]
            const float ya = ca_[s] * (a + ya_[s][1]) - xa_[s][1];
            xa_[s][1] = xa_[s][0]; xa_[s][0] = a;
            ya_[s][1] = ya_[s][0]; ya_[s][0] = ya;
            a = ya;
            const float yb = cb_[s] * (b + yb_[s][1]) - xb_[s][1];
            xb_[s][1] = xb_[s][0]; xb_[s][0] = b;
            yb_[s][1] = yb_[s][0]; yb_[s][0] = yb;
            b = yb;
        }
        I = delayedI_;      // chain A is taken one sample late
        delayedI_ = a;
        Q = b;
    }
private:
    float ca_[4], cb_[4];
    float xa_[4][2], ya_[4][2], xb_[4][2], yb_[4][2];
    float delayedI_ = 0.0f;
};

// ---------------------------------------------------------------------------
// 2x polyphase IIR half-band up/down sampler (for the distortion stage).
// ---------------------------------------------------------------------------
constexpr int kHalfbandCoefs = 6;

struct HalfbandDesign
{
    float c[kHalfbandCoefs];
    explicit HalfbandDesign(double transition = 0.08)
    {
        double k, q;
        transitionParam(k, q, transition);
        const int order = kHalfbandCoefs * 2 + 1;
        for (int i = 0; i < kHalfbandCoefs; ++i) c[i] = (float)coef(i, k, q, order);
    }
private:
    static void transitionParam(double& k, double& q, double transition)
    {
        k = std::tan((1.0 - transition * 2.0) * 3.14159265358979323846 / 4.0);
        k *= k;
        const double kksqrt = std::pow(1.0 - k * k, 0.25);
        const double e = 0.5 * (1.0 - kksqrt) / (1.0 + kksqrt);
        const double e2 = e * e, e4 = e2 * e2;
        q = e * (1.0 + e4 * (2.0 + e4 * (15.0 + 150.0 * e4)));
    }
    static double accNum(double q, int order, int c)
    {
        double acc = 0.0, term; int i = 0, j = 1;
        do {
            term = std::pow(q, (double)(i * (i + 1))) * std::sin((double)(i * 2 + 1) * c * 3.14159265358979323846 / order) * j;
            acc += term; j = -j; ++i;
        } while (std::fabs(term) > 1e-100 && i < 64);
        return acc;
    }
    static double accDen(double q, int order, int c)
    {
        double acc = 0.0, term; int i = 1, j = -1;
        do {
            term = std::pow(q, (double)(i * i)) * std::cos((double)(i * 2) * c * 3.14159265358979323846 / order) * j;
            acc += term; j = -j; ++i;
        } while (std::fabs(term) > 1e-100 && i < 64);
        return acc;
    }
    static double coef(int index, double k, double q, int order)
    {
        const int c = index + 1;
        const double num = accNum(q, order, c) * std::pow(q, 0.25);
        const double den = accDen(q, order, c) + 0.5;
        const double ww = num / den, wwsq = ww * ww;
        const double x = std::sqrt((1.0 - wwsq * k) * (1.0 - wwsq / k)) / (1.0 + wwsq);
        return (1.0 - x) / (1.0 + x);
    }
};

class Upsampler2x
{
public:
    void setCoefs(const float* c) { std::memcpy(c_, c, sizeof(c_)); }
    void reset() { std::memset(x_, 0, sizeof(x_)); std::memset(y_, 0, sizeof(y_)); }
    inline void process(float in, float& out0, float& out1)
    {
        float even = in, odd = in;
        for (int i = 0; i < kHalfbandCoefs; i += 2)
        {
            const float t0 = (even - y_[i]) * c_[i] + x_[i];
            x_[i] = even; y_[i] = t0; even = t0;
            const float t1 = (odd - y_[i + 1]) * c_[i + 1] + x_[i + 1];
            x_[i + 1] = odd; y_[i + 1] = t1; odd = t1;
        }
        out0 = even; out1 = odd;
    }
private:
    float c_[kHalfbandCoefs] = {0};
    float x_[kHalfbandCoefs] = {0};
    float y_[kHalfbandCoefs] = {0};
};

class Downsampler2x
{
public:
    void setCoefs(const float* c) { std::memcpy(c_, c, sizeof(c_)); }
    void reset() { std::memset(x_, 0, sizeof(x_)); std::memset(y_, 0, sizeof(y_)); }
    inline float process(float in0, float in1)
    {
        float s0 = in1, s1 = in0;
        for (int i = 0; i < kHalfbandCoefs; i += 2)
        {
            const float t0 = (s0 - y_[i]) * c_[i] + x_[i];
            x_[i] = s0; y_[i] = t0; s0 = t0;
            const float t1 = (s1 - y_[i + 1]) * c_[i + 1] + x_[i + 1];
            x_[i + 1] = s1; y_[i + 1] = t1; s1 = t1;
        }
        return 0.5f * (s0 + s1);
    }
private:
    float c_[kHalfbandCoefs] = {0};
    float x_[kHalfbandCoefs] = {0};
    float y_[kHalfbandCoefs] = {0};
};

// ---------------------------------------------------------------------------
// Fractional delay line (linear interpolation).
//
// 1.1.0 (crash hardening): allocate() is called ONCE, from the plugin's
// constructor, for the highest sample rate supported (96 kHz). Nothing ever
// reallocates the buffer (1.0.0 reallocated it in prepare(), on the UI thread,
// while process() could be reading it on the audio thread).
//
// reset() is O(1): it does not clear the buffer. It forgets how many samples
// were written, and read() returns 0 for anything older than that, which is
// exactly what a zero-filled buffer would return. So a reset on the audio
// thread costs nothing, and a cleared line reads identically to 1.0.0's.
// ---------------------------------------------------------------------------
class DelayLine
{
public:
    void allocate(int minSamples)          // constructor only
    {
        int n = 1;
        while (n < minSamples + 4) n <<= 1;
        buf_.assign((size_t)n, 0.0f);
        mask_ = n - 1;
        w_ = 0;
        filled_ = 0;
    }
    void reset() { w_ = 0; filled_ = 0; }
    int capacity() const { return mask_ - 2; }
    inline void write(float x)
    {
        buf_[(size_t)w_] = x;
        w_ = (w_ + 1) & mask_;
        if (filled_ < mask_) ++filled_;
    }
    // delay >= 1 sample: delay 1 returns the most recent write.
    inline float read(float delay) const
    {
        if (mask_ < 4) return 0.0f;                                   // never allocated
        float d = delay;
        if (!(d >= 1.0f)) d = 1.0f;                                   // also catches NaN
        else if (d > (float)(mask_ - 2)) d = (float)(mask_ - 2);
        const int di = (int)d;
        const float f = d - (float)di;
        const int i0 = (w_ - di) & mask_;
        const int i1 = (i0 - 1) & mask_;
        const float a = di <= filled_ ? buf_[(size_t)i0] : 0.0f;      // written since the last reset?
        const float b = di + 1 <= filled_ ? buf_[(size_t)i1] : 0.0f;
        return a + f * (b - a);
    }
private:
    std::vector<float> buf_;
    int mask_ = 0, w_ = 0, filled_ = 0;
};

// ---------------------------------------------------------------------------
// Telephone codec / digital line: sample-and-hold decimation + companded or
// linear quantisation. Mode 0 = off.
// ---------------------------------------------------------------------------
class Codec
{
public:
    void setMode(int mode, float sr)
    {
        mode_ = mode;
        float rate = 8000.0f; bits_ = 8;
        if (mode == 1) { rate = 8000.0f; bits_ = 8; }      // mu-law, 8 kHz
        else if (mode == 2) { rate = 6000.0f; bits_ = 6; } // linear 6-bit
        else if (mode == 3) { rate = 4000.0f; bits_ = 4; } // linear 4-bit
        inc_ = clampv(rate / sr, 0.0f, 1.0f);
        steps_ = (float)((1 << (bits_ - 1)) - 1);
    }
    void reset() { phase_ = 1.0f; held_ = 0.0f; }
    inline float process(float x)
    {
        if (mode_ == 0) return x;
        phase_ += inc_;
        if (phase_ >= 1.0f)
        {
            phase_ -= 1.0f;
            held_ = quantise(clampv(x, -1.0f, 1.0f));
        }
        return held_;
    }
private:
    float quantise(float x) const
    {
        if (mode_ == 1)
        {
            // mu-law (mu = 255) compand, 8-bit, expand. Runs at 8 kHz only.
            const float mu = 255.0f;
            const float s = x < 0.0f ? -1.0f : 1.0f;
            float c = std::log1p(mu * std::fabs(x)) / std::log1p(mu);
            c = std::floor(c * steps_ + 0.5f) / steps_;
            return s * (std::expm1(c * std::log1p(mu)) / mu);
        }
        return std::floor(x * steps_ + 0.5f) / steps_;
    }
    int mode_ = 0, bits_ = 8;
    float inc_ = 0.18f, steps_ = 127.0f, phase_ = 1.0f, held_ = 0.0f;
};

// ---------------------------------------------------------------------------
// Stereo-linked "limiter emulation": fast peak follower + gentle soft knee.
// ---------------------------------------------------------------------------
class Limiter
{
public:
    void prepare(float sr)
    {
        att_ = 1.0f - std::exp(-1.0f / (0.0004f * sr));
        rel_ = 1.0f - std::exp(-1.0f / (0.120f * sr));
    }
    void reset() { env_ = 0.0f; }
    inline float gain(float peak)
    {
        const float k = peak > env_ ? att_ : rel_;
        env_ += k * (peak - env_);
        return env_ > kThresh ? kThresh / env_ : 1.0f;
    }
    // Final safety stage: transparent below 0.9, smooth to +-1.
    static inline float knee(float x)
    {
        const float a = std::fabs(x);
        if (a <= 0.9f) return x;
        const float over = (a - 0.9f) * 10.0f;               // 0.. in units of the 0.1 headroom
        const float y = 0.9f + 0.1f * fastTanh(over);
        return x < 0.0f ? -y : y;
    }
    float reduction() const { return env_ > kThresh ? kThresh / env_ : 1.0f; }
private:
    static constexpr float kThresh = 0.84f;                   // about -1.5 dBFS
    float att_ = 0.05f, rel_ = 0.0002f, env_ = 0.0f;
};

} // namespace lz

#endif // LINEZ_DSP_H
