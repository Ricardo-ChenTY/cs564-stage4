# Stage 4: Heap File Management

This repository implements the complete Stage 4 heap-file assignment from the
course-provided `Stage4.zip`. The production implementation is `heapfile.C`.
The supplied headers, DB/buffer/Page sources, Makefile, and official `testfile.C`
remain unchanged. No separate report is required by the local assignment PDF,
and no `REPORT.md` is included.

## Implementation

- Create and destroy heap files; open headers/data pages; read records by RID.
- Scan linked data pages, skip empty pages/deleted slots, apply string/integer/
  float predicates, and preserve stable EOF and independent scan positions.
- Insert fixed or variable records into the current tail, extend the linked list
  when necessary, and maintain page/record counts and dirty flags.
- Delete scanned records, persist in-place updates, restart scans, and mark/reset
  positions. Failed operations preserve output RIDs and propagate status codes.
- Validate filenames, record sizes/pointers, predicate parameters, and basic
  header fields. Release acquired pins on failure and permit tested retries.

The original team division was A: creation/opening/RID reads, B: scanning, and
C: insertion/final integration. All three implementation areas are now present.
See [PART_B.md](PART_B.md) for the scan algorithm and
[TEAM_REVIEW.md](TEAM_REVIEW.md) for fixes and validation boundaries.

## Build and run

The unchanged course Makefile builds the official driver:

```sh
make
./testfile
```

Run the driver in a disposable working directory because it creates/removes
`dummy.*` files. It historically returns **1 on success** and also on some
failures, so its exit status alone is not a pass/fail oracle.

The automated runner builds in temporary directories, checks the driver's 15
required output milestones, and runs the independent test suites:

```sh
python3 tests/run_all.py
python3 tests/run_all.py --sanitize
```

Requires Python 3 and a C++ compiler. Production code is compiled as C++98;
the full integration test uses C++11 for its deterministic random generator.
Set `CXX` to select a compiler. The existing `tests/run_ab.py` supports selecting
A/B-only suites with `--only a`, `--only b`, or `--only regressions`.

## Validation

November 18, 2026, local macOS arm64, Apple Clang 15:

| Suite | Ordinary build | ASan + UBSan |
| --- | --- | --- |
| Unchanged official driver | 15 milestones passed | 15 milestones passed |
| Original A tests | 7 groups passed | 7 groups passed |
| Independent B tests | 12 groups; 49,402 assertions passed | Same |
| A failure regressions | 9 groups; 148 assertions passed | Same |
| Full integration tests | 16 groups passed | 16 groups passed |

The unchanged course Makefile also built successfully, and its executable
passed all 15 official driver milestones in a disposable directory.

Integration covers 10,000 fixed records, variable and maximum-size records,
126 filtered scans (including integer extremes, infinities, and NaN), deletion,
mark/reset/reuse, simultaneous handles, buffer exhaustion and retry, aliased
record input, 12,000 mixed operations against an independent model, counter
limits, failed objects, and persistence across fresh executable processes.

Results and source hashes are written to `results/final-standard` and
`results/final-sanitized` and ignored by Git. Sanitizer runs instrument
`heapfile.C` without exclusions. Only `db.C` gets `-fwrapv` for its supplied
filename hash; only `page.C` disables the `array-bounds` subcheck for its
supplied reverse slot directory. LeakSanitizer is disabled.

The local requirements contain no separate report requirement. Actual Canvas
packaging, TA access, and course submission are separate delivery steps.
Department Linux/GNU g++ execution and hidden grader tests have not been run.
