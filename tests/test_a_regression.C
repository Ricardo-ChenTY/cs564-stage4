// Focused Part A regressions. Disk faults are injected only into a temporary
// copy of db.C by run_ab.py; the checked-in storage implementation is unchanged.
#include "heapfile.h"
#include <cstdlib>
#include <unistd.h>

extern const Status createHeapFile(const string fileName);
extern const Status destroyHeapFile(const string fileName);
DB db;
BufMgr* bufMgr = NULL;

int testFailWritePage = 0;
int testWriteFailuresLeft = 0;
int testWriteFailuresSeen = 0;
bool testFailCleanupWrites = false;
int testCleanupFailuresSeen = 0;
static unsigned long checks = 0;

static void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) { cerr << "FAIL: " << message << endl; exit(1); }
}

static void expect(Status actual, Status wanted, const char* message)
{
    ++checks;
    if (actual != wanted) {
        cerr << "FAIL: " << message << "; expected " << wanted << ", got " << actual << endl;
        exit(1);
    }
}

class InspectHeap : public HeapFile
{
public:
    InspectHeap(const string& name, Status& status) : HeapFile(name, status) {}
    bool emptyState() const { return filePtr == NULL && headerPage == NULL && curPage == NULL; }
};

static void pool(int frames)
{ delete bufMgr; bufMgr = new BufMgr(frames); }

static void clearFaults()
{
    testFailWritePage = testWriteFailuresLeft = testWriteFailuresSeen = 0;
    testFailCleanupWrites = false;
    testCleanupFailuresSeen = 0;
}

static void creationFault(int page, int remaining, bool cleanupFault)
{
    const string name = "a-write-failure";
    clearFaults();
    testFailWritePage = page;
    testWriteFailuresLeft = remaining;
    testFailCleanupWrites = cleanupFault;
    expect(createHeapFile(name), UNIXERR, "creation propagates its first write failure");
    require(testWriteFailuresSeen == 1, "failed pages are discarded before close can retry writes");
    require(access(name.c_str(), F_OK) != 0, "failed creation removes the partial file");
    if (cleanupFault)
        require(testCleanupFailuresSeen > 0, "exercise a failing disk disposal during cleanup");

    // Exercise normal destruction while the fault remains active. Sanitizers
    // must not find a cached descriptor referring to the already-closed File.
    pool(8);
    clearFaults();
    expect(createHeapFile(name), OK, "same-name creation succeeds after failure");
    Status status;
    {
        InspectHeap heap(name, status);
        expect(status, OK, "retry persists a valid heap");
        require(heap.getRecCnt() == 0, "retry has zero records");
    }
    expect(destroyHeapFile(name), OK, "retry leaves no file-reference leak");
}

static void testNames()
{
    expect(createHeapFile("a-name"), OK, "create filename alias target");
    const string embedded("a-name\0suffix", 13);
    expect(createHeapFile(embedded), BADFILE, "reject embedded NUL in creation");
    Status status;
    {
        InspectHeap heap(embedded, status);
        expect(status, BADFILE, "reject embedded NUL before opening alias");
        require(heap.emptyState(), "invalid alias has safe constructor state");
    }
    {
        InspectHeap heap(string(MAXNAMESIZE, 'x'), status);
        expect(status, NAMETOOLONG, "reject overlong heap name before open");
        require(heap.emptyState(), "overlong name has safe constructor state");
    }
    expect(createHeapFile("a-name"), FILEEXISTS, "invalid alias does not remove existing file");
    expect(destroyHeapFile("a-name"), OK, "alias checks do not leak handles");
    cout << "PASS filename aliases, length validation, and existing-file protection" << endl;
}

static void testMissingManager()
{
    delete bufMgr; bufMgr = NULL;
    expect(createHeapFile("a-no-manager"), BADBUFFER, "reject creation without buffer manager");
    require(access("a-no-manager", F_OK) != 0, "missing manager causes no file creation");
    Status status;
    {
        InspectHeap heap("a-no-manager", status);
        expect(status, BADBUFFER, "reject opening without buffer manager");
        require(heap.emptyState(), "missing manager has safe constructor state");
    }
    pool(8);
    cout << "PASS missing buffer manager and safe failed construction" << endl;
}

static void testHeaderValidation()
{
    for (int kind = 0; kind < 6; ++kind) {
        expect(createHeapFile("a-header"), OK, "create header fixture");
        File* file = NULL;
        expect(db.openFile("a-header", file), OK, "retain header fixture");
        int number; Page* page = NULL;
        expect(file->getFirstPage(number), OK, "locate header");
        expect(bufMgr->readPage(file, number, page), OK, "pin header");
        FileHdrPage* header = reinterpret_cast<FileHdrPage*>(page);
        if (kind == 0) header->firstPage = 0;
        if (kind == 1) header->firstPage = number;
        if (kind == 2) header->lastPage = 0;
        if (kind == 3) header->lastPage = number;
        if (kind == 4) header->pageCnt = 1;
        if (kind == 5) header->recCnt = -1;
        expect(bufMgr->unPinPage(file, number, true), OK, "unpin invalid header");
        expect(bufMgr->flushFile(file), OK, "persist invalid header fixture");
        Status status;
        {
            InspectHeap heap("a-header", status);
            expect(status, kind < 4 ? BADPAGENO : BADFILE, "reject impossible heap header");
            require(heap.emptyState(), "invalid header releases all owned state");
        }
        expect(bufMgr->flushFile(file), OK, "invalid-header construction leaves no pins");
        expect(db.closeFile(file), OK, "close retained header fixture");
        expect(destroyHeapFile("a-header"), OK, "remove header fixture");
    }
    cout << "PASS first/last page and page/record count validation" << endl;
}

static void testAllocationCleanup()
{
    for (int frames = 0; frames <= 1; ++frames) {
        pool(frames);
        expect(createHeapFile("a-small-pool"), BUFFEREXCEEDED, "small-pool creation error");
        require(access("a-small-pool", F_OK) != 0, "small-pool failure removes file");
        pool(8);
        expect(createHeapFile("a-small-pool"), OK, "small-pool retry");
        expect(destroyHeapFile("a-small-pool"), OK, "small-pool cleanup");
    }
    cout << "PASS zero/one-frame failure cleanup and retry" << endl;
}

static void testUnrelatedFile()
{
    expect(createHeapFile("a-existing"), OK, "create unrelated heap");
    File* keeper = NULL; Page* raw = NULL; Page* data = NULL;
    int headerNo;
    expect(db.openFile("a-existing", keeper), OK, "retain unrelated heap");
    expect(keeper->getFirstPage(headerNo), OK, "locate unrelated header");
    expect(bufMgr->readPage(keeper, headerNo, raw), OK, "hold unrelated header pin");
    FileHdrPage* header = reinterpret_cast<FileHdrPage*>(raw);
    const int dataNo = header->firstPage;
    expect(bufMgr->readPage(keeper, dataNo, data), OK, "hold unrelated data pin");
    char bytes[] = "keep this record";
    Record record = {bytes, sizeof(bytes)};
    RID rid;
    expect(data->insertRecord(record, rid), OK, "seed unrelated record");
    header->recCnt = 1;

    clearFaults(); testFailWritePage = 1; testWriteFailuresLeft = -1;
    expect(createHeapFile("a-write-failure"), UNIXERR, "fail separate new heap");
    require(access("a-write-failure", F_OK) != 0, "remove only failed new heap");
    Record read;
    expect(data->getRecord(rid, read), OK, "unrelated cached record survives cleanup");
    require(read.length == sizeof(bytes) && memcmp(read.data, bytes, sizeof(bytes)) == 0,
            "unrelated bytes remain unchanged");
    expect(bufMgr->unPinPage(keeper, dataNo, true), OK, "unrelated data pin still owned");
    expect(bufMgr->unPinPage(keeper, headerNo, true), OK, "unrelated header pin still owned");
    clearFaults();
    expect(bufMgr->flushFile(keeper), OK, "persist unrelated heap");
    expect(db.closeFile(keeper), OK, "close unrelated heap");
    Status status;
    {
        HeapFile heap("a-existing", status);
        expect(status, OK, "reopen unrelated heap");
        expect(heap.getRecord(rid, read), OK, "read unrelated persisted record");
        require(memcmp(read.data, bytes, sizeof(bytes)) == 0, "unrelated bytes persist");
    }
    expect(destroyHeapFile("a-existing"), OK, "remove unrelated fixture");
    cout << "PASS failed creation preserves other files, bytes, and pins" << endl;
}

int main()
{
    pool(8);
    creationFault(1, 1, false);
    cout << "PASS transient header write failure" << endl;
    creationFault(2, 1, false);
    cout << "PASS transient data write failure after header write" << endl;
    creationFault(1, -1, false); creationFault(2, -1, false);
    cout << "PASS persistent header/data write failures and safe buffer destruction" << endl;
    creationFault(1, -1, true); creationFault(2, -1, true);
    cout << "PASS failed disk disposal during creation rollback" << endl;
    testNames(); testMissingManager(); testHeaderValidation();
    testAllocationCleanup(); testUnrelatedFile();
    delete bufMgr; bufMgr = NULL;
    cout << "All 9 A regression groups passed. Assertions: " << checks << endl;
    return 0;
}
