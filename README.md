# Stage 4: Heap File Management

This project starts from the course-provided `Stage4.zip`. A's work is complete;
B's and C's implementations and the final integration are still pending.

Private team repository: <https://github.com/Ricardo-ChenTY/cs564-stage4>.

## Division of work

| Member | Implementation | Validation |
| --- | --- | --- |
| A | `createHeapFile`, `HeapFile` constructor, `HeapFile::getRecord` | Own function tests and initial project setup |
| B | `HeapFileScan::scanNext` | Own scanning tests |
| C | `InsertFileScan::insertRecord` | Own insertion tests, final integration on CS machines, and final report |

The member labels describe responsibilities; they are not contributor names.
Each teammate should commit their own work using their own Git identity.

## A's changes

- Create a heap header and an initialized first data page. The heap page count
  starts at 2 (heap header plus data page, excluding the underlying DB header).
- Initialize the file handle, page pointers, dirty flags, and current RID before
  opening the file. Pin the heap header and first data page on success.
- Read records by RID, reuse the pinned page when possible, and preserve dirty
  data when switching pages. Update current-page and current-record state.
- Validate filenames and invalid RIDs, propagate underlying errors, release
  resources on failure, and remove files whose creation did not complete.
- Guard the provided destructor so failed construction can be destroyed safely.

Only `heapfile.C` differs from the original course source files. The provided
buffer manager, Page implementation, headers, Makefile, and official test driver
remain unchanged. `scanNext` and `InsertFileScan::insertRecord` retain the starter
code's unfinished bodies.

## Run A's tests

Requires Python 3 and a C++ compiler. From this directory:

```sh
python3 tests/run_a.py
python3 tests/run_a.py --sanitize
```

To choose a compiler:

```sh
CXX=g++ python3 tests/run_a.py
```

The runner compiles in a temporary directory and runs there, so fixture files
do not overwrite files in the project. Records are prepared using the supplied
`Page` and `BufMgr` APIs rather than B's or C's unfinished functions.

The seven test groups cover:

1. Initial header/data-page contents and duplicate creation without handle leaks.
2. Empty, maximum-length, and overflowing filenames; creation I/O errors.
3. Buffer exhaustion during creation, partial-file cleanup, and retry.
4. Missing files, invalid heap headers, safe failed construction/destruction,
   buffer exhaustion during opening, and retry.
5. Reads across four data pages, same-page reuse, current-RID bookkeeping,
   null-current-page recovery, reopening, and absence of leaked page pins.
6. Dirty-page writeback when switching pages and persisted record bytes.
7. Invalid page/slot numbers, page-read errors, and recovery after a failed read.

## Verification status

On November 14, 2026, on the local macOS machine:

- `python3 tests/run_a.py`: all 7 test groups passed.
- `python3 tests/run_a.py --sanitize`: all 7 groups passed with AddressSanitizer;
  no address-memory errors were reported.
- `make -j2`: compiled and linked the provided official test driver successfully.

The official test driver has **not** been run end to end: it calls the unfinished
scanning and insertion functions. Compiler warnings remain in those starter
bodies and other provided code. CS-machine validation and final integration are
still C's responsibility. This project is not the final Canvas submission ZIP.

Canvas requests a private repository and invitations to both TAs (`qbush1` and
`madmtang`). Collaborator invitations and final submission are separate from A's
implementation and are not completed by this local project setup.
