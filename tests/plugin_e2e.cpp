// End-to-end check of the REAL Linez library, driven through the VST2 interface the way the MPC drives it.
//
// 1.1.0 is about not crashing the MPC, so this checks behaviour around the host:
//   * identity: 68 parameters (60 stock + 8 BENT, appended), 13 programs, uid GRxD, a finite tail, no MIDI wanted;
//   * the plugin never calls the host back (no audioMasterAutomate, no MIDI out) and starts no threads of its own;
//   * Bend Off: the eight BENT parameters change nothing, bit for bit, through the built library;
//   * every program, sample rates 8 k - 192 k, block sizes 1 - 4096, extreme and random settings, and NaN / Inf /
//     huge input: the output stays finite and the plugin recovers;
//   * the chunk round trip restores every parameter, and two instances loaded from one chunk render identically;
//   * stress: audio on one thread while another thread suspends / resumes, changes sample rate and block size,
//     writes parameters, switches programs, asks for value text and saves / loads state (the overlaps the MPC host
//     contract allows, docs/host-contract.md). Output must stay finite.
//
// Build and run (macOS / Linux; tools/build_all.py and tools/check_sanitizers.py do this):
//   c++ -std=c++17 -O2 -I<sdk>/framework tests/plugin_e2e.cpp -ldl -lpthread -o plugin_e2e
//   ./plugin_e2e build/native/linez.dylib [seconds of stress, default 4] [--stress-only]
// --stress-only runs just the threaded stress part against any effect (any parameter / program count): that is how
// docs/DESIGN.md reproduces the 1.0.0 crash candidate on a desktop.
#include "mpc_vst2_abi.h"

#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#else
#include <dirent.h>
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

// Parameter indices (src/Linez.cpp, enum ParamIndex; permanent).
enum
{
    kOutput = 0, kInput = 1, kMix = 2, kLimiter = 3, kLine = 4, kFeedback = 8, kFbLp = 9, kShiftHz = 17,
    kOversample = 52, kLoopDelay = 55, kCodec = 57,
    kBXtalk = 60, kBWet, kBRing, kBDial, kBCoil, kBClatter, kBExchange, kBBend,
    kNumParams = 68, kNumPrograms = 13, kMaxFrames = 4096
};

static std::atomic<int> hostAutomate{ 0 }, hostMidiOut{ 0 }, hostOther{ 0 };
static VstTimeInfo timeInfo;   // read-only once the test starts: 120 BPM, playing, 4/4

static VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
    if (op == audioMasterVersion) return 2400;
    if (op == audioMasterGetTime) return (VstIntPtr)&timeInfo;
    if (op == audioMasterAutomate) ++hostAutomate;
    else if (op == audioMasterProcessEvents) ++hostMidiOut;
    else ++hostOther;
    return 0;
}

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static int threadCount()
{
#if defined(__APPLE__)
    thread_act_array_t list = nullptr;
    mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &list, &n) != KERN_SUCCESS) return -1;
    for (mach_msg_type_number_t i = 0; i < n; ++i) mach_port_deallocate(mach_task_self(), list[i]);
    vm_deallocate(mach_task_self(), (vm_address_t)list, sizeof(thread_t) * n);
    return (int)n;
#else
    int n = 0;
    DIR* d = opendir("/proc/self/task");
    if (!d) return -1;
    while (dirent* e = readdir(d)) if (e->d_name[0] != '.') ++n;
    closedir(d);
    return n;
#endif
}

struct Inst
{
    AEffect* e = nullptr;
    std::vector<float> L = std::vector<float>(kMaxFrames), R = std::vector<float>(kMaxFrames);
    double phase = 0.0;
    float peak = 0.0f;
    explicit Inst(void* h, float sr = 44100.0f, int bs = 512)
    {
        e = ((AEffect * (*)(audioMasterCallback)) dlsym(h, "VSTPluginMain"))(host);
        e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, sr);
        e->dispatcher(e, effSetBlockSize, 0, bs, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
        e->dispatcher(e, effStartProcess, 0, 0, nullptr, 0);
    }
    ~Inst()
    {
        e->dispatcher(e, effStopProcess, 0, 0, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0);
        e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    }
    void restart(float sr, int bs)
    {
        e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0);
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, sr);
        e->dispatcher(e, effSetBlockSize, 0, bs, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    }
    // One block in place (the MPC passes the same buffers in and out). Input: a 220 Hz tone with a little 3 kHz.
    bool block(int n = 512, float level = 0.3f)
    {
        for (int i = 0; i < n; ++i)
        {
            phase += 1.0 / 200.0;
            if (phase >= 1.0) phase -= 1.0;
            L[(size_t)i] = level * (float)(std::sin(6.283185307 * phase) + 0.2 * std::sin(6.283185307 * 13.0 * phase));
            R[(size_t)i] = 0.8f * L[(size_t)i];
        }
        float* io[2] = { L.data(), R.data() };
        e->processReplacing(e, io, io, n);
        bool finite = true;
        for (int i = 0; i < n; ++i)
        {
            const float a = L[(size_t)i], b = R[(size_t)i];
            finite = finite && std::isfinite(a) && std::isfinite(b);
            if (std::fabs(a) > peak) peak = std::fabs(a);
            if (std::fabs(b) > peak) peak = std::fabs(b);
        }
        return finite;
    }
    bool blocks(int count, int n = 512) { bool ok = true; for (int b = 0; b < count; ++b) ok = block(n) && ok; return ok; }
    // RMS of the next `count` blocks.
    double rms(int count, int n = 512)
    {
        double s = 0.0;
        for (int b = 0; b < count; ++b)
        {
            block(n);
            for (int i = 0; i < n; ++i) s += (double)L[(size_t)i] * L[(size_t)i];
        }
        return std::sqrt(s / (double)(count * n));
    }
    void set(int i, float norm) { e->setParameter(e, i, norm); }
    float get(int i) { return e->getParameter(e, i); }
    void program(int p) { e->dispatcher(e, effSetProgram, 0, p, nullptr, 0); }
    std::string name(int i) { char b[64] = {}; e->dispatcher(e, effGetParamName, i, 0, b, 0); return b; }
    std::string display(int i) { char b[64] = {}; e->dispatcher(e, effGetParamDisplay, i, 0, b, 0); return b; }
    std::vector<char> chunk()
    {
        void* data = nullptr;
        const VstIntPtr n = e->dispatcher(e, effGetChunk, 0, 0, &data, 0);
        return std::vector<char>((char*)data, (char*)data + n);
    }
    bool load(std::vector<char>& c) { return e->dispatcher(e, effSetChunk, 0, (VstIntPtr)c.size(), c.data(), 0) == 1; }
};

// Renders `blocks` blocks and returns every output sample (L then R per block).
static std::vector<float> render(Inst& a, int blocks)
{
    std::vector<float> out;
    for (int b = 0; b < blocks; ++b)
    {
        a.block(512);
        out.insert(out.end(), a.L.begin(), a.L.begin() + 512);
        out.insert(out.end(), a.R.begin(), a.R.begin() + 512);
    }
    return out;
}

static bool bitIdentical(const std::vector<float>& x, const std::vector<float>& y)
{
    return x.size() == y.size() && std::memcmp(x.data(), y.data(), sizeof(float) * x.size()) == 0;
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: plugin_e2e <linez.so|.dylib> [stress seconds] [--stress-only]\n"); return 2; }
    double stressSeconds = 4.0;
    bool stressOnly = false;
    for (int i = 2; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--stress-only") == 0) stressOnly = true;
        else stressSeconds = std::atof(argv[i]);
    }
    std::memset(&timeInfo, 0, sizeof(timeInfo));
    timeInfo.sampleRate = 44100.0; timeInfo.tempo = 120.0; timeInfo.ppqPos = 16.0; timeInfo.barStartPos = 16.0;
    timeInfo.timeSigNumerator = 4; timeInfo.timeSigDenominator = 4;
    timeInfo.flags = kVstTransportPlaying | kVstTempoValid | kVstPpqPosValid | kVstBarsValid | kVstTimeSigValid;

    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { std::printf("dlopen: %s\n", dlerror()); return 2; }
    const int threadsBefore = threadCount();

    if (!stressOnly) {
    // --- identity -----------------------------------------------------------------------------------------------
    {
        Inst a(h);
        CHECK(a.e->numParams == kNumParams, "numParams %d", a.e->numParams);
        CHECK(a.e->numPrograms == kNumPrograms, "numPrograms %d", a.e->numPrograms);
        CHECK(a.e->uniqueID == (('G' << 24) | ('R' << 16) | ('x' << 8) | 'D'), "uniqueID %08x", (unsigned)a.e->uniqueID);
        const VstIntPtr tail = a.e->dispatcher(a.e, effGetTailSize, 0, 0, nullptr, 0);
        CHECK(tail > 1 && tail <= 10 * 44100, "tail %ld samples (must be finite and real)", (long)tail);
        CHECK(a.e->dispatcher(a.e, effCanDo, 0, 0, (void*)"receiveVstMidiEvent", 0) != 1, "asks for MIDI");
        CHECK(a.name(kOutput) == "Output" && a.name(kFeedback) == "Feedback" && a.name(kShiftHz) == "Shift Hz",
              "stock parameter order moved (%s, %s, %s)", a.name(kOutput).c_str(), a.name(kFeedback).c_str(),
              a.name(kShiftHz).c_str());
        const char* bent[8] = { "Crosstalk", "Wet Cable", "Ring", "Dial", "Coil", "Clatter", "Exchange", "Bend" };
        for (int k = 0; k < 8; ++k)
            CHECK(a.name(kBXtalk + k) == bent[k], "parameter %d is \"%s\", want \"%s\"", kBXtalk + k,
                  a.name(kBXtalk + k).c_str(), bent[k]);
        CHECK(threadCount() == threadsBefore, "the plugin started %d thread(s)", threadCount() - threadsBefore);
        CHECK(a.blocks(40), "non-finite output at the defaults");
    }

    // --- Bend Off: the BENT parameters are inert, bit for bit -------------------------------------------------------
    {
        std::mt19937 rng(11);
        int same = 0;
        for (int p = 0; p < 8; ++p)
        {
            Inst a(h), b(h);
            a.program(p); b.program(p);
            for (int k = kBXtalk; k < kBBend; ++k) b.set(k, (float)(rng() % 1000) / 999.0f);
            b.set(kBBend, 0.0f);
            const std::vector<float> x = render(a, 100), y = render(b, 100);
            if (bitIdentical(x, y)) ++same;
            else CHECK(false, "program %d: Bend Off output differs when the BENT knobs move", p);
        }
        std::printf("  bend off: programs 0-7 bit-identical with the BENT knobs moved (%d/8)\n", same);
    }

    // --- every program: finite, alive, recovers from program switches mid-stream -----------------------------------
    {
        Inst a(h);
        for (int p = 0; p < kNumPrograms; ++p)
        {
            char nm[64] = {};
            a.e->dispatcher(a.e, effGetProgramNameIndexed, p, 0, nm, 0);
            a.program(p);
            a.peak = 0.0f;
            const bool ok = a.blocks(40);
            const double r = a.rms(40);
            CHECK(ok, "program %d (%s): non-finite output", p, nm);
            CHECK(r > 1e-4 && r < 4.0, "program %d (%s): RMS %.6f", p, nm, r);
            std::printf("  program %2d %-22s rms %.3f peak %.3f\n", p, nm, r, (double)a.peak);
        }
    }

    // --- sample rates and block sizes (suspend / resume, the MPC's own way) -----------------------------------------
    {
        Inst a(h);
        a.program(2);                                            // Acid Parrots: feedback, shift, trip, pulses
        a.set(kOversample, 1.0f); a.set(kBBend, 1.0f);
        for (int k = kBXtalk; k < kBBend; ++k) a.set(k, 0.6f);
        const float rates[] = { 44100.0f, 48000.0f, 88200.0f, 96000.0f, 192000.0f, 22050.0f, 8000.0f, 44100.0f };
        const int sizes[] = { 512, 32, 1, 4096, 333, 128, 64, 512 };
        bool ok = true;
        for (int i = 0; i < 8; ++i)
        {
            a.restart(rates[i], sizes[i]);
            ok = a.blocks(60, sizes[i]) && ok;
            ok = a.blocks(4, 4096) && ok;                        // a host overrunning its own block size
        }
        CHECK(ok, "non-finite output across sample rates / block sizes");
        // the host changes the rate WITHOUT suspending (the framework then prepares lazily on the audio thread)
        a.e->dispatcher(a.e, effSetSampleRate, 0, 0, nullptr, 96000.0f);
        CHECK(a.blocks(40), "non-finite after a rate change without suspend");
        a.e->dispatcher(a.e, effSetSampleRate, 0, 0, nullptr, 44100.0f);
        CHECK(a.blocks(40), "non-finite after a second rate change without suspend");
    }

    // --- extreme and random settings, hostile input ------------------------------------------------------------------
    {
        Inst a(h);
        bool ok = true;
        for (float v : { 0.0f, 1.0f })
        {
            for (int i = 0; i < kNumParams; ++i) a.set(i, v);
            ok = a.blocks(80) && ok;
        }
        std::mt19937 rng(5);
        float worst = 0.0f;
        for (int s = 0; s < 60; ++s)
        {
            for (int i = 0; i < kNumParams; ++i) a.set(i, (float)(rng() % 1000) / 999.0f);
            a.peak = 0.0f;
            ok = a.blocks(12, 1 + (int)(rng() % 600)) && ok;
            if (a.peak > worst) worst = a.peak;
        }
        CHECK(ok, "non-finite output with extreme / random settings");
        std::printf("  random settings: 60 sets, worst peak %.2f\n", (double)worst);

        // NaN, Inf and huge input on the line; the output must stay finite and the plugin must come back
        a.program(7);                                            // Dead Air Drone: 118 % feedback, long loop
        a.blocks(20);
        const float hostile[] = { NAN, INFINITY, -INFINITY, 1e30f, -1e30f };
        bool finite = true;
        for (float v : hostile)
        {
            for (int i = 0; i < 512; ++i) { a.L[(size_t)i] = (i % 7 == 0) ? v : 0.1f; a.R[(size_t)i] = v; }
            float* io[2] = { a.L.data(), a.R.data() };
            a.e->processReplacing(a.e, io, io, 512);
            for (int i = 0; i < 512; ++i) finite = finite && std::isfinite(a.L[(size_t)i]) && std::isfinite(a.R[(size_t)i]);
        }
        CHECK(finite, "non-finite output while the input carried NaN / Inf");
        const bool after = a.blocks(40);
        const double r = a.rms(20);
        CHECK(after && r > 1e-4, "did not recover after NaN / Inf input (finite %d, rms %.6f)", after, r);
    }

    // --- state: chunk round trip and determinism ------------------------------------------------------------------
    {
        std::vector<char> saved;
        std::vector<float> want(kNumParams);
        {
            Inst a(h);
            a.program(9);                                        // Bent: Flooded Duct
            a.set(kLine, 0.75f); a.set(kFeedback, 0.4f); a.set(kLoopDelay, 0.3f); a.set(kCodec, 1.0f); a.set(kBRing, 0.5f);
            a.blocks(10);
            saved = a.chunk();
            for (int i = 0; i < kNumParams; ++i) want[(size_t)i] = a.get(i);
        }
        Inst b(h), c(h);
        CHECK(b.load(saved) && c.load(saved), "chunk not accepted");
        int wrong = 0;
        for (int i = 0; i < kNumParams; ++i) if (std::fabs(b.get(i) - want[(size_t)i]) > 1e-6f) ++wrong;
        CHECK(wrong == 0, "%d parameter(s) not restored by the chunk", wrong);
        CHECK(bitIdentical(render(b, 60), render(c, 60)), "two instances loaded from one chunk render differently");
        std::vector<char> junk(saved.begin(), saved.begin() + (long)(saved.size() / 3));
        b.load(junk);                                            // truncated chunk: refused or partial, never a crash
        CHECK(b.blocks(10), "non-finite after a truncated chunk");
    }

    }   // !stressOnly

    // --- stress: the overlaps the MPC allows (UI thread vs audio thread) -------------------------------------------
    {
        Inst a(h);
        const int numParams = a.e->numParams, numPrograms = a.e->numPrograms > 0 ? a.e->numPrograms : 1;
        a.program(numPrograms > 2 ? 2 : 0);
        std::atomic<bool> stop{ false }, bad{ false };
        std::atomic<long> audioBlocks{ 0 };
        std::thread audio([&] {
            std::mt19937 r2(3);
            while (!stop.load())
            {
                const int n = (r2() % 50 == 0) ? 4096 : 32 + (int)(r2() % 481);
                if (!a.block(n)) bad.store(true);
                ++audioBlocks;
            }
        });
        std::mt19937 rng(7);
        std::vector<char> c = a.chunk();
        const float rates[] = { 44100.0f, 48000.0f, 96000.0f };
        auto t0 = std::chrono::steady_clock::now();
        long ops = 0;
        while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < stressSeconds)
        {
            const int op = (int)(rng() % 9);
            if (op == 0) { a.e->dispatcher(a.e, effMainsChanged, 0, 0, nullptr, 0); a.e->dispatcher(a.e, effMainsChanged, 0, 1, nullptr, 0); }
            else if (op == 1) a.e->dispatcher(a.e, effSetSampleRate, 0, 0, nullptr, rates[rng() % 3]);
            else if (op == 2) a.e->dispatcher(a.e, effSetBlockSize, 0, 32 << (rng() % 5), nullptr, 0);
            else if (op == 3) c = a.chunk();
            else if (op == 4) a.load(c);
            else if (op == 5) a.set((int)(rng() % (unsigned)numParams), (float)(rng() % 1000) / 999.0f);
            else if (op == 6) a.program((int)(rng() % (unsigned)numPrograms));
            else if (op == 7) (void)a.display((int)(rng() % (unsigned)numParams));
            else for (int i = 0; i < numParams; ++i) (void)a.get(i);
            ++ops;
        }
        stop.store(true);
        audio.join();
        CHECK(!bad.load(), "non-finite output under the stress test");
        std::printf("  stress: %ld UI-thread operations against %ld audio blocks in %.1f s, output finite\n", ops,
                    audioBlocks.load(), stressSeconds);
    }

    CHECK(hostAutomate.load() == 0, "the plugin called audioMasterAutomate %d times", hostAutomate.load());
    CHECK(hostMidiOut.load() == 0, "the plugin sent MIDI %d times", hostMidiOut.load());
    CHECK(hostOther.load() == 0, "the plugin made %d other host calls", hostOther.load());
    if (fails) { std::printf("plugin_e2e: %d FAILED\n", fails); return 1; }
    if (stressOnly) { std::printf("plugin_e2e: stress passed\n"); return 0; }
    std::printf("plugin_e2e: all passed (identity, no host calls, no threads, Bend Off inert, programs, rates, blocks, "
                "hostile input, state, stress)\n");
    return 0;
}
