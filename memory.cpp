#include "memory.h"

PageTable::PageTable(size_t numPages)
    : entries_(numPages) {
}

void PageTable::resize(size_t numPages) {
    entries_.assign(numPages, PageTableEntry{});
}

size_t PageTable::getNumPages() const {
    return entries_.size();
}

size_t PageTable::getLoadedPageCount() const {
    // TODO: Count entries with valid == true.
    size_t count = 0;
    for (const auto& entry : entries_) {
        if (entry.valid) {
            ++count;
        }
    }
    return count;
}

bool PageTable::isPageLoaded(size_t pageNumber) const {
    if (pageNumber >= entries_.size()) {
        return false;
    }
    return entries_[pageNumber].valid;
}

int PageTable::getFrameNumber(size_t pageNumber) const {
    if (pageNumber >= entries_.size() || !entries_[pageNumber].valid) {
        return -1;
    }
    return entries_[pageNumber].frameNumber;
}

PageTableEntry PageTable::getEntry(size_t pageNumber) const {
    if (pageNumber >= entries_.size()) {
        return PageTableEntry{};
    }
    return entries_[pageNumber];
}

void PageTable::mapPage(size_t pageNumber, int frameNumber, uint64_t currentTick) {
    // TODO: Set frameNumber, valid = true, loadedTick = currentTick, lastAccessedTick = currentTick.
    if (pageNumber >= entries_.size()) {
        return;
    }
    entries_[pageNumber].frameNumber = frameNumber;
    entries_[pageNumber].valid = true;
    entries_[pageNumber].loadedTick = currentTick;
    entries_[pageNumber].lastAccessedTick = currentTick;
}

void PageTable::unmapPage(size_t pageNumber) {
    // TODO: Clear valid flag and reset frameNumber = -1.
    if (pageNumber >= entries_.size()) {
        return;
    }
    entries_[pageNumber].valid = false;
    entries_[pageNumber].frameNumber = -1;
}

void PageTable::markDirty(size_t pageNumber) {
    if (pageNumber < entries_.size()) {
        entries_[pageNumber].dirty = true;
    }
}

void PageTable::markInBackingStore(size_t pageNumber, bool stored) {
    if (pageNumber < entries_.size()) {
        entries_[pageNumber].inBackingStore = stored;
    }
}

void PageTable::touchPage(size_t pageNumber, uint64_t currentTick) {
    if (pageNumber < entries_.size()) {
        entries_[pageNumber].lastAccessedTick = currentTick;
    }
}

void PageTable::clear() {
    for (auto& entry : entries_) {
        entry = PageTableEntry{};
    }
}

bool BackingStore::initialize(const std::string& filePath) {
    // TODO: Store filePath_ and create/reset csopesy-backing-store.txt on disk.
    std::lock_guard<std::mutex> lock(mutex_);
    filePath_ = filePath;
    return true;
}

bool BackingStore::writePage(int pid, size_t pageNumber, const std::vector<uint8_t>& pageData) {
    // TODO: Serialize (pid, pageNumber, pageData) into filePath_ (updating existing entry if present).
    std::lock_guard<std::mutex> lock(mutex_);
    (void)pid;
    (void)pageNumber;
    (void)pageData;
    return false;
}

bool BackingStore::readPage(int pid, size_t pageNumber, std::vector<uint8_t>& outPageData) {
    // TODO: Parse filePath_ and retrieve page bytes for (pid, pageNumber).
    std::lock_guard<std::mutex> lock(mutex_);
    (void)pid;
    (void)pageNumber;
    outPageData.clear();
    return false;
}

bool BackingStore::hasPage(int pid, size_t pageNumber) const {
    // TODO: Check if (pid, pageNumber) has a persisted entry in the backing store.
    std::lock_guard<std::mutex> lock(mutex_);
    (void)pid;
    (void)pageNumber;
    return false;
}

void BackingStore::removeProcessPages(int pid) {
    // TODO: Purge all entries belonging to pid and rewrite filePath_.
    std::lock_guard<std::mutex> lock(mutex_);
    (void)pid;
}

void BackingStore::clear() {
    // TODO: Truncate filePath_ and clear any in-memory index.
    std::lock_guard<std::mutex> lock(mutex_);
}

const std::string& BackingStore::getFilePath() const {
    return filePath_;
}

bool MemoryManager::initialize(const Config& config) {
    // TODO: Allocate physicalMemory_ (maxOverallMem), resize frames_, clear pageTables_,
    // and initialize backingStore_.
    std::lock_guard<std::mutex> lock(mutex_);
    maxOverallMem_ = config.maxOverallMem;
    memPerFrame_ = config.memPerFrame;
    physicalMemory_.assign(maxOverallMem_, 0);
    frames_.assign(config.getTotalFrames(), FrameInfo{});
    pageTables_.clear();
    numPagedIn_ = 0;
    numPagedOut_ = 0;
    return backingStore_.initialize(BackingStore::DEFAULT_FILENAME);
}

void MemoryManager::registerProcess(const std::shared_ptr<Process>& process) {
    // TODO: Create PageTable entry for process->getNumPages() without allocating physical frames yet.
    std::lock_guard<std::mutex> lock(mutex_);
    if (process) {
        pageTables_.emplace(process->getPid(), PageTable(process->getNumPages()));
    }
}

void MemoryManager::releaseProcess(int pid) {
    // TODO: Reclaim all frames belonging to pid, erase pageTables_[pid], and purge backingStore_.
    std::lock_guard<std::mutex> lock(mutex_);
    pageTables_.erase(pid);
    backingStore_.removeProcessPages(pid);
}

MemoryAccessResult MemoryManager::ensurePageLoaded(Process& process,
                                                   size_t pageNumber,
                                                   uint64_t currentTick) {
    // TODO: Check pageTables_[process.getPid()].isPageLoaded(pageNumber); on miss, find free frame
    // or evict victim, then call loadPageIntoFrame().
    std::lock_guard<std::mutex> lock(mutex_);
    (void)process;
    (void)pageNumber;
    (void)currentTick;
    return MemoryAccessResult::SUCCESS;
}

MemoryAccessResult MemoryManager::ensureSymbolTableLoaded(Process& process, uint64_t currentTick) {
    // TODO: Determine page(s) for Process::SYMBOL_TABLE_BASE_ADDRESS..SYMBOL_TABLE_SIZE_BYTES
    // and ensure they are resident in physical memory.
    (void)process;
    (void)currentTick;
    return MemoryAccessResult::SUCCESS;
}

MemoryAccessResult MemoryManager::readUint16(Process& process,
                                             uint32_t virtualAddress,
                                             uint16_t& outValue,
                                             uint64_t currentTick) {
    // TODO: Validate bounds via process.isValidMemoryAddress, resolve page fault(s), and read uint16_t.
    std::lock_guard<std::mutex> lock(mutex_);
    (void)process;
    (void)virtualAddress;
    (void)currentTick;
    outValue = 0;
    return MemoryAccessResult::SUCCESS;
}

MemoryAccessResult MemoryManager::writeUint16(Process& process,
                                              uint32_t virtualAddress,
                                              uint16_t value,
                                              uint64_t currentTick) {
    // TODO: Validate bounds via process.isValidMemoryAddress, resolve page fault(s), write uint16_t, mark dirty.
    std::lock_guard<std::mutex> lock(mutex_);
    (void)process;
    (void)virtualAddress;
    (void)value;
    (void)currentTick;
    return MemoryAccessResult::SUCCESS;
}

MemoryStats MemoryManager::getStats() const {
    // TODO: Compute used/free frames and bytes alongside numPagedIn_ and numPagedOut_.
    std::lock_guard<std::mutex> lock(mutex_);
    MemoryStats stats;
    stats.totalMemoryBytes = maxOverallMem_;
    stats.totalFrames = frames_.size();
    stats.freeFrames = frames_.size();
    stats.freeMemoryBytes = maxOverallMem_;
    stats.numPagedIn = numPagedIn_;
    stats.numPagedOut = numPagedOut_;
    return stats;
}

size_t MemoryManager::getProcessResidentMemoryBytes(int pid) const {
    // TODO: Count frames occupied by pid * memPerFrame_.
    std::lock_guard<std::mutex> lock(mutex_);
    (void)pid;
    return 0;
}

int MemoryManager::findFreeFrame() const {
    // TODO: Scan frames_ for !occupied.
    return -1;
}

int MemoryManager::selectVictimFrame() const {
    // TODO: Select victim frame index using replacement policy (e.g., FIFO/LRU).
    return -1;
}

bool MemoryManager::evictFrame(int frameIndex) {
    // TODO: Persist victim page via backingStore_.writePage, unmap owner's PageTableEntry, increment numPagedOut_.
    (void)frameIndex;
    return false;
}

bool MemoryManager::loadPageIntoFrame(Process& process,
                                      size_t pageNumber,
                                      int frameIndex,
                                      uint64_t currentTick) {
    // TODO: Read from backingStore_ if previously swapped (else zero-fill), update PageTable and FrameInfo,
    // and increment numPagedIn_.
    (void)process;
    (void)pageNumber;
    (void)frameIndex;
    (void)currentTick;
    return false;
}
