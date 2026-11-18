# Stage 4: Heap File Management

This project implements the five unfinished functions in the course Stage 4
starter. The scope follows the assignment PDF: heap-file creation, opening,
record retrieval, scanning, and insertion, with parameter checks, status
propagation, and cleanup of acquired resources.

| Area | Implemented functions |
| --- | --- |
| A | `createHeapFile`, `HeapFile::HeapFile`, `HeapFile::getRecord` |
| B | `HeapFileScan::scanNext` |
| C | `InsertFileScan::insertRecord` |

The 15 already implemented functions in `heapfile.C` and all 12 supplied
supporting files remain identical to the original starter. This includes the
headers, DB/buffer/Page implementations, Makefile, and official test driver.
The project does not add repairs for edge cases in the supplied code.

## Layout

- Root: course source files, the original Makefile, and this README.
- `tests/`: A/B/C tests, runners, and a starter integrity check.
- `results/`: generated local logs and summaries, ignored by Git.

No separate report or intermediate handoff documents are included. All source
comments and project documentation are in English.

## Build and validate

Requires a C++ compiler and Python 3.8 or later. The tests compile as C++98.
Set `CXX` to select the compiler used by the Python runners.

```sh
make
python3 tests/check_starter.py
python3 tests/run_c.py
python3 tests/run_c.py --sanitize
```

The C runner checks starter integrity, compiles the unchanged official driver,
and runs the team's insertion/integration tests in disposable directories.
Coverage includes record-size limits, page extension, record and page counts,
reopening, scans, multiple handles, and allocation failure/retry.

The official driver returns 1 on both success and some failures. The runner
therefore checks all 15 expected milestones and rejects error diagnostics;
exit status alone is insufficient. If running `testfile` manually, use a
disposable directory because it creates and removes `dummy.*` files.

## Validation status

On November 18, 2026, with Apple Clang 15 on macOS arm64, the ordinary and
ASan/UBSan builds passed all 15 official milestones and the insertion/integration
test's 2,532 assertions. The integrity check confirmed that the 12 supporting
files and 15 supplied functions match the original starter.

Sanitizer builds have no exclusions on heapfile.C. Only db.C receives `-fwrapv`
for its supplied hash, and only page.C disables the `array-bounds` subcheck for
its supplied reverse slot directory. LeakSanitizer is disabled. These are
compiler settings; the supplied source files are unchanged.

The earlier A/B diagnostics remain available through `tests/run_ab.py`,
`tests/run_a.py`, and `tests/run_b.py`. They include additional fault-injection
and failed-construction scenarios beyond the assignment-focused acceptance
checks. They can fail in unchanged starter code, including its destructor after
a failed open; such failures are not converted into passes. They are retained
for reference and do not require changes to the supplied implementation.

Department Linux/GNU g++ and hidden grader execution remain unverified. Follow
the actual Canvas instructions for packaging, TA access, and final submission.
