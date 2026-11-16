#!/usr/bin/env python3
"""Validate Part B independently of the unfinished insertion implementation."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--results", type=Path, default=Path("results/part-b"))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    output = args.results.resolve()
    output.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++98", "-g", "-O1", "-Wall", "-Wextra", "-Wno-ignored-qualifiers"]
    environment = os.environ.copy()
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                  "-fno-omit-frame-pointer"]
        environment["ASAN_OPTIONS"] = "detect_leaks=0:halt_on_error=1"
        environment["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
    units = ["db.C", "buf.C", "bufHash.C", "page.C", "error.C", "heapfile.C"]
    manifest = {
        "passed": False, "sanitizers": args.sanitize,
        "compiler": subprocess.check_output(compiler + ["--version"], text=True).splitlines()[0],
        "source_sha256": {name: hashlib.sha256((root / name).read_bytes()).hexdigest()
                          for name in units + ["heapfile.h", "tests/test_b.C", "tests/run_b.py"]},
        "scope": "Part B scanNext with teammate A and the original scan helpers; no insertion calls",
        "sanitizer_exceptions": ["db.C: -fwrapv", "page.C: disable array-bounds", "LeakSanitizer disabled"]
                                if args.sanitize else [],
    }
    summary = output / "summary.json"
    summary.write_text(json.dumps(manifest, indent=2) + "\n")
    with tempfile.TemporaryDirectory(prefix="stage4-b-") as temporary:
        work = Path(temporary)
        objects = []
        with (output / "build.log").open("w") as log:
            for name in units:
                obj = work / (name + ".o")
                extra = []
                if args.sanitize and name == "db.C":
                    extra = ["-fwrapv"]
                if args.sanitize and name == "page.C":
                    extra = ["-fno-sanitize=array-bounds"]
                command = compiler + flags + extra + ["-I", str(root), "-c", str(root / name), "-o", str(obj)]
                log.write(shlex.join(command) + "\n")
                log.flush()
                subprocess.run(command, stdout=log, stderr=log, check=True)
                objects.append(str(obj))
            binary = work / "test_b"
            command = compiler + flags + ["-I", str(root), str(root / "tests/test_b.C")] + objects + ["-o", str(binary)]
            subprocess.run(command, stdout=log, stderr=log, check=True)
        result = subprocess.run([str(binary)], cwd=work, env=environment,
                                capture_output=True, text=True, timeout=120)
        (output / "tests.log").write_text(result.stdout + result.stderr)
        print(result.stdout, end="")
        if result.returncode or "All 12 B test groups passed." not in result.stdout:
            raise RuntimeError("Part B validation failed; inspect " + str(output / "tests.log"))
        if any(marker in result.stderr for marker in ["runtime error:", "ERROR: AddressSanitizer"]):
            raise RuntimeError("Sanitizer diagnostic; inspect tests.log")
        manifest["passed"] = True
        manifest["groups"] = 12
        manifest["exit_code"] = result.returncode
        summary.write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()
