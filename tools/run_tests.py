#!/usr/bin/env python3
"""Builds and runs the tests with the SDK's zig (native), from any folder. Exit code = the test's.

    python tools/run_tests.py              tests/dsp_test.cpp (includes src/Linez.cpp; DSP, Bend Off bit-identity)
    python tools/run_tests.py e2e <lib>    tests/plugin_e2e.cpp against the built native library (dlopen, threads;
                                           macOS / Linux: on Windows it is skipped with a note)

tools/check_sanitizers.py runs both again under AddressSanitizer / UBSan and ThreadSanitizer.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.dirname(HERE)
SDK = os.path.abspath(os.environ.get("MPC_SDK") or os.path.join(PROJ, "..", ".."))
TESTS = ["dsp_test"]   # tests/<name>.cpp, each built against src/ and run with no arguments
FLAGS = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Wshadow", "-Werror"]


def compiler():
    for py in (os.path.join(SDK, ".sdk-tools", "zigenv", "Scripts", "python.exe"),
               os.path.join(SDK, ".sdk-tools", "zigenv", "bin", "python")):
        if os.path.isfile(py):
            return [py, "-m", "ziglang", "c++"]
    sys.exit("No zig in %s/.sdk-tools: run `python tools/build.py examples/SimpleSynth` in the SDK once to install it."
             % SDK)


def exe_path(name):
    return os.path.join(PROJ, "build", name + (".exe" if os.name == "nt" else ""))


def dsp_tests():
    cxx = compiler()
    os.makedirs(os.path.join(PROJ, "build"), exist_ok=True)
    for name in TESTS:
        exe = exe_path(name)
        subprocess.check_call(cxx + FLAGS + ["-I" + os.path.join(SDK, "framework"), "-I" + os.path.join(PROJ, "src"),
                                             os.path.join(PROJ, "tests", name + ".cpp"), "-o", exe])
        r = subprocess.call([exe])
        if r:
            sys.exit(r)


def e2e(lib):
    if os.name == "nt":
        print("plugin_e2e: skipped on Windows (it loads the library with dlopen); run it on macOS, Linux or WSL")
        return
    cxx = compiler()
    exe = exe_path("plugin_e2e")
    subprocess.check_call(cxx + FLAGS + ["-I" + os.path.join(SDK, "framework"),
                                         os.path.join(PROJ, "tests", "plugin_e2e.cpp"), "-o", exe]
                          + ([] if sys.platform == "darwin" else ["-ldl", "-lpthread"]))
    r = subprocess.call([exe, lib])
    if r:
        sys.exit(r)


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "e2e":
        e2e(os.path.abspath(sys.argv[2]))
    else:
        dsp_tests()


if __name__ == "__main__":
    main()
