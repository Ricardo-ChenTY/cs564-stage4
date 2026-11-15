# A/B verification and Part A fixes

Review date: November 15, 2026 (America/Chicago).
Repository: <https://github.com/Ricardo-ChenTY/cs564-stage4>.
Base: `ff687d5b23bdd6328d1532c3794f68d58d5c1011`.

## Result and production scope

Part B traversal passes its independent tests. Part A's identified creation
write-error defect is fixed, and creation/opening validation is strengthened.
The only changed production functions are `createHeapFile`, the HeapFile
constructor, and `HeapFileScan::scanNext`.

The contribution includes no Part C implementation, tests, or reference insertion
substitution. The entire InsertFileScan block remains byte-for-byte identical
to the base commit. The supplied headers, DB/buffer/Page sources, Makefile,
official driver, and A's original tests also remain unchanged.

## Part A corrections

### Preserve creation write errors

The original creation path marked the new pages dirty and relied on
`DB::closeFile`. The supplied File::close discards the result of flushFile, and
DB::closeFile discards the result of File::close. A failed write could therefore
leave an invalid on-disk heap while createHeapFile returned OK.

Creation now calls `bufMgr->flushFile(file)` explicitly after releasing its
pins. The first operation error is preserved through subsequent cleanup.
The regression fails on the original team commit because creation returns OK;
it passes with the fix and returns UNIXERR.

### Discard failed creation pages before closing

A persistent flush error can leave dirty buffer descriptors pointing to a File
that the supplied close method deletes. Failed creation now discards the new
file's two allocated pages through BufMgr::disposePage before closing/removing
the file. The supplied implementation clears the cached mapping before disk
disposal. The disk layer rejects disposal of the first user page, but that does
not prevent cache invalidation; the entire newly created file is then removed.

This cleanup is restricted to a new file owned by the failing create call.
Existing files and their pins are untouched. Tests cover header and data write
failures, both transient and persistent; partial successful flushes; failures
inside disk disposal; safe buffer-manager destruction; and same-name retry.
A separate test keeps an unrelated heap pinned and verifies its bytes and pins.

### Validate creation and opening inputs

Both entry points reject embedded NUL filenames before the filesystem can
interpret them as truncated aliases. Empty and overlong names are rejected,
and a missing buffer manager returns BADBUFFER before any file is created or
opened. The constructor additionally rejects impossible first/last-page
references, page counts below two, and negative record counts, releasing its
header pin and file reference on failure. This is basic header validation, not
an exhaustive corruption checker.

## Fresh validation

Run `python3 tests/run_ab.py` and `python3 tests/run_ab.py --sanitize`.

| Suite | Ordinary | ASan + UBSan |
| --- | --- | --- |
| A's unchanged original tests | 7 groups passed | 7 groups passed |
| B's scanning tests | 12 groups, 49,402 assertions passed | Same |
| New A regressions | 9 groups, 148 assertions passed | Same |

The new regression groups cover transient header failure, transient data failure,
persistent header/data failures, failed rollback writes, filename alias/length
checks, missing buffer manager, six invalid header shapes, zero/one-frame pools,
and preservation of another open heap. The I/O faults exist only in a temporary
db.C copy compiled by the runner; the repository's db.C is unmodified. Normal
A/B tests link the real, uninstrumented DB implementation.

The original A implementation was also tested with the new regression. It
failed at the expected first write-error assertion. This confirms that the test
detects the defect rather than merely exercising the revised code.

The runner saves full logs and source hashes in results/ab-standard and
results/ab-sanitized, or the directory specified with --results. Test data lives
only in temporary directories. The unchanged A suite does not count assertions.

## Remaining supplied-code limitations

The following helpers are inherited unchanged and outside the three edited
production functions:

- matchRec subtracts signed integers, which can overflow, and floating-point
  subtraction mishandles comparisons such as infinity equal to itself.
- deleteRecord decrements recCnt even if Page::deleteRecord rejects the request.
- The scan getRecord helper dereferences a null page after endScan; resetScan
  can retain an old pointer if its page read fails.

The first two behaviors were reproduced in the previous review. They are not
introduced by the A/B changes and are not reported as repaired by this package.
The helper failure paths require separate integration work. The new creation
rollback also depends on the supplied BufMgr::disposePage invalidation order;
reassess it if that lower-layer contract changes.

Tests do not establish recovery from every possible I/O or hash-table failure,
filesystem refusal to remove an abandoned file, crashes, or arbitrary corrupted
page chains. The project has no transaction log or crash recovery.

## Toolchain and delivery

Validation used Apple Clang 15 on macOS arm64 with C++98. Sanitizer builds enable
ASan and UBSan without exclusions on heapfile.C. Only db.C receives -fwrapv for
its existing filename hash; only page.C disables array-bounds for its reverse
slot indexing. LeakSanitizer is disabled. Linux/GNU g++ and hidden tests have not
been run. Warnings in unchanged starter code, including the unfinished insertion
body, remain; the edited functions add no warning.

The contribution contains A/B changes and English documentation/tests only.
No final whole-project or official-driver success is claimed for this A/B-only
contribution. It targets the part-b-hua branch; no pull request or course
submission is included.
