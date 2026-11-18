# Stage 4 integration verification

Review date: November 18, 2026 (America/Chicago).
Repository: <https://github.com/Ricardo-ChenTY/cs564-stage4>.
Integration base: `19a23cc98f3c7d54368b5ec287e702b7c1721aad`.

## Completed scope

The previously merged A/B implementation is retained. This update completes
`InsertFileScan::insertRecord`, fixes the remaining heap-file helper defects,
and adds full integration validation. It includes all A/B/C implementation
areas. Only `heapfile.C` changes among the course implementation files; supplied
headers, storage layers, Makefile, and official test driver remain unchanged.

## Part A fixes retained

Creation explicitly flushes the new heap before returning success because the
supplied DB/File close methods discard flush errors. It preserves the first
error, releases acquired pins, invalidates cached pages belonging to a failed
new file, and removes that file. Existing files and their pins are unaffected.
Cleanup depends on the supplied BufMgr::disposePage invalidation order.

Creation/opening reject empty, embedded-NUL, and overlong filenames, plus a
missing buffer manager. Opening validates basic first/last page references and
page/record counts. Failed construction releases acquired resources. The new
integration also validates destruction names to prevent truncated aliases and
makes getRecCnt safe after failed construction.

The nine A regression groups inject faults only into a temporary db.C copy.
They cover transient/persistent header and data write failures, failed rollback
writes, name validation, missing buffer managers, invalid headers, zero/one-frame
pools, and preservation of unrelated open files. Ordinary A/B and full
integration tests link the actual unchanged DB implementation.

## Insertion and shared helper fixes

- Insertion validates length/pointer and counter capacity, uses the current
  shared tail, initializes/link new pages only after their record is inserted,
  and updates counts, RIDs, and dirty flags on success.
- Input bytes are copied before changing the pinned page, allowing records
  obtained from an evictable page of the same heap to be inserted safely.
- Buffer exhaustion after a successful disk allocation reclaims the unlinked
  page. Allocation errors preserve the original status and the caller's RID.
- The base destructor releases insertion pins once; the derived destructor
  does not unconditionally dirty or unpin the page again.
- startScan validates before changing state, restarts valid scans, and rejects
  overflow in predicate ranges. Scan state and marks are initialized.
- resetScan clears stale pointers after an unpin, and preserves the marked RID
  when a page read fails so resetScan or scanNext can retry correctly.
- getRecord and markDirty reject a missing current page. deleteRecord changes
  counts and dirty flags only after successful deletion.
- Numeric predicates use direct comparisons rather than subtraction. This
  avoids signed overflow and handles infinities/NaN correctly. memcpy retains
  support for unaligned fields and comparison values.

## Validation

Both ordinary and ASan/UBSan runs passed the official driver's 15 milestones
and all 44 test groups: 7 original A, 12 B, 9 A regressions, and 16 full
integration groups. The full integration tests include independent persisted
page-chain/record-count inspection, model-based mixed operations, and fresh
process persistence checks. The official driver's success exit code is 1;
the runner also requires every milestone and rejects error diagnostics.

Use `python3 tests/run_all.py` and `python3 tests/run_all.py --sanitize`.
The runners record compiler/platform information, source/test SHA-256 hashes,
and detailed logs. Temporary test data and binaries are not committed.

## Boundaries

Tests ran with Apple Clang 15 on macOS arm64. Production builds use C++98;
the integration test uses C++11. Sanitizers have no exclusions on heapfile.C.
The supplied db.C uses -fwrapv and page.C disables only array-bounds checks;
LeakSanitizer is disabled. Warnings remain in the unchanged Page class and
official driver (unused fields/arguments and deprecated sprintf calls).
Linux/GNU g++ and hidden tests are unverified.

This is a single-user database without a transaction log or crash recovery.
The tests do not establish recovery from every disk/hash-table failure,
filesystem refusal to remove an abandoned file, arbitrary corrupt page chains,
or concurrent threads. Lower-layer failures may have side effects that the
heap layer cannot reverse through the supplied public API.

No separate report is included. The branch update and source package are not
an automatic merge into main or a Canvas submission.
