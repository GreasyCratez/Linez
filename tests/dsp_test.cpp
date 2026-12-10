// dsp_test.cpp - offline checks and demo renders for Linez (formerly Expiriment Lines).
//
// Run by tools/run_tests.py (and so by tools/build_all.py). By hand, from the plugin folder:
//   c++ -std=c++17 -O2 -I../../framework -Isrc tests/dsp_test.cpp -o build/dsp_test && build/dsp_test build/demos
//
// 1.1.0 adds: the deferred prepare/reset (crash hardening), the finite tail, the non-finite self-heal, the BENT page
// (Bend down = bit-identical to the stock plugin; every bend audible; everything bent at once stays finite).
//
// Not part of the plugin binary (build.py only compiles src/*.cpp).

#include "../src/Linez.cpp"

#include <chrono>
#include <cstring>
#include <limits>
#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("  PASS  "); std::printf(__VA_ARGS__); std::printf("\n"); } \
                              else { std::printf("  FAIL  "); std::printf(__VA_ARGS__); std::printf("\n"); ++g_fail; } } while (0)

static const double SR = 44100.0;

struct Host
{
    Linez p;
    explicit Host(int block = 128)
    {
        p.internalSetSampleRate(SR);
        p.internalSetBlockSize(block);
        p.internalResume();
    }
    // Process stereo buffers in place, in blocks of `block` frames.
    void run(std::vector<float>& L, std::vector<float>& R, int block = 128)
    {
        const size_t n = L.size();
        for (size_t s = 0; s < n; s += (size_t)block)
        {
            const int len = (int)std::min((size_t)block, n - s);
            float* io[2] = { L.data() + s, R.data() + s };
            p.internalProcess(io, io, len);
        }
    }
};

static double goertzel(const std::vector<float>& x, size_t from, double hz)
{
    const double w = 2.0 * 3.14159265358979 * hz / SR, c = 2.0 * std::cos(w);
    double s1 = 0, s2 = 0;
    for (size_t i = from; i < x.size(); ++i) { const double s0 = x[i] + c * s1 - s2; s2 = s1; s1 = s0; }
    const double n = (double)(x.size() - from);
    return std::sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / (n * 0.5);
}

static double rms(const std::vector<float>& x, size_t from = 0)
{
    double a = 0; for (size_t i = from; i < x.size(); ++i) a += (double)x[i] * x[i];
    return std::sqrt(a / (double)std::max<size_t>(1, x.size() - from));
}

static float peak(const std::vector<float>& x)
{
    float m = 0; for (float v : x) m = std::max(m, std::fabs(v)); return m;
}

static void writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::printf("  (could not write %s)\n", path.c_str()); return; }
    const uint32_t n = (uint32_t)L.size(), dataBytes = n * 4;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataBytes); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32((uint32_t)SR); u32((uint32_t)SR * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(dataBytes);
    for (uint32_t i = 0; i < n; ++i)
    {
        const int16_t a = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, L[i])) * 32767.0f);
        const int16_t b = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, R[i])) * 32767.0f);
        std::fwrite(&a, 2, 1, f); std::fwrite(&b, 2, 1, f);
    }
    std::fclose(f);
}

// A small test groove: kick, hats, and a two-note pluck line at 120 BPM.
static void makeGroove(std::vector<float>& L, std::vector<float>& R, double seconds)
{
    const size_t n = (size_t)(seconds * SR);
    L.assign(n, 0.0f); R.assign(n, 0.0f);
    lz::Rng rng; rng.seed(77);
    const double beat = 0.5;   // 120 BPM
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double)i / SR;
        const double tb = std::fmod(t, beat);
        const double t8 = std::fmod(t, beat * 0.5);
        double kick = std::sin(2 * 3.14159265 * (50 + 120 * std::exp(-tb * 30)) * tb) * std::exp(-tb * 9);
        double hat = rng.bi() * std::exp(-t8 * 60) * 0.25;
        const int bar16 = (int)(t / (beat * 0.25));
        const double tp = std::fmod(t, beat * 0.25);
        const double f = (bar16 % 8 < 4) ? 110.0 : 146.83;
        double pluck = (std::sin(2 * 3.14159265 * f * t) + 0.5 * std::sin(4 * 3.14159265 * f * t)) * std::exp(-tp * 14) * 0.35;
        const float s = (float)(0.5 * kick + hat + pluck) * 0.6f;
        L[i] = s; R[i] = s;
    }
}

int main(int argc, char** argv)
{
    const std::string demoDir = argc > 1 ? argv[1] : "";

    std::printf("Half-band design\n");
    {
        lz::HalfbandDesign hb(0.08);
        std::printf("  coefs:");
        for (int i = 0; i < lz::kHalfbandCoefs; ++i) std::printf(" %.6f", (double)hb.c[i]);
        std::printf("\n");
        auto downGain = [&](double hz2x) {
            lz::Downsampler2x d; d.setCoefs(hb.c); d.reset();
            std::vector<float> out;
            for (int i = 0; i < 88200; ++i)
            {
                const float a = (float)std::sin(2 * 3.14159265358979 * hz2x * (2 * i) / (2 * SR));
                const float b = (float)std::sin(2 * 3.14159265358979 * hz2x * (2 * i + 1) / (2 * SR));
                out.push_back(d.process(a, b));
            }
            return rms(out, 8000) * std::sqrt(2.0);
        };
        const double pass = downGain(5000.0), stop = downGain(30000.0), stop2 = downGain(40000.0);
        CHECK(std::fabs(pass - 1.0) < 0.01, "downsampler passband 5 kHz gain %.4f", pass);
        CHECK(20 * std::log10(stop) < -50.0, "downsampler rejects 30 kHz: %.1f dB", 20 * std::log10(stop));
        CHECK(20 * std::log10(stop2) < -50.0, "downsampler rejects 40 kHz: %.1f dB", 20 * std::log10(stop2));
        lz::Upsampler2x u; u.setCoefs(hb.c); lz::Downsampler2x d; d.setCoefs(hb.c);
        std::vector<float> out;
        for (int i = 0; i < 44100; ++i)
        {
            float a, b; u.process((float)std::sin(2 * 3.14159265358979 * 1000.0 * i / SR), a, b);
            out.push_back(d.process(a, b));
        }
        const double g = rms(out, 4000) * std::sqrt(2.0);
        CHECK(std::fabs(g - 1.0) < 0.01, "up->down round trip at 1 kHz gain %.4f", g);
    }

    std::printf("Frequency shifter\n");
    for (int dir = 0; dir < 2; ++dir)
    {
        Host h;
        h.p.setProgram(0);
        h.p.set(kLine, 4); h.p.set(kJitterDeg, 0); h.p.set(k2nd, 0); h.p.set(k3rd, 0); h.p.set(kNoise, 0);
        h.p.set(kLimiter, 0); h.p.set(kShiftDir, (float)dir); h.p.set(kShiftHz, 100.0f); h.p.set(kMix, 100);
        h.p.internalResume();
        std::vector<float> L(88200), R(88200);
        for (size_t i = 0; i < L.size(); ++i) L[i] = R[i] = 0.25f * (float)std::sin(2 * 3.14159265358979 * 1000.0 * i / SR);
        h.run(L, R);
        const double up = goertzel(L, 22050, 1100.0), dn = goertzel(L, 22050, 900.0), orig = goertzel(L, 22050, 1000.0);
        const bool ok = dir == 1 ? (up > 20 * dn && up > 20 * orig) : (dn > 20 * up && dn > 20 * orig);
        CHECK(ok, "shift %s 100 Hz: 1100 Hz %.4f, 900 Hz %.4f, 1000 Hz %.4f", dir ? "Up" : "Down", up, dn, orig);
    }

    std::printf("Silence and transparency\n");
    {
        Host h; h.p.setProgram(0); h.p.internalResume();
        std::vector<float> L(44100, 0.0f), R(44100, 0.0f);
        h.run(L, R);
        CHECK(peak(L) < 1e-6f && peak(R) < 1e-6f, "program 0 passes silence (peak %.2e)", (double)std::max(peak(L), peak(R)));

        Host t; t.p.set(kMix, 0); t.p.set(kLimiter, 0); t.p.internalResume();
        std::vector<float> A(44100), B(44100), ref(44100);
        for (size_t i = 0; i < A.size(); ++i) A[i] = B[i] = ref[i] = 0.5f * (float)std::sin(2 * 3.14159265358979 * 440.0 * i / SR);
        t.run(A, B);
        float err = 0; for (size_t i = 0; i < A.size(); ++i) err = std::max(err, std::fabs(A[i] - ref[i]));
        CHECK(err < 1e-5f, "Mix 0 %% is a clean bypass (max err %.2e)", (double)err);
    }

    std::printf("Parameter 0 nudge (MPC prepare quirk)\n");
    {
        Host h; h.p.setProgram(0); h.p.internalResume();
        std::vector<float> L(4410, 0.1f), R(4410, 0.1f);
        h.p.setNormalised(0, 1.0f); h.p.setNormalised(0, h.p.param(0).toNormalised(0.0f));
        h.run(L, R);
        CHECK(peak(L) < 0.5f, "output stays sane after the nudge (peak %.3f)", (double)peak(L));
    }

    std::printf("Fuzz: random parameters, random block sizes, noise input\n");
    {
        lz::Rng rng; rng.seed(4242);
        int bad = 0; float worst = 0.0f;
        for (int trial = 0; trial < 60; ++trial)
        {
            Host h(512);
            for (int k = 0; k < kNumParams; ++k) h.p.setNormalised(k, rng.uni());
            if (trial % 3 == 0) { h.p.set(kFeedback, 150); h.p.set(kHpQ, 10); h.p.set(kLpQ, 10); }
            h.p.internalResume();
            std::vector<float> L(44100), R(44100);
            for (size_t i = 0; i < L.size(); ++i) { L[i] = rng.bi() * 0.9f; R[i] = rng.bi() * 0.9f; }
            size_t s = 0;
            while (s < L.size())
            {
                const int len = (int)std::min<size_t>(1 + (rng.next() % 512), L.size() - s);
                float* io[2] = { L.data() + s, R.data() + s };
                if (rng.uni() < 0.05f) h.p.setNormalised((int)(rng.next() % kNumParams), rng.uni());
                h.p.internalProcess(io, io, len);
                s += (size_t)len;
            }
            for (size_t i = 0; i < L.size(); ++i)
            {
                if (!std::isfinite(L[i]) || !std::isfinite(R[i])) { ++bad; break; }
                worst = std::max(worst, std::max(std::fabs(L[i]), std::fabs(R[i])));
            }
        }
        CHECK(bad == 0, "no non-finite output in 60 random patches");
        CHECK(worst < 16.0f, "output bounded (worst peak %.2f, includes +12 dB output and unlimited dry)", (double)worst);
    }

    std::printf("In-place vs separate buffers\n");
    {
        Host a, b;
        a.p.setProgram(2); a.p.internalResume(); b.p.setProgram(2); b.p.internalResume();
        std::vector<float> L(8192), R(8192);
        for (size_t i = 0; i < L.size(); ++i) { L[i] = 0.3f * (float)std::sin(i * 0.05); R[i] = 0.3f * (float)std::sin(i * 0.031); }
        std::vector<float> L2 = L, R2 = R, oL(L.size()), oR(L.size());
        for (size_t s = 0; s < L.size(); s += 128)
        {
            float* io[2] = { L.data() + s, R.data() + s };
            a.p.internalProcess(io, io, 128);
            float* in[2] = { L2.data() + s, R2.data() + s };
            float* out[2] = { oL.data() + s, oR.data() + s };
            b.p.internalProcess(in, out, 128);
        }
        float d = 0; for (size_t i = 0; i < L.size(); ++i) d = std::max(d, std::fabs(L[i] - oL[i]) + std::fabs(R[i] - oR[i]));
        CHECK(d < 1e-6f, "identical output in place (max diff %.2e)", (double)d);
    }

    std::printf("Feedback synth: no input\n");
    {
        Host h; h.p.setProgram(7); h.p.internalResume();
        std::vector<float> L(44100 * 4, 0.0f), R(44100 * 4, 0.0f);
        h.run(L, R);
        const double r = rms(L, 44100);
        CHECK(r > 0.01 && peak(L) <= 1.0f, "'Dead Air Drone' self-oscillates with no input (rms %.3f, peak %.3f)", r, (double)peak(L));
    }

    std::printf("Crash hardening (1.1.0): deferred prepare / reset, finite tail\n");
    {
        Host h;
        std::vector<float> L(4410, 0.1f), R(4410, 0.1f);
        h.run(L, R);
        CHECK(h.p.runningSampleRate() == 44100.0f, "runs at 44.1 kHz after the first block (%.0f)", (double)h.p.runningSampleRate());
        // what the MPC's UI thread may do while audio runs: only notes are left, nothing changes until the next block
        h.p.prepare(48000.0, 256);
        h.p.reset();
        CHECK(h.p.runningSampleRate() == 44100.0f, "prepare() + reset() from another thread leave the DSP alone until the next block (rate still %.0f)", (double)h.p.runningSampleRate());
        h.run(L, R);
        CHECK(h.p.runningSampleRate() == 48000.0f, "the audio thread picked up the new rate (%.0f)", (double)h.p.runningSampleRate());
        h.p.prepare(96000.0, 512); h.run(L, R);
        h.p.prepare(44100.0, 128); h.run(L, R);
        CHECK(h.p.runningSampleRate() == 44100.0f, "back to 44.1 kHz (%.0f)", (double)h.p.runningSampleRate());
        h.p.prepare(0.0, 0); h.run(L, R);
        CHECK(h.p.runningSampleRate() == 44100.0f, "a nonsense rate falls back to 44.1 kHz (%.0f)", (double)h.p.runningSampleRate());
        CHECK(h.p.info().tailSamples == 4 * 44100, "finite tail reported: %d samples", h.p.info().tailSamples);

        // the longest loop delay at 96 kHz fits the buffers sized in the constructor (no reallocation)
        Host k; k.p.setProgram(5); k.p.set(kLoopDiv, 0); k.p.set(kLoopDelay, 1000); k.p.set(kFeedback, 120);
        k.p.prepare(96000.0, 512);
        std::vector<float> A(96000), B(96000);
        for (size_t i = 0; i < A.size(); ++i) A[i] = B[i] = 0.3f * (float)std::sin(i * 0.02);
        k.run(A, B, 512);
        bool fin = true; for (size_t i = 0; i < A.size(); ++i) fin = fin && std::isfinite(A[i]) && std::fabs(A[i]) < 4.0f;
        CHECK(fin, "96 kHz, 1 s loop delay, 120 %% feedback: finite and bounded");
    }

    std::printf("Self-heal: NaN / Inf from the host never reach the output or the loop memory\n");
    {
        Host h; h.p.setProgram(5); h.p.set(kFeedback, 110); h.p.internalResume();
        std::vector<float> L(44100), R(44100);
        for (size_t i = 0; i < L.size(); ++i) L[i] = R[i] = 0.3f * (float)std::sin(i * 0.031);
        L[2000] = std::numeric_limits<float>::quiet_NaN(); R[2000] = std::numeric_limits<float>::infinity();
        L[9000] = -std::numeric_limits<float>::infinity();
        h.run(L, R);
        bool fin = true; for (size_t i = 0; i < L.size(); ++i) fin = fin && std::isfinite(L[i]) && std::isfinite(R[i]);
        CHECK(fin, "no NaN / Inf in the output");
        CHECK(h.p.heals() >= 1, "healed itself %d time(s)", h.p.heals());
        const double r = rms(L, 30000);
        CHECK(r > 0.01 && r < 2.0, "plays normally again afterwards (rms %.3f)", r);
        const int before = h.p.heals();
        std::vector<float> A(44100), B(44100);
        for (size_t i = 0; i < A.size(); ++i) A[i] = B[i] = 0.3f * (float)std::sin(i * 0.031);
        h.run(A, B);
        CHECK(h.p.heals() == before, "no further heals on clean input (%d)", h.p.heals() - before);
    }

    std::printf("BENT (1.1.0): Bend down = the stock plugin, bit for bit\n");
    {
        lz::Rng rng; rng.seed(99);
        int diffs = 0, cases = 0;
        const int blocks[3] = { 32, 128, 512 };
        for (int prog = 0; prog < 8; ++prog)
            for (int bk = 0; bk < 3; ++bk)
            {
                Host a(blocks[bk]), b(blocks[bk]);
                a.p.setProgram(prog); b.p.setProgram(prog);
                // b: every bend knob and the exchange moved, Bend still down
                for (int k = kBXtalk; k <= kBExchange; ++k) b.p.setNormalised(k, 0.2f + 0.8f * rng.uni());
                a.p.internalResume(); b.p.internalResume();
                std::vector<float> L1, R1; makeGroove(L1, R1, 3.0);
                std::vector<float> L2 = L1, R2 = R1;
                a.run(L1, R1, blocks[bk]);
                // move the bend knobs while audio runs too
                for (size_t s0 = 0; s0 < L2.size(); s0 += (size_t)blocks[bk])
                {
                    if ((s0 / (size_t)blocks[bk]) % 50 == 0) b.p.setNormalised(kBXtalk + (int)(rng.next() % 7), rng.uni());
                    const int len = (int)std::min((size_t)blocks[bk], L2.size() - s0);
                    float* io[2] = { L2.data() + s0, R2.data() + s0 };
                    b.p.internalProcess(io, io, len);
                }
                ++cases;
                for (size_t i = 0; i < L1.size(); ++i)
                    if (std::memcmp(&L1[i], &L2[i], 4) != 0 || std::memcmp(&R1[i], &R2[i], 4) != 0) { ++diffs; break; }
            }
        CHECK(diffs == 0, "bend knobs moved with Bend down: %d of %d renders differ (programs 0-7, blocks 32/128/512)", diffs, cases);
    }

    std::printf("BENT: every bend is audible, in every exchange\n");
    {
        const int knobs[6] = { kBXtalk, kBWet, kBRing, kBDial, kBCoil, kBClatter };
        const char* names[6] = { "Crosstalk", "Wet Cable", "Ring", "Dial", "Coil", "Clatter" };
        const char* exNames[3] = { "Step", "Xbar", "Digi" };
        for (int ex = 0; ex < 3; ++ex)
        {
            Host ref; ref.p.setProgram(0); ref.p.set(kBBend, 1); ref.p.set(kBExchange, (float)ex); ref.p.internalResume();
            std::vector<float> L0, R0; makeGroove(L0, R0, 3.0);
            ref.run(L0, R0);
            for (int k = 0; k < 6; ++k)
            {
                Host h; h.p.setProgram(0); h.p.set(kBBend, 1); h.p.set(kBExchange, (float)ex); h.p.set(knobs[k], 100); h.p.internalResume();
                std::vector<float> L, R; makeGroove(L, R, 3.0);
                h.run(L, R);
                double d = 0; bool fin = true;
                for (size_t i = 0; i < L.size(); ++i) { d += std::fabs(L[i] - L0[i]); fin = fin && std::isfinite(L[i]); }
                d /= (double)L.size();
                CHECK(d > 2e-3 && fin, "%-9s at 100 %% (%s): mean difference %.4f", names[k], exNames[ex], d);
            }
        }
        // with Bend up and every bend at 0, nothing audible happens
        Host a, b; a.p.setProgram(0); b.p.setProgram(0); b.p.set(kBBend, 1); a.p.internalResume(); b.p.internalResume();
        std::vector<float> L1, R1; makeGroove(L1, R1, 2.0);
        std::vector<float> L2 = L1, R2 = R1;
        a.run(L1, R1); b.run(L2, R2);
        float md = 0; for (size_t i = 0; i < L1.size(); ++i) md = std::max(md, std::fabs(L1[i] - L2[i]));
        CHECK(md < 1e-6f, "Bend up with every bend at 0 sounds stock (max diff %.2e)", (double)md);
    }

    std::printf("BENT: everything bent at once stays finite and bounded\n");
    {
        lz::Rng rng; rng.seed(1234);
        int bad = 0; float worst = 0.0f;
        for (int prog = 0; prog < 13; ++prog)
            for (int ex = 0; ex < 3; ++ex)
            {
                Host h(256); h.p.setProgram(prog);
                h.p.set(kBBend, 1); h.p.set(kBExchange, (float)ex);
                for (int k = kBXtalk; k <= kBClatter; ++k) h.p.set(k, 100);
                h.p.set(kFeedback, 150); h.p.internalResume();
                std::vector<float> L(44100 * 2), R(44100 * 2);
                for (size_t i = 0; i < L.size(); ++i) { L[i] = rng.bi() * 0.7f; R[i] = rng.bi() * 0.7f; }
                h.run(L, R, 256);
                for (size_t i = 0; i < L.size(); ++i)
                {
                    if (!std::isfinite(L[i]) || !std::isfinite(R[i])) { ++bad; break; }
                    worst = std::max(worst, std::max(std::fabs(L[i]), std::fabs(R[i])));
                }
            }
        CHECK(bad == 0, "no non-finite output (13 programs x 3 exchanges, all bends at 100 %%, feedback 150 %%)");
        CHECK(worst < 16.0f, "output bounded (worst peak %.2f)", (double)worst);
    }

    std::printf("Programs: levels against the dry groove\n");
    {
        std::vector<float> dL, dR; makeGroove(dL, dR, 6.0);
        const double dry = rms(dL, 44100);
        Host names;
        for (int prog = 0; prog < names.p.numPrograms(); ++prog)
        {
            Host h; h.p.setProgram(prog); h.p.internalResume();
            std::vector<float> L, R; makeGroove(L, R, 6.0);
            h.run(L, R);
            const double r = rms(L, 44100);
            const double db = 20.0 * std::log10(std::max(1e-9, r / dry));
            std::printf("  INFO  %2d %-22s %+5.1f dB against dry, peak %.2f\n", prog, names.p.programName(prog), db, (double)peak(L));
            CHECK(db > -12.0 && db < 8.0 && peak(L) <= 1.0f, "program %d level in range (%+.1f dB)", prog, db);
        }
    }

    std::printf("CPU (this computer; the 32-bit MPC is roughly 10-30x slower)\n");
    {
        struct Case { const char* name; int prog; bool everything; };
        const Case cases[] = { {"Telephone (program 0)", 0, false}, {"Acid Parrots", 2, false}, {"everything on + 2x OS", 2, true},
                               {"Bent: Digital Ghosts", 12, false}, {"everything + every bend", 12, true} };
        for (const Case& cs : cases)
        {
            Host h; h.p.setProgram(cs.prog);
            if (cs.everything)
            {
                h.p.set(kOversample, 1); h.p.set(kCodec, 1); h.p.set(kHum, 50); h.p.set(kNoise, 50); h.p.set(kDiodeDrift, 1);
                h.p.set(kAutoHits, 50); h.p.set(kLoopDelay, 250); h.p.set(kStereo, 100); h.p.set(kJitterDeg, 90);
                if (cs.prog == 12) { h.p.set(kBBend, 1); for (int k = kBXtalk; k <= kBClatter; ++k) h.p.set(k, 80); }
            }
            h.p.internalResume();
            std::vector<float> L, R; makeGroove(L, R, 20.0);
            const auto t0 = std::chrono::steady_clock::now();
            h.run(L, R, 128);
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("  INFO  %-24s %.3f%% of one core (%.1fx realtime)\n", cs.name, 100.0 * secs / 20.0, 20.0 / secs);
        }
    }

    if (!demoDir.empty())
    {
        std::printf("Demo renders -> %s\n", demoDir.c_str());
        Host names;
        for (int prog = 0; prog < names.p.numPrograms(); ++prog)
        {
            Host h; h.p.setProgram(prog); h.p.internalResume();
            std::vector<float> L, R; makeGroove(L, R, 8.0);
            h.run(L, R);
            std::string nm = names.p.programName(prog);
            for (char& ch : nm) if (ch == ' ') ch = '_';
            char path[512]; std::snprintf(path, sizeof(path), "%s/%02d_%s.wav", demoDir.c_str(), prog, nm.c_str());
            writeWav(path, L, R);
            std::printf("  wrote %s (rms %.3f, peak %.3f)\n", path, rms(L), (double)peak(L));
        }
        std::vector<float> L, R; makeGroove(L, R, 8.0);
        writeWav(demoDir + "/dry_groove.wav", L, R);
        std::printf("  dry groove rms %.3f, peak %.3f\n", rms(L), (double)peak(L));
    }

    std::printf(g_fail ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
