#include "heapfile.h"
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unistd.h>

extern const Status createHeapFile(const string fileName);
extern const Status destroyHeapFile(const string fileName);
DB db;
BufMgr* bufMgr = NULL;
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

static bool same(const RID& a, const RID& b)
{ return a.pageNo == b.pageNo && a.slotNo == b.slotNo; }

static void pool(int frames)
{ delete bufMgr; bufMgr = new BufMgr(frames); }

struct Entry { RID rid; string bytes; bool alive; };
struct Fixture { string name; vector<int> pages; vector<Entry> entries; int headerNo; };
typedef vector<vector<string> > Contents;

// Fixtures use only A's creation function and the supplied Page/BufMgr APIs.
// Insertion through InsertFileScan is deliberately never called.
static Fixture seed(const string& name, const Contents& contents)
{
    require(!contents.empty(), "fixture contains a data page");
    expect(createHeapFile(name), OK, "create fixture");
    Fixture fixture;
    fixture.name = name;
    File* file = NULL;
    expect(db.openFile(name, file), OK, "open fixture");
    expect(file->getFirstPage(fixture.headerNo), OK, "get header number");
    Page* raw = NULL;
    expect(bufMgr->readPage(file, fixture.headerNo, raw), OK, "pin header");
    FileHdrPage* header = reinterpret_cast<FileHdrPage*>(raw);
    for (size_t p = 0; p < contents.size(); ++p) {
        Page* page = NULL;
        int number = header->firstPage;
        if (p == 0) expect(bufMgr->readPage(file, number, page), OK, "pin first data page");
        else {
            expect(bufMgr->allocPage(file, number, page), OK, "allocate fixture data page");
            page->init(number);
            ++header->pageCnt;
            Page* previous = NULL;
            expect(bufMgr->readPage(file, fixture.pages.back(), previous), OK, "pin previous");
            expect(previous->setNextPage(number), OK, "link fixture");
            expect(bufMgr->unPinPage(file, fixture.pages.back(), true), OK, "unpin previous");
        }
        fixture.pages.push_back(number);
        for (size_t r = 0; r < contents[p].size(); ++r) {
            Entry entry;
            entry.bytes = contents[p][r];
            entry.alive = true;
            Record record;
            record.data = const_cast<char*>(entry.bytes.data());
            record.length = static_cast<int>(entry.bytes.size());
            expect(page->insertRecord(record, entry.rid), OK, "seed record");
            fixture.entries.push_back(entry);
            ++header->recCnt;
        }
        header->lastPage = number;
        expect(bufMgr->unPinPage(file, number, true), OK, "unpin fixture data");
    }
    expect(bufMgr->unPinPage(file, fixture.headerNo, true), OK, "unpin fixture header");
    expect(bufMgr->flushFile(file), OK, "persist fixture");
    expect(db.closeFile(file), OK, "close fixture");
    return fixture;
}

static Contents numbered(int pages, int perPage)
{
    Contents contents(pages);
    for (int p = 0; p < pages; ++p)
        for (int r = 0; r < perPage; ++r) {
            ostringstream value;
            value << p << ":" << r << string((p * 13 + r * 7) % 50 + 1, 'x');
            contents[p].push_back(value.str());
        }
    return contents;
}

static void checkCurrent(HeapFileScan& scan, const Entry& entry)
{
    Record record;
    expect(scan.getRecord(record), OK, "read scanned record");
    require(record.length == static_cast<int>(entry.bytes.size()), "record length");
    require(memcmp(record.data, entry.bytes.data(), entry.bytes.size()) == 0, "record contents");
}

static void next(HeapFileScan& scan, const Entry& entry)
{
    RID rid;
    expect(scan.scanNext(rid), OK, "scan expected record");
    require(same(rid, entry.rid), "RID order");
    checkCurrent(scan, entry);
}

static void eof(HeapFileScan& scan)
{
    RID unchanged = {777, 888};
    for (int i = 0; i < 3; ++i) {
        expect(scan.scanNext(unchanged), FILEEOF, "repeat EOF");
        require(unchanged.pageNo == 777 && unchanged.slotNo == 888, "EOF leaves output unchanged");
    }
}

static void checkAll(const Fixture& fixture)
{
    File* keeper = NULL;
    expect(db.openFile(fixture.name, keeper), OK, "retain fixture handle");
    Status status;
    {
        HeapFileScan scan(fixture.name, status);
        expect(status, OK, "open scan");
        expect(scan.startScan(0, 0, STRING, NULL, EQ), OK, "unconditional scan");
        for (size_t i = 0; i < fixture.entries.size(); ++i)
            if (fixture.entries[i].alive) next(scan, fixture.entries[i]);
        eof(scan);
    }
    expect(bufMgr->flushFile(keeper), OK, "scan leaves no pins");
    expect(db.closeFile(keeper), OK, "close retained handle");
}

static void removeFixture(const Fixture& fixture)
{ expect(destroyHeapFile(fixture.name), OK, "remove fixture"); }

static void testEmpty()
{
    Fixture single = seed("b-empty", Contents(1));
    checkAll(single); removeFixture(single);
    Fixture chain = seed("b-empty-chain", Contents(9));
    pool(2);
    checkAll(chain); removeFixture(chain);
    pool(8);
    cout << "PASS empty files, empty page chains, stable EOF" << endl;
}

static void testLarge()
{
    Fixture variable = seed("b-variable", numbered(500, 10));
    pool(2);
    checkAll(variable);
    removeFixture(variable);
    pool(8);
    Contents boundary(5);
    boundary[0].push_back(string(1, 'a'));
    boundary[2].push_back(string(1000, 'b'));
    Fixture extreme = seed("b-lengths", boundary);
    checkAll(extreme); removeFixture(extreme);
    cout << "PASS 5000 variable records, two-frame pool, 1/1000-byte boundaries" << endl;
}

template<class T> static bool compare(T a, T b, Operator op)
{
    switch (op) {
        case LT: return a < b; case LTE: return a <= b; case EQ: return a == b;
        case GTE: return a >= b; case GT: return a > b; case NE: return a != b;
    }
    return false;
}

static void testFilters()
{
    Contents contents(9);
    for (int p = 1; p < 8; p += 2) {
        contents[p].push_back("x"); // Too short to contain any filter attribute.
        for (int r = 0; r < 12; ++r) {
            int value = p * 12 + r - 45;
            float fvalue = value / 2.0f;
            char text[5]; snprintf(text, sizeof(text), "%03d", value + 100);
            string bytes(13, '\0');
            memcpy(&bytes[1], &value, sizeof(value));
            memcpy(&bytes[5], &fvalue, sizeof(fvalue));
            memcpy(&bytes[9], text, 4);
            contents[p].push_back(bytes);
        }
    }
    Fixture fixture = seed("b-filters", contents);
    pool(2);
    const int targets[] = {-100, -10, 0, 25, 100};
    for (int kind = 0; kind < 3; ++kind)
        for (int operation = LT; operation <= NE; ++operation)
            for (int t = 0; t < 5; ++t) {
                int iv = targets[t]; float fv = iv / 2.0f;
                char sv[5]; snprintf(sv, sizeof(sv), "%03d", iv + 100);
                char filterBytes[5] = {0};
                Datatype type = kind == 0 ? INTEGER : kind == 1 ? FLOAT : STRING;
                memcpy(filterBytes + 1, kind == 0 ? static_cast<void*>(&iv) :
                       kind == 1 ? static_cast<void*>(&fv) : static_cast<void*>(sv), 4);
                Status status;
                HeapFileScan scan(fixture.name, status);
                expect(status, OK, "open filtered scan");
                Operator op = static_cast<Operator>(operation);
                expect(scan.startScan(1 + 4 * kind, 4, type, filterBytes + 1, op), OK, "set filter");
                for (size_t i = 0; i < fixture.entries.size(); ++i) {
                    const Entry& entry = fixture.entries[i];
                    if (entry.bytes.size() < 13) continue;
                    bool matches;
                    if (kind == 0) { int value; memcpy(&value, entry.bytes.data() + 1, 4); matches = compare(value, iv, op); }
                    else if (kind == 1) { float value; memcpy(&value, entry.bytes.data() + 5, 4); matches = compare(value, fv, op); }
                    else matches = compare(strncmp(entry.bytes.data() + 9, sv, 4), 0, op);
                    if (matches) next(scan, entry);
                }
                eof(scan);
            }
    removeFixture(fixture); pool(8);
    cout << "PASS 90 filtered scans, all types/operators, unaligned fields, short records" << endl;
}

static void testHoles()
{
    Fixture fixture = seed("b-holes", numbered(5, 10));
    File* file = NULL;
    expect(db.openFile(fixture.name, file), OK, "open holes fixture");
    int removed = 0;
    for (size_t i = 0; i < fixture.entries.size(); ++i) {
        if (i < 10 || (i >= 20 && i < 30) || i >= 40 || i % 3 == 0) {
            Page* page = NULL;
            expect(bufMgr->readPage(file, fixture.entries[i].rid.pageNo, page), OK, "pin hole page");
            expect(page->deleteRecord(fixture.entries[i].rid), OK, "delete fixture slot");
            expect(bufMgr->unPinPage(file, fixture.entries[i].rid.pageNo, true), OK, "unpin hole page");
            fixture.entries[i].alive = false;
            ++removed;
        }
    }
    Page* rawHeader = NULL;
    expect(bufMgr->readPage(file, fixture.headerNo, rawHeader), OK, "pin holes header");
    reinterpret_cast<FileHdrPage*>(rawHeader)->recCnt -= removed;
    expect(bufMgr->unPinPage(file, fixture.headerNo, true), OK, "unpin holes header");
    expect(db.closeFile(file), OK, "close holes fixture");
    checkAll(fixture); removeFixture(fixture);
    cout << "PASS deleted slots and empty first/middle/last pages" << endl;
}

static void testMarks()
{
    Fixture fixture = seed("b-marks", numbered(4, 5));
    Status status;
    {
        HeapFileScan scan(fixture.name, status);
        expect(status, OK, "open mark scan");
        expect(scan.markScan(), OK, "mark before first");
        next(scan, fixture.entries[0]); next(scan, fixture.entries[1]);
        expect(scan.resetScan(), OK, "reset before first");
        next(scan, fixture.entries[0]);
        expect(scan.markScan(), OK, "mark first record");
        next(scan, fixture.entries[1]);
        expect(scan.resetScan(), OK, "same-page reset");
        checkCurrent(scan, fixture.entries[0]);
        for (size_t i = 1; i < fixture.entries.size(); ++i) next(scan, fixture.entries[i]);
        eof(scan);
        expect(scan.resetScan(), OK, "cross-page reset");
        checkCurrent(scan, fixture.entries[0]);
        for (size_t i = 1; i < fixture.entries.size(); ++i) next(scan, fixture.entries[i]);
        eof(scan);
        expect(scan.markScan(), OK, "mark EOF");
        expect(scan.resetScan(), OK, "reset EOF"); eof(scan);
    }
    removeFixture(fixture);
    cout << "PASS before-first, same-page, cross-page, and EOF marks" << endl;
}

static void testReuse()
{
    Fixture fixture = seed("b-reuse", numbered(3, 5));
    Status status;
    {
        HeapFileScan scan(fixture.name, status);
        expect(status, OK, "open reusable scan");
        next(scan, fixture.entries[0]); next(scan, fixture.entries[1]);
        for (int round = 0; round < 3; ++round) {
            expect(scan.endScan(), OK, "end reusable scan");
            expect(scan.endScan(), OK, "repeat end scan");
            expect(scan.startScan(0, 0, STRING, NULL, EQ), OK, "restart scan");
            for (size_t i = 0; i < fixture.entries.size(); ++i) next(scan, fixture.entries[i]);
            eof(scan);
        }
    }
    removeFixture(fixture);
    cout << "PASS endScan/startScan reuse from partial scan and EOF" << endl;
}

static void testDelete()
{
    Fixture fixture = seed("b-delete", numbered(7, 10));
    Status status;
    {
        HeapFileScan scan(fixture.name, status);
        expect(status, OK, "open deleting scan");
        for (size_t i = 0; i < fixture.entries.size(); ++i) {
            next(scan, fixture.entries[i]);
            expect(scan.deleteRecord(), OK, "delete returned record");
            require(scan.getRecCnt() == static_cast<int>(fixture.entries.size() - i - 1), "record count after delete");
            fixture.entries[i].alive = false;
        }
        eof(scan);
    }
    checkAll(fixture); removeFixture(fixture);
    cout << "PASS deleting every scanned record across page boundaries" << endl;
}

static void testDirty()
{
    Fixture fixture = seed("b-dirty", numbered(12, 5));
    pool(2);
    Status status;
    {
        HeapFileScan scan(fixture.name, status);
        expect(status, OK, "open modifying scan");
        for (size_t i = 0; i < fixture.entries.size(); ++i) {
            next(scan, fixture.entries[i]);
            Record record;
            expect(scan.getRecord(record), OK, "read record for update");
            static_cast<char*>(record.data)[0] = '!';
            fixture.entries[i].bytes[0] = '!';
            expect(scan.markDirty(), OK, "mark updated record dirty");
        }
        eof(scan);
    }
    pool(2); checkAll(fixture); removeFixture(fixture); pool(8);
    cout << "PASS dirty-page eviction, final-page writeback, and reopening" << endl;
}

static void testConcurrent()
{
    Fixture fixture = seed("b-interleaved", numbered(30, 5));
    pool(3);
    Status status;
    {
        HeapFileScan a(fixture.name, status); expect(status, OK, "open first scan");
        HeapFileScan b(fixture.name, status); expect(status, OK, "open second scan");
        size_t second = 0;
        for (size_t i = 0; i < fixture.entries.size(); ++i) {
            next(a, fixture.entries[i]);
            if (i % 3 == 0) next(b, fixture.entries[second++]);
        }
        eof(a);
        for (; second < fixture.entries.size(); ++second) next(b, fixture.entries[second]);
        eof(b);
    }
    checkAll(fixture); removeFixture(fixture); pool(8);
    cout << "PASS two interleaved scans with independent cursors and shared pages" << endl;
}

static void testBufferRetry()
{
    Fixture fixture = seed("b-pressure", numbered(3, 2));
    pool(3);
    File* file = NULL;
    expect(db.openFile(fixture.name, file), OK, "retain pressure file");
    Status status;
    {
        HeapFileScan scan(fixture.name, status); expect(status, OK, "open pressured scan");
        Page* first = NULL; Page* blocker = NULL;
        expect(bufMgr->readPage(file, fixture.pages[0], first), OK, "hold current page externally");
        expect(bufMgr->readPage(file, fixture.pages[2], blocker), OK, "pin blocker");
        next(scan, fixture.entries[0]); next(scan, fixture.entries[1]);
        RID sentinel = {777, 888};
        expect(scan.scanNext(sentinel), BUFFEREXCEEDED, "page transition fails when all frames are pinned");
        require(sentinel.pageNo == 777 && sentinel.slotNo == 888, "error leaves output unchanged");
        expect(bufMgr->unPinPage(file, fixture.pages[2], false), OK, "release blocker");
        for (size_t i = 2; i < fixture.entries.size(); ++i) next(scan, fixture.entries[i]);
        eof(scan);
        expect(bufMgr->unPinPage(file, fixture.pages[0], false), OK, "release external first-page pin");
    }
    expect(bufMgr->flushFile(file), OK, "retry leaves no leaked pins");
    expect(db.closeFile(file), OK, "close pressure handle");
    removeFixture(fixture); pool(8);
    cout << "PASS buffer exhaustion and retry without duplicate/skipped records" << endl;
}

static void testReadRetry()
{
    Fixture fixture = seed("b-read-error", numbered(2, 2));
    ifstream input(fixture.name.c_str(), ios::binary);
    string saved((istreambuf_iterator<char>(input)), istreambuf_iterator<char>());
    input.close();
    pool(2);
    Status status;
    {
        HeapFileScan scan(fixture.name, status); expect(status, OK, "open read-error scan");
        next(scan, fixture.entries[0]); next(scan, fixture.entries[1]);
        require(truncate(fixture.name.c_str(), fixture.pages[1] * PAGESIZE) == 0, "truncate only fixture tail");
        RID sentinel = {777, 888};
        expect(scan.scanNext(sentinel), UNIXERR, "propagate page read error");
        require(sentinel.pageNo == 777 && sentinel.slotNo == 888, "I/O error preserves output");
        ofstream restore(fixture.name.c_str(), ios::binary | ios::trunc);
        restore.write(saved.data(), saved.size()); restore.close();
        require(!restore.fail(), "restore fixture bytes");
        next(scan, fixture.entries[2]); next(scan, fixture.entries[3]); eof(scan);
    }
    removeFixture(fixture); pool(8);
    cout << "PASS real page-read failure and retry at the pending next page" << endl;
}

static void testInvalid()
{
    Status status;
    {
        HeapFileScan scan("b-missing", status);
        require(status != OK, "missing file rejected");
        RID rid = {777, 888};
        expect(scan.scanNext(rid), BADFILEPTR, "failed construction is safe to scan");
    }
    for (int kind = 0; kind < 3; ++kind) {
        Fixture fixture = seed("b-bad-link", numbered(1, 1));
        File* file = NULL; Page* page = NULL;
        expect(db.openFile(fixture.name, file), OK, "open invalid-link fixture");
        expect(bufMgr->readPage(file, fixture.pages[0], page), OK, "pin invalid-link page");
        expect(page->setNextPage(kind == 0 ? 0 : kind == 1 ? fixture.headerNo : fixture.pages[0]), OK, "set invalid link");
        expect(bufMgr->unPinPage(file, fixture.pages[0], true), OK, "unpin invalid-link page");
        expect(db.closeFile(file), OK, "close invalid-link fixture");
        {
            HeapFileScan scan(fixture.name, status); expect(status, OK, "open invalid-link scan");
            next(scan, fixture.entries[0]);
            RID rid = {777, 888};
            expect(scan.scanNext(rid), BADPAGENO, "reject zero/header/self link");
            require(rid.pageNo == 777 && rid.slotNo == 888, "invalid link preserves output");
        }
        removeFixture(fixture);
    }
    cout << "PASS failed opens and invalid immediate page links" << endl;
}

int main()
{
    pool(8);
    testEmpty(); testLarge(); testFilters(); testHoles(); testMarks(); testReuse();
    testDelete(); testDirty(); testConcurrent(); testBufferRetry(); testReadRetry(); testInvalid();
    delete bufMgr; bufMgr = NULL;
    cout << "All 12 B test groups passed. Assertions: " << checks << endl;
    return 0;
}
