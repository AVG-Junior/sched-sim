#!/usr/bin/env python3
"""Fail if a test file is not run by ctest, or if a registered test may be skipped.

A bad merge of tests/CMakeLists.txt can drop an add_test() or bring back a
placeholder, and ctest itself would still be green.
Usage: check_tests.py <build-dir>   (run from the repository root)
"""
import json
import os
import subprocess
import sys

SKIP = {"DISABLED", "SKIP_RETURN_CODE", "SKIP_REGULAR_EXPRESSION"}


def main():
    build = sys.argv[1]
    text = subprocess.run(
        ["ctest", "--test-dir", build, "--show-only=json-v1"],
        check=True, stdout=subprocess.PIPE, text=True).stdout
    tests = json.loads(text)["tests"]
    problems = []
    programs = set()
    for test in tests:
        # No command: the executable was not built.
        programs.update(os.path.basename(arg) for arg in test.get("command", []))
        for prop in test.get("properties", []):
            if prop["name"] in SKIP and prop["value"]:
                problems.append(f"{test['name']}: may be skipped ({prop['name']})")
    names = [f[:-2] for f in sorted(os.listdir("tests"))
             if f.endswith(".c") and f.startswith(("test_", "prop_"))]
    if not names:
        problems.append("no tests/test_*.c found; run this from the repository root")
    problems += [f"tests/{n}.c: no ctest test runs it" for n in names if n not in programs]
    for problem in problems:
        print("error:", problem, file=sys.stderr)
    if not problems:
        print(f"ok: {len(tests)} tests registered, all {len(names)} test programs among them")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
