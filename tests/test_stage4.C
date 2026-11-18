// Full integration tests for the Stage 4 heap-file specification.
#include "heapfile.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// The supplied heapfile.h leaves these declarations to each caller.
extern Status createHeapFile(std::string fileName);
extern Status destroyHeapFile(std::string fileName);

DB db;
BufMgr* bufMgr = NULL;
static unsigned long assertions = 0;
static int groups = 0;
static std::string executable;

static void require(bool yes, const char* expr, int line)
{
    ++assertions;
    if (!yes) {
        std::cerr << "FAIL line " << line << ": " << expr << std::endl;
        std::exit(2);
    }
}

static void statusIs(Status got, Status expected, const char* expr, int line)
{
    ++assertions;
    if (got != expected) {
        std::cerr << "FAIL line " << line << ": " << expr
                  << " returned " << got << ", expected " << expected << '\n';
        Error error;
        error.print(got);
        std::exit(2);
    }
}

#define CHECK(expr) require((expr), #expr, __LINE__)
#define EXPECT(expr, wanted) statusIs((expr), (wanted), #expr, __LINE__)
#define CALL(expr) EXPECT(expr, OK)

static void passed(const char* name)
{
    ++groups;
    std::cout << "PASS " << groups << ": " << name << std::endl;
}

static void pool(int frames)
{
    delete bufMgr;
    bufMgr = new BufMgr(frames);
}

static bool sameRid(const RID& a, const RID& b)
{
    return a.pageNo == b.pageNo && a.slotNo == b.slotNo;
}

static std::vector<char> payload(int id, int len)
{
    std::vector<char> bytes(len);
    for (int i = 0; i < len; ++i)
        bytes[i] = static_cast<char>((id * 31u + i * 17u) % 251);
    if (len >= static_cast<int>(sizeof(id)))
        std::memcpy(bytes.data(), &id, sizeof(id));
    return bytes;
}

static void equalRecord(const Record& rec, const std::vector<char>& expected)
{
    CHECK(rec.length == static_cast<int>(expected.size()));
    CHECK(std::memcmp(rec.data, expected.data(), expected.size()) == 0);
}

static int recordId(const Record& rec)
{
    CHECK(rec.length >= static_cast<int>(sizeof(int)));
    int id;
    std::memcpy(&id, rec.data, sizeof(id));
    return id;
}

static RID add(InsertFileScan& insert, const std::vector<char>& bytes)
{
    Record rec = {const_cast<char*>(bytes.data()), static_cast<int>(bytes.size())};
    RID rid = NULLRID;
    CALL(insert.insertRecord(rec, rid));
    CHECK(rid.pageNo > 1 && rid.slotNo >= 0);
    return rid;
}

// Only call after closing heap handles. Verify persisted metadata, the complete
// linked list, every page's live record count, and absence of leaked buffer pins.
static FileHdrPage inspect(const std::string& name, int count)
{
    File* file = NULL;
    CALL(db.openFile(name, file));
    CALL(bufMgr->flushFile(file));
    int hdrNo;
    CALL(file->getFirstPage(hdrNo));
    Page raw;
    CALL(file->readPage(hdrNo, &raw));
    FileHdrPage hdr;
    std::memcpy(&hdr, &raw, sizeof(hdr));
    CHECK(hdr.recCnt == count);
    CHECK(std::string(hdr.fileName) == name);
    CHECK(hdr.pageCnt >= 2);
    std::set<int> seen;
    int pageNo = hdr.firstPage;
    int total = 0, last = -1;
    while (pageNo != -1) {
        CHECK(pageNo > 0 && pageNo != hdrNo);
        CHECK(seen.insert(pageNo).second);
        CALL(file->readPage(pageNo, &raw));
        RID rid;
        Status status = raw.firstRecord(rid);
        while (status == OK) {
            CHECK(rid.pageNo == pageNo);
            ++total;
            status = raw.nextRecord(rid, rid);
        }
        CHECK(status == ENDOFPAGE || status == NORECORDS);
        last = pageNo;
        CALL(raw.getNextPage(pageNo));
    }
    CHECK(last == hdr.lastPage);
    CHECK(static_cast<int>(seen.size()) + 1 == hdr.pageCnt);
    CHECK(total == count);
    CALL(db.closeFile(file));
    return hdr;
}

static void populate(const char* name, int count, int len)
{
    CALL(createHeapFile(name));
    Status status;
    InsertFileScan insert(name, status);
    CALL(status);
    for (int i = 0; i < count; ++i) add(insert, payload(i, len));
    CHECK(insert.getRecCnt() == count);
}

static int nextId(HeapFileScan& scan)
{
    RID rid;
    Record rec;
    CALL(scan.scanNext(rid));
    CALL(scan.getRecord(rec));
    return recordId(rec);
}

static void lifecycle()
{
    EXPECT(createHeapFile(""), BADFILE);
    EXPECT(createHeapFile(std::string("ab\0cd", 5)), BADFILE);
    EXPECT(createHeapFile(std::string(MAXNAMESIZE, 'x')), NAMETOOLONG);
    EXPECT(destroyHeapFile(""), BADFILE);
    EXPECT(createHeapFile("missing/file"), UNIXERR);
    Status status;
    {
        HeapFile missing("missing", status);
        EXPECT(status, UNIXERR);
        Record rec;
        EXPECT(missing.getRecord(NULLRID, rec), BADFILEPTR);
    }
    CALL(createHeapFile("empty"));
    EXPECT(createHeapFile("empty"), FILEEXISTS);
    FileHdrPage hdr = inspect("empty", 0);
    CHECK(hdr.pageCnt == 2 && hdr.firstPage == hdr.lastPage);
    struct stat info;
    CHECK(stat("empty", &info) == 0);
    CHECK(info.st_size == static_cast<off_t>(3 * PAGESIZE));
    {
        HeapFileScan scan("empty", status);
        CALL(status);
        EXPECT(destroyHeapFile("empty"), FILEOPEN);
        CALL(scan.startScan(-1, -1, STRING, NULL, EQ));
        RID rid = {777, 888};
        EXPECT(scan.scanNext(rid), FILEEOF);
        CHECK(rid.pageNo == 777 && rid.slotNo == 888);
        EXPECT(scan.scanNext(rid), FILEEOF);
        CALL(scan.endScan());
        CALL(scan.endScan());
    }
    inspect("empty", 0);
    CALL(destroyHeapFile("empty"));
    std::string longest(MAXNAMESIZE - 1, 'x');
    CALL(createHeapFile(longest));
    inspect(longest, 0);
    CALL(destroyHeapFile(longest));
    passed("creation, destruction, empty scans, names, failed construction");
}

static void fixedRecords()
{
    pool(3);
    const int count = 10000;
    CALL(createHeapFile("fixed"));
    std::vector<RID> rids;
    Status status;
    {
        InsertFileScan insert("fixed", status);
        CALL(status);
        for (int i = 0; i < count; ++i) rids.push_back(add(insert, payload(i, 32)));
        CHECK(insert.getRecCnt() == count);
    }
    CHECK(inspect("fixed", count).pageCnt > 300);
    {
        HeapFile file("fixed", status);
        CALL(status);
        for (int i = 0; i < count; ++i) {
            int index = (i * 7919) % count;
            Record rec;
            CALL(file.getRecord(rids[index], rec));
            equalRecord(rec, payload(index, 32));
        }
    }
    {
        HeapFileScan scan("fixed", status);
        CALL(status);
        CALL(scan.startScan(0, 0, STRING, NULL, EQ));
        for (int i = 0; i < count; ++i) {
            RID rid;
            Record rec;
            CALL(scan.scanNext(rid));
            CHECK(sameRid(rid, rids[i]));
            CALL(scan.getRecord(rec));
            equalRecord(rec, payload(i, 32));
        }
        RID rid;
        EXPECT(scan.scanNext(rid), FILEEOF);
        EXPECT(scan.scanNext(rid), FILEEOF);
    }
    inspect("fixed", count);
    CALL(destroyHeapFile("fixed"));
    passed("10,000 fixed records, random RID reads, multi-page scans, disk state");
}

static void variableRecords()
{
    const int maxLen = PAGESIZE - DPFIXED - sizeof(slot_t);
    CALL(createHeapFile("variable"));
    std::vector<std::vector<char> > values;
    std::vector<RID> rids;
    Status status;
    {
        InsertFileScan insert("variable", status);
        CALL(status);
        RID rid = {123, 456};
        char byte = 1;
        Record rec = {&byte, 0};
        EXPECT(insert.insertRecord(rec, rid), INVALIDRECLEN);
        rec.length = -1;
        EXPECT(insert.insertRecord(rec, rid), INVALIDRECLEN);
        rec.length = maxLen + 1;
        EXPECT(insert.insertRecord(rec, rid), INVALIDRECLEN);
        rec.length = INT_MAX;
        EXPECT(insert.insertRecord(rec, rid), INVALIDRECLEN);
        rec.length = 1;
        rec.data = NULL;
        EXPECT(insert.insertRecord(rec, rid), BADRECPTR);
        CHECK(rid.pageNo == 123 && rid.slotNo == 456);
        CHECK(insert.getRecCnt() == 0);
        for (int i = 0; i < 1200; ++i) {
            values.push_back(payload(i, i == 0 ? maxLen : 1 + (i * 97) % maxLen));
            rids.push_back(add(insert, values.back()));
        }
    }
    {
        HeapFile file("variable", status);
        CALL(status);
        Record rec;
        for (int i = 1199; i >= 0; --i) {
            CALL(file.getRecord(rids[i], rec));
            equalRecord(rec, values[i]);
        }
        RID bad = {1, 0};
        EXPECT(file.getRecord(bad, rec), BADPAGENO);
        bad.pageNo = 0;
        EXPECT(file.getRecord(bad, rec), BADPAGENO);
        bad = rids[0]; bad.slotNo = -1;
        EXPECT(file.getRecord(bad, rec), INVALIDSLOTNO);
        bad.slotNo = INT_MIN;
        EXPECT(file.getRecord(bad, rec), INVALIDSLOTNO);
        bad.slotNo = INT_MAX;
        EXPECT(file.getRecord(bad, rec), INVALIDSLOTNO);
        bad.pageNo = 100000; bad.slotNo = 0;
        EXPECT(file.getRecord(bad, rec), UNIXERR);
        CALL(file.getRecord(rids[0], rec));
        equalRecord(rec, values[0]);
    }
    {
        HeapFileScan scan("variable", status);
        CALL(status);
        for (size_t i = 0; i < values.size(); ++i) {
            RID rid;
            Record rec;
            CALL(scan.scanNext(rid));
            CALL(scan.getRecord(rec));
            CHECK(sameRid(rid, rids[i]));
            equalRecord(rec, values[i]);
        }
        RID rid;
        EXPECT(scan.scanNext(rid), FILEEOF);
    }
    inspect("variable", 1200);
    CALL(destroyHeapFile("variable"));
    passed("variable lengths, maximum-size records, invalid inputs, read recovery");
}

template <class T> static bool expectedMatch(T a, T b, int op)
{
    // Independent oracle uses C++ built-in comparisons, with all six results
    // evaluated rather than the implementation's comparator dispatch.
    const bool result[] = {a < b, a <= b, a == b, a >= b, a > b, a != b};
    return result[op];
}

static void filters()
{
    pool(4);
    const int integers[] = {INT_MIN, -40, -1, 0, 1, 40, INT_MAX};
    const float floats[] = {-std::numeric_limits<float>::infinity(), -2.5f, 0.f,
        1.5f, 7.f, std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::quiet_NaN()};
    const char* strings[] = {"aaa", "abc", "abcd", "abcx", "bcd", "zzz", ""};
    CALL(createHeapFile("filters"));
    Status status;
    {
        InsertFileScan insert("filters", status);
        CALL(status);
        for (int round = 0; round < 60; ++round) {
            for (int j = 0; j < 7; ++j) {
                std::vector<char> bytes(17, 0);
                bytes[0] = static_cast<char>(j);
                std::memcpy(bytes.data() + 1, &integers[j], 4);
                std::memcpy(bytes.data() + 5, &floats[j], 4);
                std::strcpy(bytes.data() + 9, strings[j]);
                add(insert, bytes);
            }
            add(insert, std::vector<char>(1, 's')); // shorter than each field
        }
    }
    HeapFileScan* scan = new HeapFileScan("filters", status);
    CALL(status);
    for (int dtype = 0; dtype < 3; ++dtype) {
        for (int op = 0; op < 6; ++op) {
            for (int target = 0; target < 7; ++target) {
                // The comparison value is intentionally unaligned too.
                char filterBytes[16] = {};
                int offset = dtype == 0 ? 1 : dtype == 1 ? 5 : 9;
                int len = dtype == 2 ? 8 : 4;
                Datatype type = dtype == 0 ? INTEGER : dtype == 1 ? FLOAT : STRING;
                if (dtype == 0) std::memcpy(filterBytes + 1, &integers[target], 4);
                if (dtype == 1) std::memcpy(filterBytes + 1, &floats[target], 4);
                if (dtype == 2) std::strcpy(filterBytes + 1, strings[target]);
                CALL(scan->startScan(offset, len, type, filterBytes + 1,
                                     static_cast<Operator>(op)));
                std::vector<int> expected;
                for (int round = 0; round < 60; ++round) {
                    for (int j = 0; j < 7; ++j) {
                        bool match = dtype == 0 ? expectedMatch(integers[j], integers[target], op)
                            : dtype == 1 ? expectedMatch(floats[j], floats[target], op)
                            : expectedMatch(std::string(strings[j]), std::string(strings[target]), op);
                        if (match) expected.push_back(j);
                    }
                }
                size_t seen = 0;
                RID rid;
                Status s;
                while ((s = scan->scanNext(rid)) == OK) {
                    Record rec;
                    CALL(scan->getRecord(rec));
                    CHECK(seen < expected.size());
                    CHECK(static_cast<unsigned char*>(rec.data)[0] == expected[seen++]);
                }
                EXPECT(s, FILEEOF);
                CHECK(seen == expected.size());
            }
        }
    }
    delete scan;
    inspect("filters", 480);
    CALL(destroyHeapFile("filters"));
    passed("126 filtered scans: int/float/string x six operators, unaligned data, NaN");
}

static void scanState()
{
    populate("state", 120, 100);
    Status status;
    {
        HeapFileScan scan("state", status);
        CALL(status);
        Record rec;
        EXPECT(scan.getRecord(rec), BADPAGENO);
        EXPECT(scan.deleteRecord(), BADPAGENO);
        EXPECT(scan.resetScan(), BADSCANID);
        CALL(scan.startScan(0, 0, STRING, NULL, EQ));
        CALL(scan.markScan());
        for (int i = 0; i < 32; ++i) CHECK(nextId(scan) == i);
        CALL(scan.resetScan());
        CHECK(nextId(scan) == 0);
        CALL(scan.markScan());
        CHECK(nextId(scan) == 1);
        CALL(scan.resetScan());
        CALL(scan.getRecord(rec));
        CHECK(recordId(rec) == 0);
        CHECK(nextId(scan) == 1);
        for (int i = 2; i <= 14; ++i) CHECK(nextId(scan) == i);
        CALL(scan.markScan());
        for (int i = 15; i < 120; ++i) CHECK(nextId(scan) == i);
        RID rid;
        EXPECT(scan.scanNext(rid), FILEEOF);
        CALL(scan.resetScan());
        CALL(scan.getRecord(rec));
        CHECK(recordId(rec) == 14);
        CHECK(nextId(scan) == 15);
        int bound = 17;
        const char* filter = reinterpret_cast<const char*>(&bound);
        EXPECT(scan.startScan(-1, 4, INTEGER, filter, EQ), BADSCANPARM);
        EXPECT(scan.startScan(0, 0, INTEGER, filter, EQ), BADSCANPARM);
        EXPECT(scan.startScan(0, 2, INTEGER, filter, EQ), BADSCANPARM);
        EXPECT(scan.startScan(0, 2, FLOAT, filter, EQ), BADSCANPARM);
        EXPECT(scan.startScan(INT_MAX, 4, INTEGER, filter, EQ), BADSCANPARM);
        EXPECT(scan.startScan(0, 4, static_cast<Datatype>(3), filter, EQ), BADSCANPARM);
        EXPECT(scan.startScan(0, 4, INTEGER, filter, static_cast<Operator>(6)), BADSCANPARM);
        CHECK(nextId(scan) == 16); // rejected start must not reset an existing scan
        CALL(scan.startScan(0, 4, INTEGER, filter, GTE));
        CHECK(nextId(scan) == 17);
        CALL(scan.startScan(0, 0, STRING, NULL, EQ));
        CHECK(nextId(scan) == 0);
        while (scan.scanNext(rid) == OK) {}
        CALL(scan.markScan());
        EXPECT(scan.scanNext(rid), FILEEOF);
        CALL(scan.endScan());
        EXPECT(scan.getRecord(rec), BADPAGENO);
        EXPECT(scan.markDirty(), BADPAGENO);
        CALL(scan.resetScan());
        EXPECT(scan.scanNext(rid), FILEEOF);
        CALL(scan.endScan());
        CALL(scan.startScan(0, 0, STRING, NULL, EQ));
        CHECK(nextId(scan) == 0);
    }
    inspect("state", 120);
    CALL(destroyHeapFile("state"));
    passed("scan reuse, mark/reset before first and across pages/EOF, bad predicates");
}

static void deletion()
{
    populate("delete", 180, 100);
    Status status;
    std::set<int> remaining;
    for (int i = 0; i < 180; ++i)
        if (!(i < 18 || (i >= 63 && i < 99) || i >= 171 || i % 7 == 0))
            remaining.insert(i);
    {
        HeapFileScan scan("delete", status);
        CALL(status);
        RID rid;
        Status s;
        int seen = 0;
        while ((s = scan.scanNext(rid)) == OK) {
            Record rec;
            CALL(scan.getRecord(rec));
            int id = recordId(rec);
            CHECK(id == seen++);
            if (remaining.count(id) == 0) {
                CALL(scan.deleteRecord());
                int count = scan.getRecCnt();
                CHECK(scan.deleteRecord() != OK);
                CHECK(scan.getRecCnt() == count);
            }
        }
        EXPECT(s, FILEEOF);
        CHECK(seen == 180);
        CHECK(scan.getRecCnt() == static_cast<int>(remaining.size()));
    }
    inspect("delete", remaining.size());
    {
        HeapFileScan scan("delete", status);
        CALL(status);
        RID rid;
        for (std::set<int>::const_iterator it = remaining.begin(); it != remaining.end(); ++it) {
            CHECK(nextId(scan) == *it);
            CALL(scan.deleteRecord());
        }
        EXPECT(scan.scanNext(rid), FILEEOF);
        CHECK(scan.getRecCnt() == 0);
        CALL(scan.startScan(0, 0, STRING, NULL, EQ));
        EXPECT(scan.scanNext(rid), FILEEOF);
    }
    inspect("delete", 0);
    {
        InsertFileScan insert("delete", status);
        CALL(status);
        for (int i = 0; i < 30; ++i) add(insert, payload(i, 100));
    }
    {
        HeapFileScan scan("delete", status);
        CALL(status);
        for (int i = 0; i < 30; ++i) CHECK(nextId(scan) == i);
        RID rid;
        EXPECT(scan.scanNext(rid), FILEEOF);
    }
    inspect("delete", 30);
    CALL(destroyHeapFile("delete"));
    passed("scan-time deletion, empty first/middle/last pages, delete-all and reinsert");
}

static void dirtyUpdates()
{
    populate("dirty", 240, 40);
    Status status;
    {
        HeapFileScan scan("dirty", status);
        CALL(status);
        RID rid;
        for (int i = 0; i < 240; ++i) {
            CALL(scan.scanNext(rid));
            Record rec;
            CALL(scan.getRecord(rec));
            if (i == 3) CALL(scan.markScan());
            if (i % 3 == 0) {
                std::vector<char> changed = payload(10000 + i, 40);
                std::memcpy(rec.data, changed.data(), changed.size());
                CALL(scan.markDirty());
            }
        }
        CALL(scan.resetScan());
        Record rec;
        CALL(scan.getRecord(rec));
        equalRecord(rec, payload(10003, 40));
    }
    {
        HeapFileScan scan("dirty", status);
        CALL(status);
        for (int i = 0; i < 240; ++i) {
            RID rid;
            Record rec;
            CALL(scan.scanNext(rid));
            CALL(scan.getRecord(rec));
            equalRecord(rec, payload(i % 3 == 0 ? i + 10000 : i, 40));
        }
    }
    inspect("dirty", 240);
    CALL(destroyHeapFile("dirty"));
    passed("markDirty updates persist through eviction, reset, close and reopen");
}

static void simultaneous()
{
    pool(6);
    CALL(createHeapFile("shared"));
    Status status;
    {
        InsertFileScan a("shared", status);
        CALL(status);
        {
            InsertFileScan b("shared", status);
            CALL(status);
            for (int i = 0; i < 200; ++i) add(i % 2 == 0 ? a : b, payload(i, 200));
            CHECK(a.getRecCnt() == 200 && b.getRecCnt() == 200);
        }
        add(a, payload(200, 200));
        HeapFileScan scan("shared", status);
        CALL(status);
        CHECK(scan.getRecCnt() == 201);
        CHECK(nextId(scan) == 0);
    }
    inspect("shared", 201);
    {
        HeapFileScan a("shared", status);
        CALL(status);
        HeapFileScan b("shared", status);
        CALL(status);
        int pivot = 100;
        CALL(b.startScan(0, 4, INTEGER, reinterpret_cast<char*>(&pivot), GTE));
        for (int i = 0; i < 101; ++i) {
            CHECK(nextId(a) == i);
            CHECK(nextId(b) == i + 100);
        }
        CALL(b.endScan());
        for (int i = 101; i < 201; ++i) CHECK(nextId(a) == i);
    }
    inspect("shared", 201);
    CALL(destroyHeapFile("shared"));
    passed("two interleaved insert handles and independent simultaneous scans");
}

static void allocationFailure()
{
    pool(1);
    EXPECT(createHeapFile("failed"), BUFFEREXCEEDED);
    CHECK(access("failed", F_OK) != 0);
    pool(3);
    populate("pressure", 2, 400);
    pool(1);
    Status status;
    {
        HeapFile failed("pressure", status);
        EXPECT(status, BUFFEREXCEEDED);
        // Must be released already, before the failed object is destroyed.
        inspect("pressure", 2);
    }
    pool(2);
    {
        InsertFileScan insert("pressure", status);
        CALL(status);
        std::vector<char> bytes = payload(2, 400);
        Record rec = {bytes.data(), 400};
        RID rid = {123, 456};
        EXPECT(insert.insertRecord(rec, rid), BUFFEREXCEEDED);
        CHECK(rid.pageNo == 123 && rid.slotNo == 456);
        CHECK(insert.getRecCnt() == 2);
    }
    CHECK(inspect("pressure", 2).pageCnt == 2);
    pool(3);
    {
        InsertFileScan insert("pressure", status);
        CALL(status);
        File* block = NULL;
        CALL(db.createFile("block"));
        CALL(db.openFile("block", block));
        Page* page;
        int pageNo;
        CALL(bufMgr->allocPage(block, pageNo, page));
        std::vector<char> bytes = payload(2, 400);
        Record rec = {bytes.data(), 400};
        RID rid;
        EXPECT(insert.insertRecord(rec, rid), BUFFEREXCEEDED);
        CHECK(insert.getRecCnt() == 2);
        CALL(bufMgr->unPinPage(block, pageNo, true));
        CALL(insert.insertRecord(rec, rid));
        CHECK(insert.getRecCnt() == 3);
        CALL(db.closeFile(block));
        CALL(db.destroyFile("block"));
    }
    inspect("pressure", 3);
    CALL(destroyHeapFile("pressure"));
    passed("one/two/three-frame exhaustion, failed-create cleanup, insert retry");
}

static void scanReadFailure()
{
    pool(3);
    populate("retry", 6, 400);
    Status status;
    {
        HeapFile held("retry", status); // retains a second pin on the first page
        CALL(status);
        HeapFileScan scan("retry", status);
        CALL(status);
        CHECK(nextId(scan) == 0);
        CHECK(nextId(scan) == 1);
        File* block;
        CALL(db.createFile("block"));
        CALL(db.openFile("block", block));
        int pageNo;
        Page* page;
        CALL(bufMgr->allocPage(block, pageNo, page));
        RID rid;
        EXPECT(scan.scanNext(rid), BUFFEREXCEEDED);
        CALL(bufMgr->unPinPage(block, pageNo, true));
        for (int i = 2; i < 6; ++i) CHECK(nextId(scan) == i);
        EXPECT(scan.scanNext(rid), FILEEOF);
        CALL(db.closeFile(block));
        CALL(db.destroyFile("block"));
    }
    inspect("retry", 6);
    CALL(destroyHeapFile("retry"));
    passed("failed scan page transition retries without skipping or repeating records");
}

struct ExpectedRecord {
    RID rid;
    std::vector<char> bytes;
};

static void verifyModel(const char* name, const std::map<int, ExpectedRecord>& model)
{
    Status status;
    HeapFileScan scan(name, status);
    CALL(status);
    CHECK(scan.getRecCnt() == static_cast<int>(model.size()));
    std::set<int> seen;
    RID rid;
    while ((status = scan.scanNext(rid)) == OK) {
        Record rec;
        CALL(scan.getRecord(rec));
        int id = recordId(rec);
        std::map<int, ExpectedRecord>::const_iterator it = model.find(id);
        CHECK(it != model.end());
        CHECK(seen.insert(id).second);
        CHECK(sameRid(rid, it->second.rid));
        equalRecord(rec, it->second.bytes);
    }
    EXPECT(status, FILEEOF);
    CHECK(seen.size() == model.size());
}

static void randomModel()
{
    pool(5);
    for (unsigned int seed = 564; seed < 567; ++seed) {
        std::mt19937 rng(seed);
        CALL(createHeapFile("random"));
        std::map<int, ExpectedRecord> model;
        int next = 0;
        Status status;
        {
            InsertFileScan insert("random", status);
            CALL(status);
            HeapFileScan edit("random", status);
            CALL(status);
            for (int op = 0; op < 4000; ++op) {
                unsigned int action = rng() % 100;
                if (model.empty() || action < 50) {
                    ExpectedRecord value;
                    value.bytes = payload(next, 4 + rng() % 900);
                    value.rid = add(insert, value.bytes);
                    model[next++] = value;
                } else {
                    std::map<int, ExpectedRecord>::iterator it = model.begin();
                    std::advance(it, rng() % model.size());
                    Record rec;
                    CALL(static_cast<HeapFile&>(edit).getRecord(it->second.rid, rec));
                    equalRecord(rec, it->second.bytes);
                    if (action < 80) {
                        CALL(edit.deleteRecord());
                        model.erase(it);
                    } else if (action < 90) {
                        // Keep the identifier but change remaining bytes in place.
                        for (size_t j = 4; j < it->second.bytes.size(); ++j)
                            it->second.bytes[j] ^= 0x55;
                        std::memcpy(rec.data, it->second.bytes.data(), rec.length);
                        CALL(edit.markDirty());
                    }
                }
                CHECK(insert.getRecCnt() == static_cast<int>(model.size()));
                if (op % 200 == 0) verifyModel("random", model);
            }
        }
        verifyModel("random", model);
        inspect("random", model.size());
        CALL(destroyHeapFile("random"));
    }
    passed("12,000 deterministic mixed operations against independent record/RID model");
}

static void aliasInsert()
{
    pool(3);
    CALL(createHeapFile("alias"));
    Status status;
    {
        InsertFileScan insert("alias", status);
        CALL(status);
        RID first = add(insert, payload(0, 400));
        for (int i = 1; i < 8; ++i) add(insert, payload(i, 400));
        Record rec;
        CALL(insert.getRecord(first, rec));
        RID copy;
        CALL(insert.insertRecord(rec, copy));
        CALL(insert.getRecord(copy, rec));
        equalRecord(rec, payload(0, 400));
    }
    inspect("alias", 9);
    CALL(destroyHeapFile("alias"));
    passed("insertion from a record pointer into an evictable page of the same file");
}

static void childPersistence(bool write)
{
    pool(3);
    Status status;
    if (write) {
        populate("persist", 250, 93);
    } else {
        HeapFileScan scan("persist", status);
        CALL(status);
        CHECK(scan.getRecCnt() == 250);
        for (int i = 0; i < 250; ++i) {
            RID rid;
            Record rec;
            CALL(scan.scanNext(rid));
            CALL(scan.getRecord(rec));
            equalRecord(rec, payload(i, 93));
        }
        RID rid;
        EXPECT(scan.scanNext(rid), FILEEOF);
    }
    inspect("persist", 250);
    delete bufMgr;
    bufMgr = NULL;
}

static void runChild(const char* argument)
{
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        execl(executable.c_str(), executable.c_str(), argument, static_cast<char*>(NULL));
        _exit(127);
    }
    int result = 0;
    CHECK(waitpid(child, &result, 0) == child);
    CHECK(WIFEXITED(result) && WEXITSTATUS(result) == 0);
}


static void resetReadFailure()
{
    pool(3);
    populate("reset-retry", 6, 400);
    Status status;
    for (int retryMethod = 0; retryMethod < 2; ++retryMethod) {
        HeapFileScan scan("reset-retry", status);
        CALL(status);
        CHECK(nextId(scan) == 0);
        CALL(scan.markScan());
        RID tail;
        for (int i = 1; i <= 4; ++i) {
            CALL(scan.scanNext(tail));
            Record rec;
            CALL(scan.getRecord(rec));
            CHECK(recordId(rec) == i);
        }
        File* file = NULL;
        CALL(db.openFile("reset-retry", file));
        Page* held = NULL;
        CALL(bufMgr->readPage(file, tail.pageNo, held));
        CALL(db.createFile("reset-block"));
        File* block = NULL;
        CALL(db.openFile("reset-block", block));
        int blockNo;
        Page* blocked = NULL;
        CALL(bufMgr->allocPage(block, blockNo, blocked));
        blocked->init(blockNo);
        EXPECT(scan.resetScan(), BUFFEREXCEEDED);
        Record rec;
        EXPECT(scan.getRecord(rec), BADPAGENO);
        EXPECT(scan.markDirty(), BADPAGENO);
        CALL(bufMgr->unPinPage(block, blockNo, true));
        if (retryMethod == 0) {
            CALL(scan.resetScan());
            CALL(scan.getRecord(rec));
            CHECK(recordId(rec) == 0);
        }
        // Retrying either resetScan or scanNext must honor the saved cursor.
        CHECK(nextId(scan) == 1);
        CALL(bufMgr->unPinPage(file, tail.pageNo, false));
        CALL(db.closeFile(file));
        CALL(db.closeFile(block));
        CALL(db.destroyFile("reset-block"));
    }
    inspect("reset-retry", 6);
    CALL(destroyHeapFile("reset-retry"));
    passed("failed reset releases stale pointers and preserves the marked cursor on retry");
}

class HeaderProbe : public InsertFileScan {
public:
    HeaderProbe(const char* name, Status& status) : InsertFileScan(name, status) {}
    FileHdrPage& header() { return *headerPage; }
};

static void headerLimits()
{
    pool(3);
    CALL(createHeapFile("limits"));
    Status status;
    {
        HeaderProbe insert("limits", status);
        CALL(status);
        add(insert, payload(1, PAGESIZE - DPFIXED - sizeof(slot_t)));
        int pages = insert.header().pageCnt;
        int last = insert.header().lastPage;
        char byte = 'x';
        Record rec = {&byte, 1};
        RID rid = {777, 888};
        insert.header().recCnt = INT_MAX;
        EXPECT(insert.insertRecord(rec, rid), FILEHDRFULL);
        CHECK(insert.header().pageCnt == pages && insert.header().lastPage == last);
        insert.header().recCnt = 1;
        insert.header().pageCnt = INT_MAX;
        EXPECT(insert.insertRecord(rec, rid), FILEHDRFULL);
        CHECK(insert.getRecCnt() == 1 && insert.header().lastPage == last);
        CHECK(rid.pageNo == 777 && rid.slotNo == 888);
        insert.header().pageCnt = pages;
        CALL(insert.insertRecord(rec, rid));
        CHECK(insert.getRecCnt() == 2);
    }
    inspect("limits", 2);
    CALL(destroyHeapFile("limits"));
    passed("record/page count overflow leaves metadata and output RID unchanged");
}

static void invalidObjectsAndNames()
{
    pool(3);
    Status status;
    {
        HeapFileScan scan("no-such-heap", status);
        EXPECT(status, UNIXERR);
        CHECK(scan.getRecCnt() == 0);
        EXPECT(scan.startScan(0, 0, STRING, NULL, EQ), BADFILEPTR);
        EXPECT(scan.markScan(), BADFILEPTR);
        EXPECT(scan.resetScan(), BADFILEPTR);
        RID rid = {777, 888};
        EXPECT(scan.scanNext(rid), BADFILEPTR);
        CHECK(rid.pageNo == 777 && rid.slotNo == 888);
        Record rec;
        EXPECT(scan.getRecord(rec), BADPAGENO);
        EXPECT(scan.deleteRecord(), BADPAGENO);
        EXPECT(scan.markDirty(), BADPAGENO);
        CALL(scan.endScan());
        InsertFileScan insert("no-such-heap", status);
        EXPECT(status, UNIXERR);
        char byte = 'x';
        Record input = {&byte, 1};
        EXPECT(insert.insertRecord(input, rid), BADFILEPTR);
    }
    CALL(createHeapFile("name-safe"));
    EXPECT(destroyHeapFile(std::string("name-safe\0ignored", 17)), BADFILE);
    EXPECT(destroyHeapFile(std::string(MAXNAMESIZE, 'x')), NAMETOOLONG);
    inspect("name-safe", 0);
    CALL(destroyHeapFile("name-safe"));
    passed("failed scan/insert objects and embedded-NUL destruction are safe");
}

int main(int argc, char** argv)
{
    if (argc == 2) {
        if (std::strcmp(argv[1], "--persist-write") == 0) childPersistence(true);
        else if (std::strcmp(argv[1], "--persist-read") == 0) childPersistence(false);
        else return 2;
        return 0;
    }
    char absolute[PATH_MAX];
    CHECK(realpath(argv[0], absolute) != NULL);
    executable = absolute;
    char initial[PATH_MAX];
    CHECK(getcwd(initial, sizeof(initial)) != NULL);
    char temporary[] = "tests/.run-XXXXXX";
    char* directory = mkdtemp(temporary);
    CHECK(directory != NULL);
    std::cout << "Temporary test data: " << initial << '/' << directory << std::endl;
    CHECK(chdir(directory) == 0);
    pool(4);
    lifecycle();
    fixedRecords();
    variableRecords();
    filters();
    scanState();
    deletion();
    dirtyUpdates();
    simultaneous();
    allocationFailure();
    scanReadFailure();
    randomModel();
    aliasInsert();
    resetReadFailure();
    headerLimits();
    invalidObjectsAndNames();
    runChild("--persist-write");
    runChild("--persist-read");
    CALL(destroyHeapFile("persist"));
    passed("persistence verified by two fresh executable processes");
    delete bufMgr;
    bufMgr = NULL;
    CHECK(chdir(initial) == 0);
    CHECK(rmdir(directory) == 0);
    std::cout << "Passed all " << groups << " test groups (" << assertions
              << " parent-process assertions)." << std::endl;
    return 0;
}
