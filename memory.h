#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "process.h"

struct PageTableEntry {
    int frameNumber = -1;
    bool valid = false;
    bool dirty = false;
    bool inBackingStore = false;
    uint64_t loadedTick = 0;
    uint64_t lastAccessedTick = 0;
};

class PageTable {
public:
    explicit PageTable(size_t numPages = 0);

    void resize(size_t numPages);
    size_t getNumPages() const;
    size_t getLoadedPageCount() const;

    bool isPageLoaded(size_t pageNumber) const;
    int getFrameNumber(size_t pageNumber) const;
    PageTableEntry getEntry(size_t pageNumber) const;

    // TODO: Map virtual pageNumber to physical frameNumber, mark valid = true, and record ticks.
    void mapPage(size_t pageNumber, int frameNumber, uint64_t currentTick);

    // TODO: Unmap virtual pageNumber when evicted to backing store.
    void unmapPage(size_t pageNumber);

    void markDirty(size_t pageNumber);
    void markInBackingStore(size_t pageNumber, bool stored);
    void touchPage(size_t pageNumber, uint64_t currentTick);
    void clear();

private:
    std::vector<PageTableEntry> entries_;
};

class BackingStore {
public:
    static constexpr const char* DEFAULT_FILENAME = "csopesy-backing-store.txt";

    // TODO: Create/truncate backing store text file ("csopesy-backing-store.txt") on initialization.
    bool initialize(const std::string& filePath = DEFAULT_FILENAME);

    // TODO: Persist evicted page bytes for (pid, pageNumber) into the text backing store file
    // in a human-readable format accessible at any time.
    bool writePage(int pid, size_t pageNumber, const std::vector<uint8_t>& pageData);

    // TODO: Load page bytes for (pid, pageNumber) from the backing store file.
    bool readPage(int pid, size_t pageNumber, std::vector<uint8_t>& outPageData);

    // TODO: Check whether (pid, pageNumber) currently exists in the backing store.
    bool hasPage(int pid, size_t pageNumber) const;

    // TODO: Remove all stored pages belonging to a finished/terminated process.
    void removeProcessPages(int pid);

    // TODO: Reset/clear backing store contents and file.
    void clear();

    const std::string& getFilePath() const;

private:
    std::string filePath_ = DEFAULT_FILENAME;
    mutable std::mutex mutex_;
};

struct FrameInfo {
    bool occupied = false;
    int ownerPid = -1;
    size_t pageNumber = 0;
    uint64_t loadedTick = 0;
    uint64_t lastUsedTick = 0;
};

struct MemoryStats {
    size_t totalMemoryBytes = 0;
    size_t usedMemoryBytes = 0;
    size_t freeMemoryBytes = 0;
    size_t totalFrames = 0;
    size_t usedFrames = 0;
    size_t freeFrames = 0;
    uint64_t numPagedIn = 0;
    uint64_t numPagedOut = 0;
};

enum class MemoryAccessResult {
    SUCCESS,
    PAGE_FAULT_RESOLVED,
    ACCESS_VIOLATION,
    OUT_OF_MEMORY
};

class MemoryManager {
public:
    // TODO: Pre-allocate physicalMemory_ of size config.maxOverallMem bytes,
    // initialize frames_ vector (maxOverallMem / memPerFrame), and initialize BackingStore.
    bool initialize(const Config& config);

    // TODO: Register process virtual memory metadata & PageTable.
    // Note: Per spec, physical frame allocation and page fault handling only occur
    // when the process is assigned to a CPU worker (demand paging).
    void registerProcess(const std::shared_ptr<Process>& process);

    // TODO: Free all physical frames, PageTable entries, and backing store pages owned by pid.
    void releaseProcess(int pid);

    // TODO: Demand-paging entry point:
    // - If pageNumber is already in a physical frame, return SUCCESS.
    // - Otherwise handle page fault: find free frame or evict victim frame to backing store,
    //   load requested page (zero-initialized or from backing store), increment numPagedIn_,
    //   and return PAGE_FAULT_RESOLVED.
    MemoryAccessResult ensurePageLoaded(Process& process, size_t pageNumber, uint64_t currentTick);

    // TODO: Ensure the page(s) covering the 64-byte symbol table segment are resident in physical memory
    // before variable declarations execute (per spec: DECLARE triggers a page fault if symbol table is not resident).
    MemoryAccessResult ensureSymbolTableLoaded(Process& process, uint64_t currentTick);

    // TODO: Thread-safe emulated READ (uint16_t):
    // - Bounds check virtualAddress against process memory size; return ACCESS_VIOLATION if out of range.
    // - Ensure target page(s) are loaded via demand paging (handling page faults).
    // - Read 2-byte uint16_t from physicalMemory_ (uninitialized memory returns 0).
    MemoryAccessResult readUint16(Process& process,
                                  uint32_t virtualAddress,
                                  uint16_t& outValue,
                                  uint64_t currentTick);

    // TODO: Thread-safe emulated WRITE (uint16_t):
    // - Bounds check virtualAddress against process memory size; return ACCESS_VIOLATION if out of range.
    // - Ensure target page(s) are loaded via demand paging (handling page faults).
    // - Write 2-byte uint16_t into physicalMemory_ and mark page dirty.
    MemoryAccessResult writeUint16(Process& process,
                                   uint32_t virtualAddress,
                                   uint16_t value,
                                   uint64_t currentTick);

    // TODO: Return snapshot of total/used/free memory, frames, and numPagedIn/numPagedOut for process-smi & vmstat.
    MemoryStats getStats() const;

    // TODO: Return resident physical memory bytes currently held by pid for process-smi.
    size_t getProcessResidentMemoryBytes(int pid) const;

private:
    size_t maxOverallMem_ = 0;
    size_t memPerFrame_ = 0;
    std::vector<uint8_t> physicalMemory_;
    std::vector<FrameInfo> frames_;
    BackingStore backingStore_;
    std::unordered_map<int, PageTable> pageTables_;
    uint64_t numPagedIn_ = 0;
    uint64_t numPagedOut_ = 0;
    mutable std::mutex mutex_;

    // TODO: Return index of first unoccupied frame, or -1 if physical memory is full.
    int findFreeFrame() const;

    // TODO: Page replacement algorithm (e.g., FIFO or LRU) to select a victim frame index.
    int selectVictimFrame() const;

    // TODO: Write victim frame bytes to backing store, unmap owner's PageTableEntry,
    // increment numPagedOut_, and mark frame free.
    bool evictFrame(int frameIndex);

    // TODO: Load page from backing store (or zero-fill if first access) into frameIndex,
    // update PageTable and FrameInfo, and increment numPagedIn_.
    bool loadPageIntoFrame(Process& process,
                           size_t pageNumber,
                           int frameIndex,
                           uint64_t currentTick);
};
