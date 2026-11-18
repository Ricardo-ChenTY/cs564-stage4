#!/usr/bin/env python3
"""Build and verify A/B only, including isolated fault-injection regressions."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--source", type=Path, help="alternate source folder for regression checks")
    parser.add_argument("--results", type=Path)
    parser.add_argument("--only", choices=["all", "a", "b", "regressions"], default="all")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    source = (args.source or root).resolve()
    output = (args.results or root / "results" / ("ab-sanitized" if args.sanitize else "ab-standard")).resolve()
    output.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++98", "-O1", "-g", "-Wall", "-Wextra", "-Wno-ignored-qualifiers"]
    environment = os.environ.copy()
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
        environment["ASAN_OPTIONS"] = "detect_leaks=0:halt_on_error=1"
        environment["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
    production = ["db.C", "buf.C", "bufHash.C", "page.C", "error.C", "heapfile.C"]
    headers = ["db.h", "buf.h", "page.h", "error.h", "heapfile.h"]
    tests = ["tests/test_a.C", "tests/test_b.C", "tests/test_a_regression.C", "tests/run_ab.py"]
    manifest = {
        "passed": False, "scope": "A/B diagnostics; no insertion calls; supplied starter behavior is preserved",
        "platform": platform.platform(),
        "compiler": subprocess.check_output(compiler + ["--version"], text=True).splitlines()[0],
        "sanitizers": args.sanitize,
        "sanitizer_exceptions": ["db.C only: -fwrapv", "page.C only: -fno-sanitize=array-bounds", "LeakSanitizer disabled"] if args.sanitize else [],
        "source_sha256": {name: hashlib.sha256((source / name).read_bytes()).hexdigest() for name in production + headers},
        "test_sha256": {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in tests},
        "tests": {},
    }
    summary = output / "summary.json"
    summary.write_text(json.dumps(manifest, indent=2) + "\n")
    failed = []
    with tempfile.TemporaryDirectory(prefix="stage4-ab-") as temporary:
        work = Path(temporary)
        objects = {}
        with (output / "build.log").open("w") as log:
            def compile_unit(path, label, extra=()):
                obj = work / (label + ".o")
                command = compiler + flags + list(extra) + ["-I", str(source), "-c", str(path), "-o", str(obj)]
                log.write(shlex.join(command) + "\n"); log.flush()
                subprocess.run(command, stdout=log, stderr=log, check=True)
                return str(obj)

            for name in production:
                extra = []
                if args.sanitize and name == "db.C": extra = ["-fwrapv"]
                if args.sanitize and name == "page.C": extra = ["-fno-sanitize=array-bounds"]
                objects[name] = compile_unit(source / name, name, extra)

            # Inject faults only into a temporary db.C copy. Runtime switches
            # target disposable regression fixtures, never the normal A/B tests.
            db_text = (source / "db.C").read_text()
            write_signature = "const Status File::writePage(const int pageNo, const Page *pagePtr)\n{"
            internal_signature = "const Status File::intwrite(const int pageNo, const Page* pagePtr)\n{"
            assert db_text.count(write_signature) == db_text.count(internal_signature) == 1
            db_text = db_text.replace(write_signature, write_signature + '''
  extern int testFailWritePage, testWriteFailuresLeft, testWriteFailuresSeen;
  if (fileName == "a-write-failure" && pageNo == testFailWritePage && testWriteFailuresLeft != 0) {
    if (testWriteFailuresLeft > 0) --testWriteFailuresLeft;
    ++testWriteFailuresSeen;
    return UNIXERR;
  }
''')
            db_text = db_text.replace(internal_signature, internal_signature + '''
  extern bool testFailCleanupWrites;
  extern int testWriteFailuresSeen, testCleanupFailuresSeen;
  if (fileName == "a-write-failure" && testFailCleanupWrites && testWriteFailuresSeen > 0) {
    ++testCleanupFailuresSeen;
    return UNIXERR;
  }
''')
            injected = work / "db-injected.C"
            injected.write_text(db_text)
            injected_object = compile_unit(injected, "db-injected", ["-fwrapv"] if args.sanitize else [])
            tasks = [("a", "test_a.C", "All 7 A test groups passed.", 7),
                     ("b", "test_b.C", "All 12 B test groups passed.", 12),
                     ("regressions", "test_a_regression.C", "All 9 A regression groups passed.", 9)]
            for label, name, marker, groups in tasks:
                if args.only not in ["all", label]: continue
                binary = work / label
                linked = [injected_object if key == "db.C" and label == "regressions" else value
                          for key, value in objects.items()]
                command = compiler + flags + ["-I", str(source), str(root / "tests" / name)] + linked + ["-o", str(binary)]
                subprocess.run(command, stdout=log, stderr=log, check=True)
                execution = subprocess.run([str(binary)], cwd=work, env=environment,
                                           text=True, capture_output=True, timeout=120)
                text = execution.stdout + execution.stderr
                (output / (label + ".log")).write_text(text)
                passed = execution.returncode == 0 and marker in execution.stdout and not any(
                    word in text for word in ["runtime error:", "ERROR: AddressSanitizer", "FAIL:"])
                manifest["tests"][label] = {"passed": passed, "groups": groups, "completed_groups": sum(line.startswith("PASS ") for line in execution.stdout.splitlines()), "exit_code": execution.returncode}
                summary.write_text(json.dumps(manifest, indent=2) + "\n")
                print(execution.stdout, end="", flush=True)
                if not passed:
                    failed.append(label)
                    print("FAIL: " + label + "; inspect " + str(output / (label + ".log")), flush=True)
    manifest["passed"] = not failed
    summary.write_text(json.dumps(manifest, indent=2) + "\n")
    if failed:
        print("Failed diagnostic suites: " + ", ".join(failed))
        print("Supplied starter functions are intentionally unchanged; see README.md for known limitations.")
        raise SystemExit(1)
    print("PASS all selected A/B checks; no insertion calls were used.")


if __name__ == "__main__":
    main()
