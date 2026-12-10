#!/usr/bin/env python3
"""Linez under sanitizers (macOS / Linux; on Windows it says so and exits 0, so it never breaks a Windows build).

    python tools/check_sanitizers.py [stress seconds]

1. ASan + UBSan: tests/dsp_test.cpp, then tests/plugin_e2e.cpp against a sanitized build of src/Linez.cpp + the SDK
   framework (a shared library loaded with dlopen, as the MPC loads the plugin). Any report fails.
2. TSan: the same end-to-end test (its stress part runs audio on one thread while another suspends / resumes, changes
   the sample rate and block size, writes parameters, switches programs and saves / loads state). Every data race is
   classified by where its two accesses are:
     * both in the SDK framework (framework/mpc_plugin.h: prepared_, sampleRate_, blockSize_, numMidiIn_ written by
       the host's UI-thread calls while internalProcess() reads them): listed as known framework races. They are the
       SDK's to fix, and this project does not modify the SDK;
     * anything in this plugin's own code (src/): a failure.
Needs clang++ (Apple clang is fine) or g++ with sanitizer runtimes; set CXX to choose. Output goes to build/san/:
the TSan run writes one file, build/san/tsan-report.txt (no log_path, no globbing of log files, so a re-run can never
read its own output), and every test binary runs with its file size capped at 2 GiB.
"""
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(HERE)
SDK = os.path.abspath(os.environ.get("MPC_SDK") or os.path.join(PROJ, "..", ".."))
OUT = os.path.join(PROJ, "build", "san")
FW = os.path.join(SDK, "framework")
SRC = os.path.join(PROJ, "src")


def compiler():
    for c in (os.environ.get("CXX"), "clang++", "g++"):
        if c and shutil.which(c):
            return c
    sys.exit("check_sanitizers: no clang++ or g++ found (set CXX)")


FSIZE_CAP = 2 << 30          # bytes: no file a test binary writes may grow past 2 GiB (ulimit -f 4194304)
REPORT_READ_CAP = 64 << 20   # bytes of the TSan report read back for classification


def _cap_file_size():
    import resource
    resource.setrlimit(resource.RLIMIT_FSIZE, (FSIZE_CAP, FSIZE_CAP))


def run(cmd, env=None, out_file=None):
    shown = [os.path.basename(c) if i == 0 else c.replace(PROJ, ".").replace(SDK, "<sdk>") for i, c in enumerate(cmd)]
    print("  $ " + " ".join(shown), flush=True)
    if out_file:
        with open(out_file, "w", encoding="utf-8") as fh:   # truncated each run; nothing else writes here
            return subprocess.run(cmd, env=env, stdout=fh, stderr=subprocess.STDOUT, preexec_fn=_cap_file_size)
    return subprocess.run(cmd, env=env, preexec_fn=_cap_file_size)


def build(cxx, flags, tag):
    ext = ".dylib" if sys.platform == "darwin" else ".so"
    lib = os.path.join(OUT, "linez_%s%s" % (tag, ext))
    e2e = os.path.join(OUT, "plugin_e2e_%s" % tag)
    common = ["-std=c++17", "-g", "-O1", "-fno-omit-frame-pointer", "-I" + FW, "-I" + SRC] + flags
    shared = ["-dynamiclib"] if sys.platform == "darwin" else ["-shared", "-fPIC"]
    for cmd in ([cxx] + common + shared + [os.path.join(SRC, "Linez.cpp"), "-o", lib],
                [cxx] + common + [os.path.join(PROJ, "tests", "plugin_e2e.cpp"), "-o", e2e]
                + ([] if sys.platform == "darwin" else ["-ldl", "-lpthread"])):
        if run(cmd).returncode != 0:
            sys.exit("check_sanitizers: build failed (%s)" % tag)
    return lib, e2e


def asan_ubsan(cxx, seconds):
    print("== ASan + UBSan", flush=True)
    flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    env = dict(os.environ)
    env["ASAN_OPTIONS"] = "halt_on_error=1:abort_on_error=0:detect_stack_use_after_return=1" + \
        (":detect_leaks=1" if sys.platform.startswith("linux") else "")
    env["UBSAN_OPTIONS"] = "print_stacktrace=1:halt_on_error=1"
    dsp = os.path.join(OUT, "dsp_test_asan")
    if run([cxx, "-std=c++17", "-g", "-O1", "-fno-omit-frame-pointer", "-I" + FW, "-I" + SRC] + flags +
           [os.path.join(PROJ, "tests", "dsp_test.cpp"), "-o", dsp]).returncode != 0:
        sys.exit("check_sanitizers: dsp_test build failed (asan)")
    if run([dsp], env=env).returncode != 0:
        sys.exit("check_sanitizers: dsp_test FAILED under ASan/UBSan")
    lib, e2e = build(cxx, flags, "asan")
    if run([e2e, lib, str(seconds)], env=env).returncode != 0:
        sys.exit("check_sanitizers: plugin_e2e FAILED under ASan/UBSan")
    print("ASan + UBSan: dsp_test and plugin_e2e clean", flush=True)


def classify(text):
    """Splits a TSan log into (framework races, plugin races, other reports). Every report must be classified."""
    framework, plugin, other = [], [], []
    for block in re.split(r"\n=+\n", text):
        m = re.search(r"WARNING: ThreadSanitizer: ([^\n(]+)", block)
        if not m:
            continue
        kind = m.group(1).strip()
        summary = re.search(r"SUMMARY: ThreadSanitizer: [^\n]*", block)
        summary = summary.group(0) if summary else kind
        if kind != "data race":
            other.append(summary)
            continue
        # The first frame under each of the two accesses ("Write of size ...", "Previous read of size ...",
        # "Atomic ..."). macOS prints bare file names (mpc_plugin.h:417), Linux full paths: match the file name
        # itself. Anything that is not clearly two framework frames counts against the plugin.
        tops = re.findall(r"(?:Read|Write|read|write) of size \d+ at [^\n]*\n\s+#0 ([^\n]*)", block)
        if len(tops) >= 2 and all(re.search(r"(^|[\s/])mpc_plugin\.h(:\d+)?\b", t) for t in tops):
            framework.append(summary)
        else:
            plugin.append(summary + "\n      " + "\n      ".join(tops))
    total = text.count("WARNING: ThreadSanitizer:")
    if total != len(framework) + len(plugin) + len(other):
        other.append("%d TSan report(s) could not be parsed" % (total - len(framework) - len(plugin) - len(other)))
    return framework, plugin, other


def tsan(cxx, seconds):
    print("== TSan", flush=True)
    lib, e2e = build(cxx, ["-fsanitize=thread"], "tsan")
    env = dict(os.environ)
    env["TSAN_OPTIONS"] = "halt_on_error=0:exitcode=0:report_signal_unsafe=0:second_deadlock_stack=1"
    report = os.path.join(OUT, "tsan-report.txt")
    r = run([e2e, lib, str(seconds)], env=env, out_file=report)
    with open(report, "r", encoding="utf-8", errors="replace") as f:
        text = f.read(REPORT_READ_CAP)
    for line in text.splitlines():
        if re.match(r"^  (bend off|program|random|stress)|^plugin_e2e|^FAIL", line):
            print(line)
    if r.returncode != 0 or "plugin_e2e: all passed" not in text:
        sys.exit("check_sanitizers: plugin_e2e FAILED under TSan (see build/san/tsan-report.txt)")

    framework, plugin, other = classify(text)
    uniq = sorted(set(framework))
    print("TSan: %d data race report(s) in the SDK framework (known, not fixed here):" % len(framework))
    for s in uniq:
        print("    " + s.replace("SUMMARY: ThreadSanitizer: ", ""))
    if plugin or other:
        print("TSan: %d race(s) in the plugin's own code, %d other report(s):" % (len(plugin), len(other)))
        for s in plugin + other:
            print("    " + s)
        sys.exit("check_sanitizers: TSan FAILED (see build/san/tsan-report.txt)")
    print("TSan: no race in the plugin's own code; plugin_e2e passed", flush=True)


def main():
    if os.name == "nt":
        print("check_sanitizers: skipped on Windows (needs clang/gcc sanitizer runtimes; run it on macOS, Linux or WSL)")
        return
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 4.0
    os.makedirs(OUT, exist_ok=True)
    cxx = compiler()
    asan_ubsan(cxx, seconds)
    tsan(cxx, seconds)
    print("check_sanitizers: PASSED")


if __name__ == "__main__":
    main()
