# Stage 4: Heap File Management

This repository uses the official Stage4 starter. This contribution completes
Part B scanning and fixes Part A creation/opening error paths. It does not
implement Part C or constitute the final course submission.

## Scope

| Role | Responsibility | Status in this contribution |
| --- | --- | --- |
| A | createHeapFile, HeapFile constructor, HeapFile::getRecord | Existing implementation retained; creation rollback, name validation, and basic header validation hardened |
| B | HeapFileScan::scanNext and independent scanning tests | Implemented and validated |
| C | Insertion and final integration | Excluded; original insertion block is unchanged |

Only three production functions differ from team commit
`ff687d5b23bdd6328d1532c3794f68d58d5c1011`: `createHeapFile`, the `HeapFile`
constructor, and `HeapFileScan::scanNext`. Headers, lower storage layers,
Makefile, the official driver, and A's original tests remain unchanged.

Read [PART_B.md](PART_B.md) for scan behavior and [TEAM_REVIEW.md](TEAM_REVIEW.md)
for the Part A fixes, exact validation scope, and remaining starter limitations.

## Run A/B validation

Use Python 3 from the project's environment and a C++ compiler:

```sh
python3 tests/run_ab.py
python3 tests/run_ab.py --sanitize
```

Use `--only a`, `--only b`, or `--only regressions` to select a suite, and
`--results /path/to/results` to select an output directory. Set `CXX` to select
a compiler. The runner compiles C++98 and uses disposable directories for all
fixtures. No insertion implementation is required or called.

The combined runner builds A's original seven groups, B's twelve groups, and
nine additional A regression groups. The original `tests/run_a.py` and the
standalone `tests/run_b.py` remain available. `run_a.py --sanitize` enables ASan
only; the combined runner's `--sanitize` enables both ASan and UBSan.

All 28 groups passed on November 15, 2026 with Apple Clang 15 on macOS arm64.
B checks 49,402 assertions per run, and the new A regressions check 148. The
unchanged A suite does not count assertions. Sanitizer compatibility settings
for the supplied DB/Page code are documented in the review.

Generated results are ignored by Git. The official test driver requires the
unfinished insertion function and is not an A/B-only acceptance test. Warnings
from unchanged starter helpers and the insertion placeholder remain. Department
Linux/GNU g++ and hidden grader tests have not been verified.
