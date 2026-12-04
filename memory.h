#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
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

    // Map virtual pageNumber to physical frameNumber, mark valid = true, and record ticks.
    void mapPage(size_t pageNumber, int frameNumber, uint64_t currentTick);

    // Unmap virtual pageNumber when evicted to backing store.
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

    // Create/truncate backing store text file ("csopesy-backing-store.txt") on initialization.
    bool initialize(const std::string& filePath = DEFAULT_FILENAME);

    // Persist evicted page bytes for (pid, pageNumber) into the text backing store file
    // in a human-readable format accessible at any time.
    bool writePage(int pid, size_t pageNumber, const std::vector<uint8_t>& pageData);

    // Load page bytes for (pid, pageNumber) from the backing store file.
    bool readPage(int pid, size_t pageNumber, std::vector<uint8_t>& outPageData);

    // Check whether (pid, pageNumber) currently exists in the backing store.
    bool hasPage(int pid, size_t pageNumber) const;

    // Remove all stored pages belonging to a finished/terminated process.
    void removeProcessPages(int pid);

    // Reset/clear backing store contents and file.
    void clear();

    const std::string& getFilePath() const;

private:
    // One saved page is identified by (process id, page number).
    using PageKey = std::pair<int, size_t>;

    std::string filePath_ = DEFAULT_FILENAME;
    mutable std::mutex mutex_;

    // A quick "table of contents" so hasPage() does not need to open the file.
    std::set<PageKey> index_;

    // Helpers that read/write the WHOLE text file. They do not lock the mutex,
    // because the public functions above already locked it before calling them.
    bool loadAllRecords(std::map<PageKey, std::string>& records) const;
    bool saveAllRecords(const std::map<PageKey, std::string>& records) const;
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
    // Pre-allocate physicalMemory_ of size config.maxOverallMem bytes,
    // initialize frames_ vector (maxOverallMem / memPerFrame), and initialize BackingStore.
    bool initialize(const Config& config);

    // Register process virtual memory metadata & PageTable.
    // Note: Per spec, physical frame allocation and page fault handling only occur
    // when the process is assigned to a CPU worker (demand paging).
    void registerProcess(const std::shared_ptr<Process>& process);

    // Free all physical frames, PageTable entries, and backing store pages owned by pid.
    void releaseProcess(int pid);

    // Demand-paging entry point:
    // - If pageNumber is already in a physical frame, return SUCCESS.
    // - Otherwise handle page fault: find free frame or evict victim frame to backing store,
    //   load requested page (zero-initialized or from backing store), increment numPagedIn_,
    //   and return PAGE_FAULT_RESOLVED.
    MemoryAccessResult ensurePageLoaded(Process& process, size_t pageNumber, uint64_t currentTick);

    // Ensure the page(s) covering the 64-byte symbol table segment are resident in physical memory
    // before variable declarations execute (per spec: DECLARE triggers a page fault if symbol table is not resident).
    MemoryAccessResult ensureSymbolTableLoaded(Process& process, uint64_t currentTick);

    // Thread-safe emulated READ (uint16_t):
    // - Bounds check virtualAddress against process memory size; return ACCESS_VIOLATION if out of range.
    // - Ensure target page(s) are loaded via demand paging (handling page faults).
    // - Read 2-byte uint16_t from physicalMemory_ (uninitialized memory returns 0).
    MemoryAccessResult readUint16(Process& process,
                                  uint32_t virtualAddress,
                                  uint16_t& outValue,
                                  uint64_t currentTick);

    // Thread-safe emulated WRITE (uint16_t):
    // - Bounds check virtualAddress against process memory size; return ACCESS_VIOLATION if out of range.
    // - Ensure target page(s) are loaded via demand paging (handling page faults).
    // - Write 2-byte uint16_t into physicalMemory_ and mark page dirty.
    MemoryAccessResult writeUint16(Process& process,
                                   uint32_t virtualAddress,
                                   uint16_t value,
                                   uint64_t currentTick);

    // Return snapshot of total/used/free memory, frames, and numPagedIn/numPagedOut for process-smi & vmstat.
    MemoryStats getStats() const;

    // Return resident physical memory bytes currently held by pid for process-smi.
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

    // FIFO order of occupied frames: the frame at the FRONT has been in memory
    // the longest, so it is the one we evict first (First-In-First-Out).
    std::deque<int> fifoQueue_;

    // Same as ensurePageLoaded(), but assumes mutex_ is ALREADY locked.
    // We need this because readUint16/writeUint16 lock the mutex themselves,
    // and locking the same (non-recursive) mutex twice would freeze the program.
    MemoryAccessResult ensurePageLoadedLocked(Process& process,
                                              size_t pageNumber,
                                              uint64_t currentTick);

    // Turns a virtual byte address into an index inside physicalMemory_.
    // Handles the page fault (if any) on the way. Mutex must already be locked.
    MemoryAccessResult translateAddress(Process& process,
                                        uint32_t virtualAddress,
                                        uint64_t currentTick,
                                        size_t& outPhysicalIndex);

    // Return index of first unoccupied frame, or -1 if physical memory is full.
    int findFreeFrame() const;

    // Page replacement algorithm (e.g., FIFO or LRU) to select a victim frame index.
    int selectVictimFrame() const;

    // Write victim frame bytes to backing store, unmap owner's PageTableEntry,
    // increment numPagedOut_, and mark frame free.
    bool evictFrame(int frameIndex);

    // Load page from backing store (or zero-fill if first access) into frameIndex,
    // update PageTable and FrameInfo, and increment numPagedIn_.
    bool loadPageIntoFrame(Process& process,
                           size_t pageNumber,
                           int frameIndex,
                           uint64_t currentTick);
};
