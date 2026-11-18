#!/usr/bin/env python3
"""Compile and execute the official driver and C regressions in isolation."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--sanitize", action="store_true")
args = parser.parse_args()
root = Path(__file__).resolve().parent.parent
output = root / "results" / ("c-sanitized" if args.sanitize else "c-standard")
output.mkdir(parents=True, exist_ok=True)
compiler = shlex.split(os.environ.get("CXX", "g++"))
flags = ["-std=c++98", "-g", "-O1", "-Wall"]
environment = os.environ.copy()
if args.sanitize:
    flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    environment["ASAN_OPTIONS"] = "detect_leaks=0:halt_on_error=1"
sources = ["db.C", "buf.C", "bufHash.C", "error.C", "page.C", "heapfile.C"]
summary = {"passed": False, "platform": platform.platform(),
           "compiler": subprocess.check_output(compiler + ["--version"], text=True).splitlines()[0],
           "sanitized": args.sanitize,
           "sha256": {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in sources},
           "tests": {}}
(output / "summary.json").write_text(json.dumps(summary, indent=2))
with tempfile.TemporaryDirectory(prefix="stage4-c-") as directory:
    work = Path(directory)
    with (output / "build.log").open("w") as log:
        objects = []
        for name in sources:
            extra = []
            if args.sanitize and name == "db.C": extra = ["-fwrapv"]
            if args.sanitize and name == "page.C": extra = ["-fno-sanitize=array-bounds"]
            obj = work / (name + ".o")
            subprocess.run(compiler + flags + extra + ["-I", str(root), "-c", str(root / name), "-o", str(obj)],
                           stdout=log, stderr=log, check=True)
            objects.append(str(obj))
        for label, source, code, marker in [
                ("official", root / "testfile.C", 1, "Done testing."),
                ("insertion", root / "tests/test_c.C", 0, "PART C PASSED")]:
            binary = work / label
            subprocess.run(compiler + flags + ["-I", str(root), str(source)] + objects + ["-o", str(binary)],
                           stdout=log, stderr=log, check=True)
            result = subprocess.run([str(binary)], cwd=work, env=environment,
                                    capture_output=True, text=True, timeout=120)
            text = result.stdout + result.stderr
            (output / (label + ".log")).write_text(text)
            passed = result.returncode == code and marker in text and not any(
                item in text for item in ["FAIL:", "TEST DID NOT PASS", "runtime error:", "ERROR: AddressSanitizer"])
            summary["tests"][label] = {"passed": passed, "exit_code": result.returncode}
            (output / "summary.json").write_text(json.dumps(summary, indent=2))
            if not passed: raise RuntimeError(label + " failed; see " + str(output))
            print(label + " PASS")
summary["passed"] = True
(output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
