#include "heapfile.h"
#include "error.h"
#include <climits>
#include <cstring>

namespace {

// Publish a new page pointer only after a successful read. Retain the target
// page number on failure so the caller can retry without using an unpinned page.
Status pinData(File* file, int target, Page*& page, int& pageNo,
               bool& dirty, RID& cursor)
{
    if (target < 1) return BADPAGENO;
    if (page != NULL && pageNo == target) return OK;
    if (page != NULL) {
        const Status status = bufMgr->unPinPage(file, pageNo, dirty);
        if (status != OK) return status;
    }
    page = NULL;
    pageNo = target;
    cursor = NULLRID;
    dirty = false;
    Page* next = NULL;
    const Status status = bufMgr->readPage(file, target, next);
    if (status == OK) page = next;
    return status;
}

template <class T>
bool compare(const T& left, const T& right, Operator op)
{
    // Direct comparisons avoid integer overflow and preserve IEEE float
    // comparisons, including equal infinities and unordered NaN values.
    switch (op) {
    case LT:  return left < right;
    case LTE: return left <= right;
    case EQ:  return left == right;
    case GTE: return left >= right;
    case GT:  return left > right;
    case NE:  return left != right;
    }
    return false;
}

} // namespace

// routine to create a heapfile
const Status createHeapFile(const string fileName)
{
    if (fileName.empty() || fileName.find('\0') != string::npos) return BADFILE;
    if (fileName.length() >= MAXNAMESIZE) return NAMETOOLONG;
    if (bufMgr == NULL) return BADBUFFER;

    // createFile also checks for existing files without opening another handle.
    Status status = db.createFile(fileName);
    if (status != OK) return status;

    File* file = NULL;
    status = db.openFile(fileName, file);
    if (status != OK)
    {
        // Only remove the new file created by this call.
        db.destroyFile(fileName);
        return status;
    }

    Page* hdrPagePtr = NULL;
    Page* newPage = NULL;
    int hdrPageNo = 0;
    int newPageNo = 0;
    bool hdrPinned = false;
    bool dataPinned = false;

    do
    {
        status = bufMgr->allocPage(file, hdrPageNo, hdrPagePtr);
        if (status != OK) break;
        hdrPinned = true;

        memset(hdrPagePtr, 0, sizeof(Page));
        FileHdrPage* hdrPage = reinterpret_cast<FileHdrPage*>(hdrPagePtr);
        strcpy(hdrPage->fileName, fileName.c_str());

        status = bufMgr->allocPage(file, newPageNo, newPage);
        if (status != OK) break;
        dataPinned = true;
        newPage->init(newPageNo);

        hdrPage->firstPage = newPageNo;
        hdrPage->lastPage = newPageNo;
        hdrPage->pageCnt = 2; // Heap header and first data page; excludes DB header.
        hdrPage->recCnt = 0;
    }
    while (false);

    // Release every acquired pin, preserving the first error if cleanup fails.
    if (dataPinned)
    {
        Status cleanupStatus = bufMgr->unPinPage(file, newPageNo, true);
        if (status == OK) status = cleanupStatus;
    }
    if (hdrPinned)
    {
        Status cleanupStatus = bufMgr->unPinPage(file, hdrPageNo, true);
        if (status == OK) status = cleanupStatus;
    }
    // The supplied DB/File close methods discard flush errors. Check the
    // writes explicitly before reporting that a new heap was created.
    if (status == OK) status = bufMgr->flushFile(file);
    if (status != OK)
    {
        // This call owns a new, otherwise unexposed file. Discard its cached
        // pages before closing it, even when writes keep failing. The supplied
        // disposePage clears the buffer mapping before attempting disk disposal;
        // the disk layer rejects disposal of the first user page, but the whole
        // failed file is removed below. Preserve the original operation error.
        if (newPageNo > 0) (void)bufMgr->disposePage(file, newPageNo);
        if (hdrPageNo > 0 && hdrPageNo != newPageNo)
            (void)bufMgr->disposePage(file, hdrPageNo);
    }
    Status closeStatus = db.closeFile(file);
    if (status == OK) status = closeStatus;
    if (status != OK && closeStatus == OK)
        db.destroyFile(fileName);
    return status;
}

// routine to destroy a heapfile
const Status destroyHeapFile(const string fileName)
{
    if (fileName.empty() || fileName.find('\0') != string::npos) return BADFILE;
    if (fileName.length() >= MAXNAMESIZE) return NAMETOOLONG;
    return db.destroyFile(fileName);
}

// constructor opens the underlying file
HeapFile::HeapFile(const string & fileName, Status& returnStatus)
    : filePtr(NULL), headerPage(NULL), headerPageNo(0), hdrDirtyFlag(false),
      curPage(NULL), curPageNo(0), curDirtyFlag(false), curRec(NULLRID)
{
    if (fileName.empty() || fileName.find('\0') != string::npos)
    {
        returnStatus = BADFILE;
        return;
    }
    if (fileName.length() >= MAXNAMESIZE)
    {
        returnStatus = NAMETOOLONG;
        return;
    }
    if (bufMgr == NULL)
    {
        returnStatus = BADBUFFER;
        return;
    }
    returnStatus = db.openFile(fileName, filePtr);
    if (returnStatus != OK)
    {
        // DB::openFile may leave a dangling output pointer on failure.
        filePtr = NULL;
        return;
    }

    Page* pagePtr = NULL;
    do
    {
        returnStatus = filePtr->getFirstPage(headerPageNo);
        if (returnStatus != OK) break;
        if (headerPageNo < 1)
        {
            returnStatus = BADPAGENO;
            break;
        }

        returnStatus = bufMgr->readPage(filePtr, headerPageNo, pagePtr);
        if (returnStatus != OK) break;
        headerPage = reinterpret_cast<FileHdrPage*>(pagePtr);
        if (headerPage->firstPage < 1 || headerPage->firstPage == headerPageNo ||
            headerPage->lastPage < 1 || headerPage->lastPage == headerPageNo)
        {
            returnStatus = BADPAGENO;
            break;
        }
        if (headerPage->pageCnt < 2 || headerPage->recCnt < 0)
        {
            returnStatus = BADFILE;
            break;
        }

        returnStatus = bufMgr->readPage(filePtr, headerPage->firstPage, pagePtr);
        if (returnStatus != OK) break;
        curPage = pagePtr;
        curPageNo = headerPage->firstPage;
        return;
    }
    while (false);

    // A failed construction must not retain a file handle or a pinned header.
    if (headerPage != NULL)
        bufMgr->unPinPage(filePtr, headerPageNo, false);
    db.closeFile(filePtr);
    filePtr = NULL;
    headerPage = NULL;
    headerPageNo = 0;
}

// the destructor closes the file
HeapFile::~HeapFile()
{
    Status status;

    // Construction can fail before either page or the file has been opened.
    if (filePtr == NULL) return;

    // see if there is a pinned data page. If so, unpin it 
    if (curPage != NULL)
    {
    	status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
		curPage = NULL;
		curPageNo = 0;
		curDirtyFlag = false;
		if (status != OK) cerr << "error in unpin of date page\n";
    }
	
	 // unpin the header page
    if (headerPage != NULL)
    {
        status = bufMgr->unPinPage(filePtr, headerPageNo, hdrDirtyFlag);
        if (status != OK) cerr << "error in unpin of header page\n";
    }
	
	// status = bufMgr->flushFile(filePtr);  // make sure all pages of the file are flushed to disk
	// if (status != OK) cerr << "error in flushFile call\n";
	// before close the file
	status = db.closeFile(filePtr);
    if (status != OK)
    {
		cerr << "error in closefile call\n";
		Error e;
		e.print (status);
    }
}

// Return number of records in heap file

const int HeapFile::getRecCnt() const
{
    return headerPage == NULL ? 0 : headerPage->recCnt;
}

// retrieve an arbitrary record from a file.
// if record is not on the currently pinned page, the current page
// is unpinned and the required page is read into the buffer pool
// and pinned.  returns a pointer to the record via the rec parameter

const Status HeapFile::getRecord(const RID & rid, Record & rec)
{
    if (filePtr == NULL || headerPage == NULL) return BADFILEPTR;
    if (rid.pageNo < 1 || rid.pageNo == headerPageNo) return BADPAGENO;
    if (rid.slotNo < 0) return INVALIDSLOTNO;

    Status status;
    if (curPage == NULL || curPageNo != rid.pageNo)
    {
        if (curPage != NULL)
        {
            status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
            if (status != OK) return status;
        }

        // Clear the old state before an attempted read, which may fail.
        curPage = NULL;
        curPageNo = 0;
        curDirtyFlag = false;
        curRec = NULLRID;

        Page* pagePtr = NULL;
        status = bufMgr->readPage(filePtr, rid.pageNo, pagePtr);
        if (status != OK) return status;
        curPage = pagePtr;
        curPageNo = rid.pageNo;
    }

    status = curPage->getRecord(rid, rec);
    if (status == OK) curRec = rid;
    return status;
}

HeapFileScan::HeapFileScan(const std::string& name, Status& status)
    : HeapFile(name, status), offset(0), length(0), type(STRING), filter(NULL),
      op(EQ), markedPageNo(-1), markedRec(NULLRID)
{
}

HeapFileScan::~HeapFileScan()
{
    (void)endScan();
}

const Status HeapFileScan::startScan(const int newOffset, const int newLength,
                                    const Datatype newType, const char* newFilter,
                                    const Operator newOp)
{
    if (filePtr == NULL || headerPage == NULL) return BADFILEPTR;
    if (newFilter != NULL) {
        if (newOffset < 0 || newLength <= 0 || newOffset > INT_MAX - newLength ||
            (newType != STRING && newType != INTEGER && newType != FLOAT) ||
            (newType == INTEGER && newLength != static_cast<int>(sizeof(int))) ||
            (newType == FLOAT && newLength != static_cast<int>(sizeof(float))) ||
            (newOp != LT && newOp != LTE && newOp != EQ &&
             newOp != GTE && newOp != GT && newOp != NE))
            return BADSCANPARM;
    }
    const Status status = endScan();
    if (status != OK) return status;
    offset = newOffset;
    length = newLength;
    type = newType;
    filter = newFilter;
    op = newOp;
    curPageNo = headerPage->firstPage; // lazy first read
    markedPageNo = -1;
    markedRec = NULLRID;
    return OK;
}

const Status HeapFileScan::endScan()
{
    if (curPage != NULL) {
        const Status status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
        if (status != OK) return status;
    }
    curPage = NULL;
    curPageNo = 0;
    curRec = NULLRID;
    curDirtyFlag = false;
    return OK;
}

const Status HeapFileScan::markScan()
{
    if (filePtr == NULL || headerPage == NULL) return BADFILEPTR;
    markedPageNo = curPageNo < 1 ? headerPage->firstPage : curPageNo;
    markedRec = curRec;
    return OK;
}

const Status HeapFileScan::resetScan()
{
    if (filePtr == NULL || headerPage == NULL) return BADFILEPTR;
    if (markedPageNo < 1) return BADSCANID;
    const Status status = pinData(filePtr, markedPageNo, curPage, curPageNo,
                                  curDirtyFlag, curRec);
    // Preserve the marked RID on a pending read as well as a successful read.
    // An unpin failure keeps the old page and its cursor untouched.
    if (status == OK || (curPage == NULL && curPageNo == markedPageNo))
        curRec = markedRec;
    return status;
}

const Status HeapFileScan::scanNext(RID& outRid)
{
    if (filePtr == NULL || headerPage == NULL) return BADFILEPTR;

    for (;;)
    {
        if (curPage == NULL)
        {
            // endScan() sets curPageNo to zero. Restart at the first page,
            // discarding its stale RID. A positive page number instead records
            // a pending read, so a failed page transition can be retried.
            if (curPageNo <= 0)
            {
                curPageNo = headerPage->firstPage;
                curRec = NULLRID;
            }
            if (curPageNo < 1 || curPageNo == headerPageNo) return BADPAGENO;

            Page* page = NULL;
            Status status = bufMgr->readPage(filePtr, curPageNo, page);
            if (status != OK) return status;
            curPage = page;
            curDirtyFlag = false;
        }

        RID nextRid;
        Status status = (curRec.pageNo == NULLRID.pageNo)
            ? curPage->firstRecord(nextRid)
            : curPage->nextRecord(curRec, nextRid);
        if (status == OK)
        {
            Record rec;
            status = curPage->getRecord(nextRid, rec);
            if (status != OK) return status;
            // Advance past rejected records as well as returned records.
            curRec = nextRid;
            if (matchRec(rec))
            {
                outRid = curRec;
                return OK;
            }
            continue;
        }
        if (status != NORECORDS && status != ENDOFPAGE) return status;

        int nextPageNo;
        status = curPage->getNextPage(nextPageNo);
        if (status != OK) return status;
        // Keep the final page pinned so repeated calls remain at EOF and a
        // marked EOF position can be restored by resetScan().
        if (nextPageNo == -1) return FILEEOF;
        if (nextPageNo < 1 || nextPageNo == curPageNo ||
            nextPageNo == headerPageNo) return BADPAGENO;

        status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
        if (status != OK) return status;
        curPage = NULL;
        curPageNo = nextPageNo;
        curRec = NULLRID;
        curDirtyFlag = false;
    }
}


// returns pointer to the current record.  page is left pinned
// and the scan logic is required to unpin the page 

const Status HeapFileScan::getRecord(Record& rec)
{
    if (curPage == NULL || curRec.pageNo != curPageNo) return BADPAGENO;
    if (curRec.slotNo < 0) return INVALIDSLOTNO;
    return curPage->getRecord(curRec, rec);
}

const Status HeapFileScan::deleteRecord()
{
    if (curPage == NULL || curRec.pageNo != curPageNo) return BADPAGENO;
    if (curRec.slotNo < 0) return INVALIDSLOTNO;
    if (headerPage == NULL || headerPage->recCnt <= 0) return BADRID;
    const Status status = curPage->deleteRecord(curRec);
    if (status != OK) return status;
    --headerPage->recCnt;
    hdrDirtyFlag = true;
    curDirtyFlag = true;
    // Keep the deleted slot as the cursor so nextRecord skips forward.
    return OK;
}

const Status HeapFileScan::markDirty()
{
    if (curPage == NULL) return BADPAGENO;
    curDirtyFlag = true;
    return OK;
}

const bool HeapFileScan::matchRec(const Record& rec) const
{
    if (filter == NULL) return true;
    if (rec.data == NULL || offset > rec.length || length > rec.length - offset)
        return false;
    const char* attr = static_cast<const char*>(rec.data) + offset;
    if (type == STRING)
        return compare(std::strncmp(attr, filter, length), 0, op);
    if (type == INTEGER) {
        int left, right;
        std::memcpy(&left, attr, sizeof(left));
        std::memcpy(&right, filter, sizeof(right));
        return compare(left, right, op);
    }
    if (type == FLOAT) {
        float left, right;
        std::memcpy(&left, attr, sizeof(left));
        std::memcpy(&right, filter, sizeof(right));
        return compare(left, right, op);
    }
    return false;
}

InsertFileScan::InsertFileScan(const string& name, Status& status)
    : HeapFile(name, status)
{
    // The base constructor owns the header and first data-page pins.
}

InsertFileScan::~InsertFileScan()
{
    // The base destructor releases the current data page and the header.
}

const Status InsertFileScan::insertRecord(const Record& rec, RID& outRid)
{
    if (filePtr == NULL || headerPage == NULL) return BADFILEPTR;
    const int maxLength = PAGESIZE - DPFIXED - sizeof(slot_t);
    if (rec.length <= 0 || rec.length > maxLength) return INVALIDRECLEN;
    if (rec.data == NULL) return BADRECPTR;
    if (headerPage->recCnt == INT_MAX) return FILEHDRFULL;

    // rec may point into a page of this same file that is about to be unpinned.
    char bytes[PAGESIZE];
    std::memcpy(bytes, rec.data, rec.length);
    Record input = {bytes, rec.length};

    // Another insert handle may have extended the chain since our last call.
    Status status = pinData(filePtr, headerPage->lastPage, curPage, curPageNo,
                            curDirtyFlag, curRec);
    if (status != OK) return status;
    RID inserted;
    status = curPage->insertRecord(input, inserted);
    if (status == OK) {
        ++headerPage->recCnt;
        hdrDirtyFlag = curDirtyFlag = true;
        curRec = inserted;
        outRid = inserted;
        return OK;
    }
    if (status != NOSPACE) return status;
    if (headerPage->pageCnt == INT_MAX) return FILEHDRFULL;

    int newPageNo = -1;
    Page* newPage = NULL;
    status = bufMgr->allocPage(filePtr, newPageNo, newPage);
    if (status != OK) {
        // The Stage 4 buffer manager allocates on disk before obtaining a frame
        // and leaves the new page number set when the pool is exhausted.
        // A disk allocation error may instead name an existing free-list page;
        // only reclaim a page when allocation is known to have succeeded.
        if (newPageNo > 0 && (status == BUFFEREXCEEDED || newPage != NULL))
            (void)bufMgr->disposePage(filePtr, newPageNo);
        return status;
    }
    newPage->init(newPageNo);
    status = newPage->insertRecord(input, inserted);
    // Do not expose a new page in the chain until the insert has succeeded.
    if (status == OK) status = curPage->setNextPage(newPageNo);
    if (status == OK) {
        status = bufMgr->unPinPage(filePtr, curPageNo, true);
        if (status != OK) (void)curPage->setNextPage(-1);
    }
    if (status != OK) {
        (void)bufMgr->unPinPage(filePtr, newPageNo, true);
        (void)bufMgr->disposePage(filePtr, newPageNo);
        return status;
    }

    curPage = newPage;
    curPageNo = newPageNo;
    curDirtyFlag = true;
    curRec = inserted;
    headerPage->lastPage = newPageNo;
    ++headerPage->pageCnt;
    ++headerPage->recCnt;
    hdrDirtyFlag = true;
    outRid = inserted;
    return OK;
}
