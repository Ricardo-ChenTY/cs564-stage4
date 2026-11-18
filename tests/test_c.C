// Part C insertion and integration regressions.
#include "heapfile.h"
#include <cstdlib>
#include <climits>
extern const Status createHeapFile(const string fileName);
extern const Status destroyHeapFile(const string fileName);
DB db;
BufMgr* bufMgr = NULL;
static int checks = 0;
static void require(bool value, const char* message) {
    ++checks;
    if (!value) { cerr << "FAIL: " << message << endl; exit(2); }
}
static void checked(Status value, int line) { if (value != OK) { cerr << "line " << line << " "; Error error; error.print(value); } require(value == OK, "unexpected status"); }
#define ok(value) checked((value), __LINE__)
class InsertProbe : public InsertFileScan {
public:
    InsertProbe(const string& name, Status& status) : InsertFileScan(name, status) {}
    int pages() const { return headerPage->pageCnt; }
    void release() {
        ok(bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag));
        curPage = NULL; curPageNo = 0; curDirtyFlag = false;
    }
};
static void verify(const string& name, const vector<RID>& ids,
                   const vector<string>& values) {
    Status status;
    HeapFile heap(name, status); ok(status);
    require(heap.getRecCnt() == (int)ids.size(), "persisted record count");
    for (unsigned i = 0; i < ids.size(); ++i) {
        Record rec; ok(heap.getRecord(ids[i], rec));
        require(rec.length == (int)values[i].size(), "record length");
        require(memcmp(rec.data, values[i].data(), rec.length) == 0, "record bytes");
    }
    HeapFileScan scan(name, status); ok(status);
    ok(scan.startScan(0, 0, STRING, NULL, EQ));
    RID rid; unsigned count = 0;
    while ((status = scan.scanNext(rid)) == OK) ++count;
    require(status == FILEEOF && count == ids.size(), "complete chain scan");
}
int main() {
    bufMgr = new BufMgr(10);
    ok(createHeapFile("c-main"));
    vector<RID> ids; vector<string> values;
    {
        Status status; InsertProbe insert("c-main", status); ok(status);
        RID output = {777, 888};
        char byte = 'x'; Record bad = {&byte, 0};
        require(insert.insertRecord(bad, output) == INVALIDRECLEN, "zero length");
        bad.length = -1;
        require(insert.insertRecord(bad, output) == INVALIDRECLEN, "negative length");
        bad.length = INT_MAX;
        require(insert.insertRecord(bad, output) == INVALIDRECLEN, "oversized");
        bad.length = 1; bad.data = NULL;
        require(insert.insertRecord(bad, output) == BADRECPTR, "null data");
        require(insert.getRecCnt() == 0 && insert.pages() == 2, "invalid input unchanged");
        require(output.pageNo == 777 && output.slotNo == 888, "failure RID unchanged");
        for (int i = 0; i < 300; ++i) {
            int size = i == 0 ? PAGESIZE - DPFIXED - sizeof(slot_t) : 1 + (i * 37) % 700;
            string value(size, char(i % 251));
            Record rec = {&value[0], size};
            RID rid; ok(insert.insertRecord(rec, rid));
            ids.push_back(rid); values.push_back(value);
            require(insert.getRecCnt() == i + 1, "increment exactly once");
            if (i == 50) insert.release();
        }
        require(insert.pages() > 2, "multiple pages allocated");
    }
    verify("c-main", ids, values);
    {
        Status status; InsertProbe first("c-main", status); ok(status);
        InsertProbe second("c-main", status); ok(status);
        for (int i = 0; i < 20; ++i) {
            string value(PAGESIZE - DPFIXED - sizeof(slot_t), char(90 + i));
            Record rec = {&value[0], (int)value.size()}; RID rid;
            ok((i % 2 ? first : second).insertRecord(rec, rid));
            ids.push_back(rid); values.push_back(value);
        }
    }
    verify("c-main", ids, values);
    ok(destroyHeapFile("c-main"));
    // Two pinned pages leave no frame for growth. A failed attempt must not
    // change logical metadata, and retry after releasing pressure must work.
    ok(createHeapFile("c-pressure"));
    {
        Status status; InsertProbe insert("c-pressure", status); ok(status);
        string value(PAGESIZE - DPFIXED - sizeof(slot_t), 'p');
        Record rec = {&value[0], (int)value.size()}; RID rid;
        ok(insert.insertRecord(rec, rid));
        File* pressure; ok(db.createFile("pressure")); ok(db.openFile("pressure", pressure));
        vector<int> pinned;
        for (int i = 0; i < 8; ++i) {
            Page* page; int number; ok(bufMgr->allocPage(pressure, number, page));
            pinned.push_back(number);
        }
        RID failed = {77, 88};
        require(insert.insertRecord(rec, failed) == BUFFEREXCEEDED, "buffer pressure");
        require(insert.getRecCnt() == 1 && insert.pages() == 2, "failure metadata");
        require(failed.pageNo == 77 && failed.slotNo == 88, "failed output");
        for (unsigned i = 0; i < pinned.size(); ++i) ok(bufMgr->unPinPage(pressure, pinned[i], false));
        ok(db.closeFile(pressure)); ok(db.destroyFile("pressure"));
        ok(insert.insertRecord(rec, rid));
        require(insert.getRecCnt() == 2 && insert.pages() == 3, "successful retry");
    }
    ok(destroyHeapFile("c-pressure"));
    delete bufMgr; bufMgr = NULL;
    cout << "PART C PASSED; assertions=" << checks << endl;
}
