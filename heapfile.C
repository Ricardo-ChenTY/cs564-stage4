#include "heapfile.h"
#include "error.h"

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
	return (db.destroyFile (fileName));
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
  return headerPage->recCnt;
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

HeapFileScan::HeapFileScan(const string & name,
			   Status & status) : HeapFile(name, status)
{
    filter = NULL;
}

const Status HeapFileScan::startScan(const int offset_,
				     const int length_,
				     const Datatype type_, 
				     const char* filter_,
				     const Operator op_)
{
    if (!filter_) {                        // no filtering requested
        filter = NULL;
        return OK;
    }
    
    if ((offset_ < 0 || length_ < 1) ||
        (type_ != STRING && type_ != INTEGER && type_ != FLOAT) ||
        (type_ == INTEGER && length_ != sizeof(int)
         || type_ == FLOAT && length_ != sizeof(float)) ||
        (op_ != LT && op_ != LTE && op_ != EQ && op_ != GTE && op_ != GT && op_ != NE))
    {
        return BADSCANPARM;
    }

    offset = offset_;
    length = length_;
    type = type_;
    filter = filter_;
    op = op_;

    return OK;
}


const Status HeapFileScan::endScan()
{
    Status status;
    // generally must unpin last page of the scan
    if (curPage != NULL)
    {
        status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
        curPage = NULL;
        curPageNo = 0;
		curDirtyFlag = false;
        return status;
    }
    return OK;
}

HeapFileScan::~HeapFileScan()
{
    endScan();
}

const Status HeapFileScan::markScan()
{
    // make a snapshot of the state of the scan
    markedPageNo = curPageNo;
    markedRec = curRec;
    return OK;
}

const Status HeapFileScan::resetScan()
{
    Status status;
    if (markedPageNo != curPageNo) 
    {
		if (curPage != NULL)
		{
			status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
			if (status != OK) return status;
		}
		// restore curPageNo and curRec values
		curPageNo = markedPageNo;
		curRec = markedRec;
		// then read the page
		status = bufMgr->readPage(filePtr, curPageNo, curPage);
		if (status != OK) return status;
		curDirtyFlag = false; // it will be clean
    }
    else curRec = markedRec;
    return OK;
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
        // marked EOF position can be restored by the provided resetScan().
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

const Status HeapFileScan::getRecord(Record & rec)
{
    return curPage->getRecord(curRec, rec);
}

// delete record from file. 
const Status HeapFileScan::deleteRecord()
{
    Status status;

    // delete the "current" record from the page
    status = curPage->deleteRecord(curRec);
    curDirtyFlag = true;

    // reduce count of number of records in the file
    headerPage->recCnt--;
    hdrDirtyFlag = true; 
    return status;
}


// mark current page of scan dirty
const Status HeapFileScan::markDirty()
{
    curDirtyFlag = true;
    return OK;
}

const bool HeapFileScan::matchRec(const Record & rec) const
{
    // no filtering requested
    if (!filter) return true;

    // see if offset + length is beyond end of record
    // maybe this should be an error???
    if ((offset + length -1 ) >= rec.length)
	return false;

    float diff = 0;                       // < 0 if attr < fltr
    switch(type) {

    case INTEGER:
        int iattr, ifltr;                 // word-alignment problem possible
        memcpy(&iattr,
               (char *)rec.data + offset,
               length);
        memcpy(&ifltr,
               filter,
               length);
        diff = iattr - ifltr;
        break;

    case FLOAT:
        float fattr, ffltr;               // word-alignment problem possible
        memcpy(&fattr,
               (char *)rec.data + offset,
               length);
        memcpy(&ffltr,
               filter,
               length);
        diff = fattr - ffltr;
        break;

    case STRING:
        diff = strncmp((char *)rec.data + offset,
                       filter,
                       length);
        break;
    }

    switch(op) {
    case LT:  if (diff < 0.0) return true; break;
    case LTE: if (diff <= 0.0) return true; break;
    case EQ:  if (diff == 0.0) return true; break;
    case GTE: if (diff >= 0.0) return true; break;
    case GT:  if (diff > 0.0) return true; break;
    case NE:  if (diff != 0.0) return true; break;
    }

    return false;
}

InsertFileScan::InsertFileScan(const string & name,
                               Status & status) : HeapFile(name, status)
{
  //Do nothing. Heapfile constructor will bread the header page and the first
  // data page of the file into the buffer pool
}

InsertFileScan::~InsertFileScan()
{
    Status status;
    // unpin last page of the scan
    if (curPage != NULL)
    {
        status = bufMgr->unPinPage(filePtr, curPageNo, true);
        curPage = NULL;
        curPageNo = 0;
        if (status != OK) cerr << "error in unpin of data page\n";
    }
}

// Insert into the current tail, allocating a linked data page when necessary.
// Return the new RID only on success. Invalid records and allocation failures
// leave the logical chain and record count unchanged.
const Status InsertFileScan::insertRecord(const Record & rec, RID& outRid)
{
    if (rec.length <= 0 || (unsigned int)rec.length > PAGESIZE - DPFIXED - sizeof(slot_t))
        return INVALIDRECLEN;
    if (rec.data == NULL) return BADRECPTR;
    if (filePtr == NULL || headerPage == NULL) return BADFILEPTR;

    // Another insertion object may have extended the shared file since this
    // object last inserted. Always obtain the current header's tail.
    Status status;
    if (curPage == NULL || curPageNo != headerPage->lastPage)
    {
        if (curPage != NULL)
        {
            status = bufMgr->unPinPage(filePtr, curPageNo, curDirtyFlag);
            if (status != OK) return status;
        }
        curPage = NULL;
        curPageNo = 0;
        curDirtyFlag = false;
        curRec = NULLRID;
        Page* tail = NULL;
        status = bufMgr->readPage(filePtr, headerPage->lastPage, tail);
        if (status != OK) return status;
        curPage = tail;
        curPageNo = headerPage->lastPage;
    }

    RID rid;
    status = curPage->insertRecord(rec, rid);
    if (status == NOSPACE)
    {
        Page* newPage = NULL;
        int newPageNo = -1;
        status = bufMgr->allocPage(filePtr, newPageNo, newPage);
        if (status != OK)
        {
            // The supplied allocator creates a disk page before obtaining a
            // frame. Reclaim that unlinked page if frame allocation failed.
            if (newPageNo > 0) (void)bufMgr->disposePage(filePtr, newPageNo);
            return status;
        }
        newPage->init(newPageNo);
        status = newPage->insertRecord(rec, rid);
        if (status != OK)
        {
            // disposePage in the supplied buffer manager also clears its frame.
            (void)bufMgr->disposePage(filePtr, newPageNo);
            return status;
        }

        // setNextPage on a valid Page cannot fail in the supplied Page layer.
        status = curPage->setNextPage(newPageNo);
        if (status != OK)
        {
            (void)bufMgr->disposePage(filePtr, newPageNo);
            return status;
        }
        status = bufMgr->unPinPage(filePtr, curPageNo, true);
        if (status != OK)
        {
            (void)curPage->setNextPage(-1);
            curDirtyFlag = true;
            (void)bufMgr->disposePage(filePtr, newPageNo);
            return status;
        }
        curPage = newPage;
        curPageNo = newPageNo;
        headerPage->lastPage = newPageNo;
        ++headerPage->pageCnt;
    }
    else if (status != OK)
        return status;

    curDirtyFlag = true;
    hdrDirtyFlag = true;
    ++headerPage->recCnt;
    curRec = rid;
    outRid = rid;
    return OK;
}
