#!/usr/bin/env python3
"""Build and run only A's tests in a temporary directory (macOS or Linux)."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--sanitize", action="store_true", help="enable AddressSanitizer")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    sources = ["db.C", "buf.C", "bufHash.C", "error.C", "page.C", "heapfile.C", "tests/test_a.C"]
    flags = ["-std=c++98", "-g", "-Wall", "-I", str(root)]
    if args.sanitize:
        flags += ["-fsanitize=address", "-fno-omit-frame-pointer"]
    compiler = shlex.split(os.environ.get("CXX", "g++"))
    with tempfile.TemporaryDirectory(prefix="stage4-a-") as temporary:
        binary = Path(temporary) / "test_a"
        command = compiler + flags + [str(root / name) for name in sources] + ["-o", str(binary)]
        subprocess.run(command, cwd=temporary, check=True)
        subprocess.run([str(binary)], cwd=temporary, check=True)


if __name__ == "__main__":
    main()
