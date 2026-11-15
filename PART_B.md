# Part B: HeapFileScan::scanNext

Verified on November 15, 2026 (America/Chicago).

The team assigns B `HeapFileScan::scanNext(RID&)` and independent scanning tests.
This implementation uses the existing class members and delegates page traversal
and record access to the supplied Page API. The contribution also contains the
separately documented Part A fixes in [TEAM_REVIEW.md](TEAM_REVIEW.md).

## State and ownership

`curPage` points to the pinned data page. `curPageNo` identifies that page or,
when the pointer is null, a positive pending page number to retry. `curRec` is
the traversal cursor; `NULLRID` selects `Page::firstRecord` instead of
`Page::nextRecord`. `curDirtyFlag` must accompany the page's unpin operation.

The HeapFile base object keeps the header pinned. Each scan owns at most one
data-page pin and reuses it for all records on the page. A single scan therefore
works with two buffer frames. Multiple scan handles have independent cursors
and pin references. This is single-threaded operation, not transaction isolation.

## Algorithm

1. Reject an unopened or failed HeapFile with `BADFILEPTR`.
2. If the current page pointer is null, read the pending page. After `endScan`
   sets the page number to zero, start at the first data page and reset the stale
   RID. Set the pointer only after a successful read.
3. Find the next live slot using `firstRecord` or `nextRecord`, obtain its bytes
   with `Page::getRecord`, and evaluate the supplied `matchRec` helper.
4. Advance the cursor for rejected candidates too. On a match, set `outRid`,
   return `OK`, and retain the page pin for record access, deletion, or update.
5. On `NORECORDS` or `ENDOFPAGE`, follow the next-page link. Empty pages and
   deleted slots do not end the file scan. Return `FILEEOF` for a link of -1;
   retain the final cursor/page for repeatable EOF and mark/reset.
6. Unpin the old page with its dirty flag before moving. On unpin failure,
   preserve current state. Otherwise clear the pointer, remember the next page,
   reset the RID and dirty flag, and continue. A failed read leaves that page
   pending, so a retry does not restart or skip records.

Errors and EOF leave the caller's output RID unchanged. Zero, heap-header, and
self-referential page links return `BADPAGENO`. Arbitrary corrupted multi-page
cycles and concurrent modifications are outside the tested contract.

## Independent validation

Run `python3 tests/run_ab.py --only b` and
`python3 tests/run_ab.py --only b --sanitize`. The standalone runner
`tests/run_b.py` provides the same B suite. Fixtures are constructed with
Page/BufMgr and A's creation function; no Part C implementation is used.

Both ordinary and sanitizer runs passed 12 groups and 49,402 assertions:

| Group | Coverage |
| --- | --- |
| Empty files | One empty page, empty page chains, stable EOF, unchanged output |
| Variable records | 5,000 records over 500 pages, two-frame pool, 1/1,000-byte boundaries |
| Filtering | 90 scans, all three types and six operators, unaligned values, short records |
| Holes | Deleted slots and empty first, middle, and last pages |
| Marks | Before-first, same-page, cross-page, and EOF mark/reset |
| Reuse | endScan/startScan after partial traversal and EOF |
| Deletion | Delete every returned record and continue across pages |
| Dirty data | Update, eviction, final-page writeback, close, and reopening |
| Multiple handles | Interleave two scans with three frames and independent cursors |
| Buffer pressure | BUFFEREXCEEDED followed by retry without skips or duplicates |
| Read failure | Truncate a disposable fixture, observe UNIXERR, restore, and retry |
| Invalid state | Failed construction and immediate invalid links |

The unchanged predicate and deletion helpers have edge cases listed in the
review. These are distinct from the traversal's correctness and remain relevant
to the complete scan API. No claim of unrestricted helper correctness is made.
