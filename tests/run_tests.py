#!/usr/bin/env python3
"""Builds and runs the tests in this folder.

The code under test lives in the patches, as files that the patches add to
Chromium. This script takes those files out of the patches, compiles them with
the tests using the C++ compiler of this computer, and runs the result. No
Chromium checkout and no Windows are needed.

    python3 tests/run_tests.py

Exits with 0 if every test passed.
"""

import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Each test: the test source in this folder, and the files from the patches
# that it needs. A ".cc" file is compiled; a ".h" file is only made available.
TESTS = [
    {
        "name": "beacon",
        "source": "beacon_test.cc",
        "from_patches": [
            "chrome/chrome_elf/yatesium_beacon_state.h",
            "chrome/chrome_elf/yatesium_beacon_state.cc",
        ],
    },
]


def added_files():
    """Returns {path: text} for every file that a patch adds as a whole."""
    files = {}
    for patch in sorted((ROOT / "patches").glob("*.patch")):
        path = None
        is_new = False
        lines = []
        previous = ""
        for line in patch.read_text(encoding="utf-8").splitlines():
            if line.startswith("diff --git "):
                if path and is_new:
                    files[path] = "\n".join(lines) + "\n"
                path, is_new, lines = None, False, []
            elif line.startswith("+++ b/"):
                path = line[len("+++ b/"):]
                is_new = previous == "--- /dev/null"
            elif path and is_new and line.startswith("+"):
                lines.append(line[1:])
            previous = line
        if path and is_new:
            files[path] = "\n".join(lines) + "\n"
    return files


def find_compiler():
    for name in ("g++", "clang++", "c++"):
        if shutil.which(name):
            return name
    return None


def main():
    compiler = find_compiler()
    if not compiler:
        print("error: no C++ compiler found (tried g++, clang++, c++)")
        return 1
    available = added_files()
    failed = []
    with tempfile.TemporaryDirectory() as work:
        work = pathlib.Path(work)
        for test in TESTS:
            sources = [str(ROOT / "tests" / test["source"])]
            for path in test["from_patches"]:
                if path not in available:
                    print(f"error: no patch adds {path}")
                    return 1
                target = work / path
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(available[path], encoding="utf-8")
                if path.endswith(".cc"):
                    sources.append(str(target))
            binary = work / (test["name"] + "_test")
            command = [compiler, "-std=c++20", "-O1", "-g", "-Wall", "-Wextra",
                       "-Werror", "-I", str(work), "-o", str(binary)] + sources
            built = subprocess.run(command)
            if built.returncode != 0:
                print(f"{test['name']}: does not compile")
                failed.append(test["name"])
                continue
            if subprocess.run([str(binary)]).returncode != 0:
                failed.append(test["name"])
    if failed:
        print("FAILED: " + ", ".join(failed))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
