#include "heapfile.h"
#include <climits>
#include <cstdlib>
#include <sstream>
#include <unistd.h>

extern const Status createHeapFile(const string fileName);
extern const Status destroyHeapFile(const string fileName);

DB db;
BufMgr* bufMgr = NULL;

static void require(bool condition, const char* message)
{
    if (!condition)
    {
        cerr << "FAIL: " << message << endl;
        exit(1);
    }
}

static void expectStatus(Status actual, Status expected, const char* message)
{
    if (actual != expected)
    {
        cerr << "FAIL: " << message << " (expected " << expected
             << ", got " << actual << ")" << endl;
        exit(1);
    }
}

class InspectHeapFile : public HeapFile
{
public:
    InspectHeapFile(const string& name, Status& status) : HeapFile(name, status) {}

    bool initialState() const
    {
        return filePtr != NULL && headerPage != NULL && curPage != NULL
            && curPageNo == headerPage->firstPage && !hdrDirtyFlag
            && !curDirtyFlag && curRec.pageNo == NULLRID.pageNo
            && curRec.slotNo == NULLRID.slotNo;
    }

    bool failedState() const
    {
        return filePtr == NULL && headerPage == NULL && curPage == NULL;
    }

    bool currentIs(const RID& rid) const
    {
        return curPage != NULL && curPageNo == rid.pageNo
            && curRec.pageNo == rid.pageNo && curRec.slotNo == rid.slotNo;
    }

    bool noCurrentPage() const { return curPage == NULL; }
    bool currentIsClean() const { return !curDirtyFlag; }
    void markCurrentDirty() { curDirtyFlag = true; }

    Status releaseCurrent()
    {
        Status status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
        if (status != OK) return status;
        curPage = NULL;
        curPageNo = 0;
        curDirtyFlag = false;
        curRec = NULLRID;
        return OK;
    }
};

static void useBufferPool(int size)
{
    delete bufMgr;
    bufMgr = new BufMgr(size);
}

struct Fixture
{
    vector<RID> rids;
    vector<string> values;
    int headerPageNo;
};

// Seed records directly through the provided Page/BufMgr APIs so these tests
// do not depend on B's scanNext or C's insertRecord implementation.
static Fixture seedFixture(const string& name)
{
    expectStatus(createHeapFile(name), OK, "create fixture");
    Fixture fixture;
    File* file = NULL;
    expectStatus(db.openFile(name, file), OK, "open fixture");
    expectStatus(file->getFirstPage(fixture.headerPageNo), OK, "locate header");
    Page* page = NULL;
    expectStatus(bufMgr->readPage(file, fixture.headerPageNo, page), OK, "pin header");
    FileHdrPage* header = reinterpret_cast<FileHdrPage*>(page);
    int previous = -1;
    for (int p = 0; p < 4; ++p)
    {
        int pageNo = header->firstPage;
        if (p == 0)
            expectStatus(bufMgr->readPage(file, pageNo, page), OK, "pin first data page");
        else
        {
            expectStatus(bufMgr->allocPage(file, pageNo, page), OK, "allocate fixture page");
            page->init(pageNo);
            ++header->pageCnt;
            Page* previousPage = NULL;
            expectStatus(bufMgr->readPage(file, previous, previousPage), OK, "pin previous page");
            expectStatus(previousPage->setNextPage(pageNo), OK, "link fixture pages");
            expectStatus(bufMgr->unPinPage(file, previous, true), OK, "unpin previous page");
        }

        for (int r = 0; r < 3; ++r)
        {
            ostringstream text;
            text << "page " << p << ", record " << r << string(p * 17 + r, '!');
            string value = text.str();
            Record record;
            record.data = const_cast<char*>(value.c_str());
            record.length = static_cast<int>(value.length()) + 1;
            RID rid;
            expectStatus(page->insertRecord(record, rid), OK, "seed record through Page API");
            fixture.rids.push_back(rid);
            fixture.values.push_back(value);
            ++header->recCnt;
        }
        header->lastPage = pageNo;
        previous = pageNo;
        expectStatus(bufMgr->unPinPage(file, pageNo, true), OK, "unpin fixture data page");
    }
    expectStatus(bufMgr->unPinPage(file, fixture.headerPageNo, true), OK, "unpin fixture header");
    expectStatus(db.closeFile(file), OK, "close fixture");
    return fixture;
}

static void checkRecord(HeapFile& file, const Fixture& fixture, int index)
{
    Record record;
    expectStatus(file.getRecord(fixture.rids[index], record), OK, "retrieve fixture record");
    require(record.length == static_cast<int>(fixture.values[index].length()) + 1,
            "record length matches fixture");
    require(memcmp(record.data, fixture.values[index].c_str(), record.length) == 0,
            "record bytes match fixture");
}

static void testCreation()
{
    const string name = "a-basic";
    expectStatus(createHeapFile(name), OK, "create empty heap file");
    File* file = NULL;
    expectStatus(db.openFile(name, file), OK, "open new heap file");
    int headerNo;
    expectStatus(file->getFirstPage(headerNo), OK, "get heap header number");
    Page* page = NULL;
    expectStatus(bufMgr->readPage(file, headerNo, page), OK, "read heap header");
    FileHdrPage header = *reinterpret_cast<FileHdrPage*>(page);
    require(string(header.fileName) == name, "header stores file name");
    require(header.pageCnt == 2 && header.recCnt == 0, "initial page/record counts");
    require(header.firstPage == header.lastPage && header.firstPage != headerNo,
            "one data page follows heap header");
    expectStatus(bufMgr->unPinPage(file, headerNo, false), OK, "unpin header");
    expectStatus(bufMgr->readPage(file, header.firstPage, page), OK, "read first data page");
    int next;
    RID rid;
    expectStatus(page->getNextPage(next), OK, "get next data page");
    require(next == -1, "initial data page terminates chain");
    expectStatus(page->firstRecord(rid), NORECORDS, "initial data page is empty");
    expectStatus(bufMgr->unPinPage(file, header.firstPage, false), OK, "unpin data page");

    // A duplicate-create check must not increment the existing file's open count.
    expectStatus(createHeapFile(name), FILEEXISTS, "reject duplicate while open");
    expectStatus(db.closeFile(file), OK, "close original handle after duplicate");
    expectStatus(createHeapFile(name), FILEEXISTS, "reject duplicate while closed");
    expectStatus(destroyHeapFile(name), OK, "duplicates leave no leaked file handle");
    cout << "PASS creation, metadata, and duplicate-handle cleanup" << endl;
}

static void testInvalidNames()
{
    expectStatus(createHeapFile(""), BADFILE, "reject empty name");
    expectStatus(createHeapFile(string(MAXNAMESIZE, 'x')), NAMETOOLONG, "reject overflowing name");
    expectStatus(createHeapFile("missing-dir/file"), UNIXERR, "propagate create I/O error");
    string longest(MAXNAMESIZE - 1, 'x');
    expectStatus(createHeapFile(longest), OK, "accept longest terminated header name");
    expectStatus(destroyHeapFile(longest), OK, "remove longest-name file");
    cout << "PASS filename boundaries and creation errors" << endl;
}

static void testCreationFailure()
{
    useBufferPool(1);
    expectStatus(createHeapFile("a-no-space"), BUFFEREXCEEDED, "propagate allocation failure");
    require(access("a-no-space", F_OK) != 0, "failed create removes partial file");
    useBufferPool(8);
    expectStatus(createHeapFile("a-no-space"), OK, "retry create after allocation failure");
    expectStatus(destroyHeapFile("a-no-space"), OK, "cleanup retried file");
    cout << "PASS allocation failure cleanup and retry" << endl;
}

static void testOpenFailures()
{
    Status status;
    {
        InspectHeapFile file("does-not-exist", status);
        expectStatus(status, UNIXERR, "propagate missing-file error");
        require(file.failedState(), "missing-file object has safe state");
        Record record;
        RID rid = {2, 0};
        expectStatus(file.getRecord(rid, record), BADFILEPTR, "reject reads after failed open");
    }
    {
        InspectHeapFile file("", status);
        expectStatus(status, BADFILE, "reject empty open name");
        require(file.failedState(), "invalid-name object has safe state");
    }
    expectStatus(db.createFile("a-raw"), OK, "create DB file without heap header");
    {
        InspectHeapFile file("a-raw", status);
        expectStatus(status, BADPAGENO, "reject missing heap header");
        require(file.failedState(), "partial open releases file handle");
    }
    expectStatus(db.destroyFile("a-raw"), OK, "failed open leaves raw file closed");

    expectStatus(createHeapFile("a-open-limit"), OK, "create file before buffer-limit test");
    useBufferPool(1);
    {
        InspectHeapFile file("a-open-limit", status);
        expectStatus(status, BUFFEREXCEEDED, "propagate first-data-page read failure");
        require(file.failedState(), "failed data-page read releases header and file");
    }
    useBufferPool(8);
    {
        InspectHeapFile file("a-open-limit", status);
        expectStatus(status, OK, "retry open after buffer exhaustion");
        require(file.initialState(), "constructor initializes all scan state");
    }
    expectStatus(destroyHeapFile("a-open-limit"), OK, "cleanup retried open");
    cout << "PASS failed construction, safe destruction, and retry" << endl;
}

static void testReadAndPinLifetime()
{
    Fixture fixture = seedFixture("a-read");
    useBufferPool(3);
    File* keeper = NULL;
    expectStatus(db.openFile("a-read", keeper), OK, "retain external file reference");
    Status status;
    {
        InspectHeapFile file("a-read", status);
        expectStatus(status, OK, "open seeded heap file");
        require(file.initialState() && file.getRecCnt() == 12, "initial state and record count");
        const int order[] = {0, 11, 3, 8, 1, 10, 4, 6, 2, 9, 5, 7};
        for (unsigned int i = 0; i < sizeof(order) / sizeof(order[0]); ++i)
        {
            checkRecord(file, fixture, order[i]);
            require(file.currentIs(fixture.rids[order[i]]), "RID bookkeeping follows page switches");
        }
        checkRecord(file, fixture, 0);
        int reads = bufMgr->getBufStats().diskreads;
        for (int i = 0; i < 100; ++i) checkRecord(file, fixture, i % 3);
        require(bufMgr->getBufStats().diskreads == reads, "same-page reads avoid disk reads");
        expectStatus(file.releaseCurrent(), OK, "release current page for null-page test");
        checkRecord(file, fixture, 8);
        require(file.currentIs(fixture.rids[8]), "read recovers when current page is null");
    }
    expectStatus(bufMgr->flushFile(keeper), OK, "destructor leaves no leaked pins");
    expectStatus(db.closeFile(keeper), OK, "close retained reference");
    {
        HeapFile file("a-read", status);
        expectStatus(status, OK, "reopen seeded file");
        checkRecord(file, fixture, 11);
    }
    expectStatus(destroyHeapFile("a-read"), OK, "cleanup read fixture");
    cout << "PASS cross-page reads, same-page reuse, null page, persistence, and pin lifetime" << endl;
}

static void testDirtyPage()
{
    Fixture fixture = seedFixture("a-dirty");
    Status status;
    {
        InspectHeapFile file("a-dirty", status);
        expectStatus(status, OK, "open dirty-page fixture");
        Record record;
        expectStatus(file.getRecord(fixture.rids[0], record), OK, "read record to modify");
        static_cast<char*>(record.data)[0] = 'P';
        fixture.values[0][0] = 'P';
        file.markCurrentDirty();
        checkRecord(file, fixture, 11);
        require(file.currentIsClean(), "new current page resets dirty flag");
    }
    useBufferPool(8);
    {
        HeapFile file("a-dirty", status);
        expectStatus(status, OK, "reopen modified file");
        checkRecord(file, fixture, 0);
    }
    expectStatus(destroyHeapFile("a-dirty"), OK, "cleanup dirty-page fixture");
    cout << "PASS dirty flag propagation and persisted record bytes" << endl;
}

static void testInvalidRidAndReadFailure()
{
    Fixture fixture = seedFixture("a-bad-rid");
    Status status;
    {
        InspectHeapFile file("a-bad-rid", status);
        expectStatus(status, OK, "open RID validation fixture");
        Record record;
        RID bad = {0, 0};
        expectStatus(file.getRecord(bad, record), BADPAGENO, "reject DB header RID");
        bad.pageNo = -1;
        expectStatus(file.getRecord(bad, record), BADPAGENO, "reject negative page number");
        bad.pageNo = fixture.headerPageNo;
        expectStatus(file.getRecord(bad, record), BADPAGENO, "reject heap header RID");
        bad = fixture.rids[0];
        bad.slotNo = -1;
        expectStatus(file.getRecord(bad, record), INVALIDSLOTNO, "reject negative slot");
        bad.slotNo = INT_MIN;
        expectStatus(file.getRecord(bad, record), INVALIDSLOTNO, "reject minimum integer slot safely");
        bad.slotNo = INT_MAX;
        expectStatus(file.getRecord(bad, record), INVALIDSLOTNO, "propagate out-of-range slot error");
        bad.pageNo = 9999;
        bad.slotNo = 0;
        expectStatus(file.getRecord(bad, record), UNIXERR, "propagate underlying page read error");
        require(file.noCurrentPage(), "failed page read discards old pointer");
        checkRecord(file, fixture, 4);
    }
    expectStatus(destroyHeapFile("a-bad-rid"), OK, "cleanup RID fixture");
    cout << "PASS invalid RIDs, read-error propagation, and recovery" << endl;
}

int main()
{
    useBufferPool(8);
    testCreation();
    testInvalidNames();
    testCreationFailure();
    testOpenFailures();
    testReadAndPinLifetime();
    testDirtyPage();
    testInvalidRidAndReadFailure();
    delete bufMgr;
    bufMgr = NULL;
    cout << "All 7 A test groups passed." << endl;
    return 0;
}
