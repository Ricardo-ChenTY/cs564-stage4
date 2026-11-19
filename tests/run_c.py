#!/usr/bin/env python3
"""Compile and execute the official driver and C regressions in isolation."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--sanitize", action="store_true")
parser.add_argument("--results", type=Path)
args = parser.parse_args()
root = Path(__file__).resolve().parent.parent
output = (args.results or root / "results" / ("c-sanitized" if args.sanitize else "c-standard")).resolve()
output.mkdir(parents=True, exist_ok=True)
from check_starter import verify
starter_integrity = verify(root)
compiler = shlex.split(os.environ.get("CXX", "g++"))
flags = ["-std=c++98", "-g", "-O1", "-Wall"]
environment = os.environ.copy()
if args.sanitize:
    flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    environment["ASAN_OPTIONS"] = "detect_leaks=0:halt_on_error=1"
sources = ["db.C", "buf.C", "bufHash.C", "error.C", "page.C", "heapfile.C"]
summary = {"passed": False, "platform": platform.platform(),
           "compiler": subprocess.check_output(compiler + ["--version"], text=True).splitlines()[0],
           "sanitized": args.sanitize, "starter_integrity": starter_integrity,
           "test_sha256": {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in ["tests/test_c.C", "tests/run_c.py", "testfile.C"]},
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
            if label == "official":
                (work / "dummy.02").touch()
            result = subprocess.run([str(binary)], cwd=work, env=environment,
                                    capture_output=True, text=True, timeout=120)
            text = result.stdout + result.stderr
            (output / (label + ".log")).write_text(text)
            passed = result.returncode == code and marker in text and not any(
                item in text for item in ["FAIL:", "TEST DID NOT PASS", "runtime error:", "ERROR: AddressSanitizer"])
            missing = []
            diagnostics = re.findall(r"^.*(?:err[0o]r|runtime error:|AddressSanitizer).*?$", text, re.I | re.M)
            if label == "official":
                milestones = [
                    "inserted 10120 records into file dummy.02 successfully",
                    "getRecord() tests passed successfully", "scan file1 saw 10120 records",
                    "deleted 5060 records", "scan saw 5060 records",
                    "inserted 10120 variable sized records successfully into dummy.03",
                    "scan of dummy.03 saw 5060 records", "scan file1 saw 15180 records",
                    "number of records deleted by scan 1000", "saw 9120records",
                    "scan file1 saw 2530 records", "scan file1 saw 1011 records",
                    "passed BADSCANPARAM test", "passed large record insert test", "Done testing.",
                ]
                missing = [item for item in milestones if item not in text]
            passed = passed and not missing and not diagnostics
            summary["tests"][label] = {"passed": passed, "exit_code": result.returncode,
                "missing_milestones": missing, "diagnostics": diagnostics}
            (output / "summary.json").write_text(json.dumps(summary, indent=2))
            if not passed: raise RuntimeError(label + " failed; see " + str(output))
            print(label + " PASS")
summary["passed"] = True
(output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
