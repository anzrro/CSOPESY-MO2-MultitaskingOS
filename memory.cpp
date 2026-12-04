#include "memory.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

// ---------------------------------------------------------------------------
// Small helper functions (only used inside this file)
// ---------------------------------------------------------------------------
namespace {

// Turns raw bytes into a hex string so they can be saved in a plain text file.
// Example: bytes {10, 255} become "0AFF".
std::string bytesToHex(const std::vector<uint8_t>& bytes) {
    static const char digits[] = "0123456789ABCDEF";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        text.push_back(digits[b >> 4]);   // the "left" hex digit
        text.push_back(digits[b & 0x0F]); // the "right" hex digit
    }
    return text;
}

// Turns one hex character ('0'-'9', 'A'-'F', 'a'-'f') into its number (0-15).
// Returns -1 if the character is not a hex digit.
int hexDigitValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// The opposite of bytesToHex(): "0AFF" becomes bytes {10, 255}.
std::vector<uint8_t> hexToBytes(const std::string& text) {
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i + 1 < text.size(); i += 2) {
        int high = hexDigitValue(text[i]);
        int low = hexDigitValue(text[i + 1]);
        if (high < 0 || low < 0) {
            break; // garbage in the file, stop reading
        }
        bytes.push_back(static_cast<uint8_t>(high * 16 + low));
    }
    return bytes;
}

// Page 0 always holds the 64-byte symbol table (it starts at address 0),
// so we label it in the file to make the backing store easier to read.
const char* pageTypeLabel(size_t pageNumber) {
    return pageNumber == 0 ? "SYMBOL_TABLE" : "DATA";
}

} // namespace

// ---------------------------------------------------------------------------
// PageTable
// ---------------------------------------------------------------------------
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
    // Count how many pages are currently sitting in physical memory (valid == true).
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
    // "Map" = connect a virtual page to a physical frame.
    if (pageNumber >= entries_.size()) {
        return;
    }
    entries_[pageNumber].frameNumber = frameNumber;
    entries_[pageNumber].valid = true;
    entries_[pageNumber].dirty = false; // a freshly loaded page matches what is on "disk"
    entries_[pageNumber].loadedTick = currentTick;
    entries_[pageNumber].lastAccessedTick = currentTick;
}

void PageTable::unmapPage(size_t pageNumber) {
    // "Unmap" = the page no longer lives in a frame (it was evicted).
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

// ---------------------------------------------------------------------------
// BackingStore  (the "hard disk" of our emulator, saved as a text file)
//
// File format (one record = 2 lines), same idea as the Week 9-11 lecture:
//   [PID: 1][PAGE: 0][TYPE: SYMBOL_TABLE]
//   00000A0005...   <- the page's bytes written as hex
// ---------------------------------------------------------------------------

// Reads the whole text file and fills `records` with every saved page.
bool BackingStore::loadAllRecords(std::map<PageKey, std::string>& records) const {
    records.clear();
    std::ifstream file(filePath_);
    if (!file.is_open()) {
        return true; // no file yet just means "nothing saved yet"
    }

    std::string headerLine;
    std::string dataLine;
    while (std::getline(file, headerLine)) {
        if (headerLine.empty()) {
            continue; // skip blank lines
        }
        int pid = 0;
        unsigned long long page = 0;
        // Pull the PID and PAGE numbers out of the header line.
        if (std::sscanf(headerLine.c_str(), "[PID: %d][PAGE: %llu]", &pid, &page) != 2) {
            continue; // not a header line, ignore it
        }
        if (!std::getline(file, dataLine)) {
            break;
        }
        records[PageKey(pid, static_cast<size_t>(page))] = dataLine;
    }
    return true;
}

// Overwrites the text file with every page in `records`.
bool BackingStore::saveAllRecords(const std::map<PageKey, std::string>& records) const {
    std::ofstream file(filePath_, std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }
    for (const auto& record : records) {
        file << "[PID: " << record.first.first
             << "][PAGE: " << record.first.second
             << "][TYPE: " << pageTypeLabel(record.first.second) << "]\n"
             << record.second << "\n";
    }
    return static_cast<bool>(file);
}

bool BackingStore::initialize(const std::string& filePath) {
    // Start fresh: remember the file name and create/empty the file.
    std::lock_guard<std::mutex> lock(mutex_);
    filePath_ = filePath;
    index_.clear();
    std::ofstream file(filePath_, std::ios::trunc);
    return file.is_open();
}

bool BackingStore::writePage(int pid, size_t pageNumber, const std::vector<uint8_t>& pageData) {
    // Save one page. If (pid, pageNumber) was saved before, it gets replaced.
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<PageKey, std::string> records;
    loadAllRecords(records);
    records[PageKey(pid, pageNumber)] = bytesToHex(pageData);
    if (!saveAllRecords(records)) {
        return false;
    }
    index_.insert(PageKey(pid, pageNumber));
    return true;
}

bool BackingStore::readPage(int pid, size_t pageNumber, std::vector<uint8_t>& outPageData) {
    // Find the page in the file and turn its hex text back into bytes.
    std::lock_guard<std::mutex> lock(mutex_);
    outPageData.clear();
    std::map<PageKey, std::string> records;
    loadAllRecords(records);
    auto found = records.find(PageKey(pid, pageNumber));
    if (found == records.end()) {
        return false;
    }
    outPageData = hexToBytes(found->second);
    return true;
}

bool BackingStore::hasPage(int pid, size_t pageNumber) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return index_.count(PageKey(pid, pageNumber)) > 0;
}

void BackingStore::removeProcessPages(int pid) {
    // Called when a process finishes: throw away all of its saved pages.
    std::lock_guard<std::mutex> lock(mutex_);

    // Quick exit: if this process never had anything saved, don't touch the file.
    bool hasAny = false;
    for (const auto& key : index_) {
        if (key.first == pid) {
            hasAny = true;
            break;
        }
    }
    if (!hasAny) {
        return;
    }

    std::map<PageKey, std::string> records;
    loadAllRecords(records);
    for (auto it = records.begin(); it != records.end();) {
        if (it->first.first == pid) {
            it = records.erase(it);
        } else {
            ++it;
        }
    }
    saveAllRecords(records);

    for (auto it = index_.begin(); it != index_.end();) {
        if (it->first == pid) {
            it = index_.erase(it);
        } else {
            ++it;
        }
    }
}

void BackingStore::clear() {
    // Wipe everything: the file becomes empty and the table of contents too.
    std::lock_guard<std::mutex> lock(mutex_);
    index_.clear();
    std::ofstream file(filePath_, std::ios::trunc);
}

const std::string& BackingStore::getFilePath() const {
    return filePath_;
}

// ---------------------------------------------------------------------------
// MemoryManager  (demand paging + FIFO page replacement)
// ---------------------------------------------------------------------------

bool MemoryManager::initialize(const Config& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    maxOverallMem_ = config.maxOverallMem;
    memPerFrame_ = config.memPerFrame;

    // The "RAM" is just one big array of bytes, all starting at 0.
    physicalMemory_.assign(maxOverallMem_, 0);

    // One FrameInfo per frame, all empty at the start.
    frames_.assign(config.getTotalFrames(), FrameInfo{});

    pageTables_.clear();
    fifoQueue_.clear();
    numPagedIn_ = 0;
    numPagedOut_ = 0;
    return backingStore_.initialize(BackingStore::DEFAULT_FILENAME);
}

void MemoryManager::registerProcess(const std::shared_ptr<Process>& process) {
    // Give the process an (empty) page table. No frames yet! That is the whole
    // point of demand paging: pages are only loaded when they are really needed.
    std::lock_guard<std::mutex> lock(mutex_);
    if (!process) {
        return;
    }

    // We compute the page count ourselves, rounding UP, so a 64-byte process on
    // 256-byte frames still gets 1 page instead of 0.
    size_t numPages = process->getNumPages();
    if (memPerFrame_ > 0) {
        size_t roundedUp = (process->getMemorySizeBytes() + memPerFrame_ - 1) / memPerFrame_;
        numPages = std::max(numPages, roundedUp);
    }
    pageTables_.emplace(process->getPid(), PageTable(numPages));
}

void MemoryManager::releaseProcess(int pid) {
    // The process is done (or crashed): give back everything it was using.
    std::lock_guard<std::mutex> lock(mutex_);

    // 1) Free every frame owned by this process.
    for (auto& frame : frames_) {
        if (frame.occupied && frame.ownerPid == pid) {
            frame = FrameInfo{};
        }
    }

    // 2) Remove the freed frames from the FIFO line.
    fifoQueue_.erase(
        std::remove_if(fifoQueue_.begin(), fifoQueue_.end(),
                       [this](int frameIndex) { return !frames_[frameIndex].occupied; }),
        fifoQueue_.end());

    // 3) Forget the page table and delete its pages from the backing store file.
    pageTables_.erase(pid);
    backingStore_.removeProcessPages(pid);
}

MemoryAccessResult MemoryManager::ensurePageLoaded(Process& process,
                                                   size_t pageNumber,
                                                   uint64_t currentTick) {
    std::lock_guard<std::mutex> lock(mutex_);
    return ensurePageLoadedLocked(process, pageNumber, currentTick);
}

// Steps (same as the lecture's page-fault procedure):
//   1. Is the page number valid for this process?  If not -> access violation.
//   2. Is the page already in a frame?             If yes -> SUCCESS.
//   3. Otherwise it's a PAGE FAULT: find a free frame, or evict a victim.
//   4. Load the page into that frame.
MemoryAccessResult MemoryManager::ensurePageLoadedLocked(Process& process,
                                                         size_t pageNumber,
                                                         uint64_t currentTick) {
    auto tableIt = pageTables_.find(process.getPid());
    if (tableIt == pageTables_.end()) {
        return MemoryAccessResult::OUT_OF_MEMORY; // process was never registered
    }
    PageTable& table = tableIt->second;

    if (pageNumber >= table.getNumPages()) {
        return MemoryAccessResult::ACCESS_VIOLATION;
    }

    if (table.isPageLoaded(pageNumber)) {
        table.touchPage(pageNumber, currentTick);
        int frameNumber = table.getFrameNumber(pageNumber);
        if (frameNumber >= 0 && static_cast<size_t>(frameNumber) < frames_.size()) {
            frames_[frameNumber].lastUsedTick = currentTick;
        }
        return MemoryAccessResult::SUCCESS;
    }

    int frameIndex = findFreeFrame();
    if (frameIndex < 0) {
        frameIndex = selectVictimFrame();
        if (frameIndex < 0 || !evictFrame(frameIndex)) {
            return MemoryAccessResult::OUT_OF_MEMORY;
        }
    }

    if (!loadPageIntoFrame(process, pageNumber, frameIndex, currentTick)) {
        return MemoryAccessResult::OUT_OF_MEMORY;
    }
    return MemoryAccessResult::PAGE_FAULT_RESOLVED;
}

MemoryAccessResult MemoryManager::ensureSymbolTableLoaded(Process& process, uint64_t currentTick) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (memPerFrame_ == 0) {
        return MemoryAccessResult::OUT_OF_MEMORY;
    }

    // The symbol table covers bytes 0 .. 63. Find which page(s) hold those bytes.
    size_t firstPage = Process::SYMBOL_TABLE_BASE_ADDRESS / memPerFrame_;
    size_t lastPage = (Process::SYMBOL_TABLE_BASE_ADDRESS + Process::SYMBOL_TABLE_SIZE_BYTES - 1) / memPerFrame_;

    MemoryAccessResult overall = MemoryAccessResult::SUCCESS;
    for (size_t page = firstPage; page <= lastPage; ++page) {
        MemoryAccessResult result = ensurePageLoadedLocked(process, page, currentTick);
        if (result == MemoryAccessResult::PAGE_FAULT_RESOLVED) {
            overall = result;
        } else if (result != MemoryAccessResult::SUCCESS) {
            return result;
        }
    }
    return overall;
}

// Converts a virtual address (like 0x500) into a real index in physicalMemory_.
// A page fault is handled automatically if the page isn't in RAM yet.
MemoryAccessResult MemoryManager::translateAddress(Process& process,
                                                   uint32_t virtualAddress,
                                                   uint64_t currentTick,
                                                   size_t& outPhysicalIndex) {
    if (memPerFrame_ == 0) {
        return MemoryAccessResult::OUT_OF_MEMORY;
    }

    size_t pageNumber = virtualAddress / memPerFrame_; // which page?
    size_t offset = virtualAddress % memPerFrame_;     // which byte inside that page?

    MemoryAccessResult result = ensurePageLoadedLocked(process, pageNumber, currentTick);
    if (result != MemoryAccessResult::SUCCESS &&
        result != MemoryAccessResult::PAGE_FAULT_RESOLVED) {
        return result;
    }

    int frameNumber = pageTables_.at(process.getPid()).getFrameNumber(pageNumber);
    if (frameNumber < 0) {
        return MemoryAccessResult::OUT_OF_MEMORY;
    }
    outPhysicalIndex = static_cast<size_t>(frameNumber) * memPerFrame_ + offset;
    return result;
}

MemoryAccessResult MemoryManager::readUint16(Process& process,
                                             uint32_t virtualAddress,
                                             uint16_t& outValue,
                                             uint64_t currentTick) {
    std::lock_guard<std::mutex> lock(mutex_);
    outValue = 0;

    // Is the address inside the process's own memory?
    if (!process.isValidMemoryAddress(virtualAddress, Process::VARIABLE_SIZE_BYTES)) {
        return MemoryAccessResult::ACCESS_VIOLATION;
    }

    // A uint16 is 2 bytes. We read them one at a time, because the two bytes
    // could (rarely) sit in two different pages.
    MemoryAccessResult overall = MemoryAccessResult::SUCCESS;
    uint8_t bytes[2] = {0, 0};
    for (uint32_t i = 0; i < 2; ++i) {
        size_t physicalIndex = 0;
        MemoryAccessResult result = translateAddress(process, virtualAddress + i, currentTick, physicalIndex);
        if (result == MemoryAccessResult::PAGE_FAULT_RESOLVED) {
            overall = result;
        } else if (result != MemoryAccessResult::SUCCESS) {
            return result;
        }
        bytes[i] = physicalMemory_[physicalIndex]; // never-written memory is 0
    }

    // Low byte first, high byte second ("little-endian").
    outValue = static_cast<uint16_t>(bytes[0] | (bytes[1] << 8));
    return overall;
}

MemoryAccessResult MemoryManager::writeUint16(Process& process,
                                              uint32_t virtualAddress,
                                              uint16_t value,
                                              uint64_t currentTick) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (!process.isValidMemoryAddress(virtualAddress, Process::VARIABLE_SIZE_BYTES)) {
        return MemoryAccessResult::ACCESS_VIOLATION;
    }

    uint8_t bytes[2] = {static_cast<uint8_t>(value & 0xFF),
                        static_cast<uint8_t>((value >> 8) & 0xFF)};

    MemoryAccessResult overall = MemoryAccessResult::SUCCESS;
    for (uint32_t i = 0; i < 2; ++i) {
        size_t physicalIndex = 0;
        MemoryAccessResult result = translateAddress(process, virtualAddress + i, currentTick, physicalIndex);
        if (result == MemoryAccessResult::PAGE_FAULT_RESOLVED) {
            overall = result;
        } else if (result != MemoryAccessResult::SUCCESS) {
            return result;
        }
        physicalMemory_[physicalIndex] = bytes[i];

        // The page now differs from the backing store copy, so we mark it "dirty".
        size_t pageNumber = (virtualAddress + i) / memPerFrame_;
        pageTables_.at(process.getPid()).markDirty(pageNumber);
    }
    return overall;
}

MemoryStats MemoryManager::getStats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    MemoryStats stats;
    stats.totalMemoryBytes = maxOverallMem_;
    stats.totalFrames = frames_.size();

    // Count how many frames are in use right now.
    size_t used = 0;
    for (const auto& frame : frames_) {
        if (frame.occupied) {
            ++used;
        }
    }
    stats.usedFrames = used;
    stats.freeFrames = frames_.size() - used;
    stats.usedMemoryBytes = used * memPerFrame_;
    stats.freeMemoryBytes = stats.freeFrames * memPerFrame_;
    stats.numPagedIn = numPagedIn_;
    stats.numPagedOut = numPagedOut_;
    return stats;
}

size_t MemoryManager::getProcessResidentMemoryBytes(int pid) const {
    // How many bytes of RAM does this process hold right now?
    std::lock_guard<std::mutex> lock(mutex_);
    size_t frameCount = 0;
    for (const auto& frame : frames_) {
        if (frame.occupied && frame.ownerPid == pid) {
            ++frameCount;
        }
    }
    return frameCount * memPerFrame_;
}

int MemoryManager::findFreeFrame() const {
    // Walk through the frames and return the first empty one.
    for (size_t i = 0; i < frames_.size(); ++i) {
        if (!frames_[i].occupied) {
            return static_cast<int>(i);
        }
    }
    return -1; // memory is full
}

int MemoryManager::selectVictimFrame() const {
    // FIFO: the frame at the front of the line has been in memory the longest.
    if (fifoQueue_.empty()) {
        return -1;
    }
    return fifoQueue_.front();
}

bool MemoryManager::evictFrame(int frameIndex) {
    if (frameIndex < 0 || static_cast<size_t>(frameIndex) >= frames_.size()) {
        return false;
    }
    FrameInfo& frame = frames_[frameIndex];

    if (frame.occupied) {
        auto tableIt = pageTables_.find(frame.ownerPid);
        if (tableIt != pageTables_.end()) {
            PageTable& table = tableIt->second;
            PageTableEntry entry = table.getEntry(frame.pageNumber);

            // Save the page to the backing store when it changed (dirty) or was
            // never saved before. A clean page that is already saved can be
            // dropped without rewriting the file (saves time).
            bool needsSaving = entry.dirty ||
                               !backingStore_.hasPage(frame.ownerPid, frame.pageNumber);
            if (needsSaving) {
                size_t start = static_cast<size_t>(frameIndex) * memPerFrame_;
                std::vector<uint8_t> pageBytes(physicalMemory_.begin() + start,
                                               physicalMemory_.begin() + start + memPerFrame_);
                // Even if the file write fails, we still evict; the page is simply lost
                // from "disk" and will come back zero-filled.
                backingStore_.writePage(frame.ownerPid, frame.pageNumber, pageBytes);
            }

            // The owner's page table must now say "this page is NOT in RAM".
            table.unmapPage(frame.pageNumber);
            table.markInBackingStore(frame.pageNumber, true);
        }
        ++numPagedOut_;
    }

    // Free the frame and take it off the FIFO line.
    frame = FrameInfo{};
    fifoQueue_.erase(std::remove(fifoQueue_.begin(), fifoQueue_.end(), frameIndex),
                     fifoQueue_.end());
    return true;
}

bool MemoryManager::loadPageIntoFrame(Process& process,
                                      size_t pageNumber,
                                      int frameIndex,
                                      uint64_t currentTick) {
    if (frameIndex < 0 || static_cast<size_t>(frameIndex) >= frames_.size()) {
        return false;
    }
    auto tableIt = pageTables_.find(process.getPid());
    if (tableIt == pageTables_.end()) {
        return false;
    }
    PageTable& table = tableIt->second;

    size_t start = static_cast<size_t>(frameIndex) * memPerFrame_;

    // Was this page saved before? If yes, copy it back from the backing store.
    // If not, this is the very first use, so the page starts filled with zeros.
    std::vector<uint8_t> pageBytes;
    bool restored = false;
    if (backingStore_.hasPage(process.getPid(), pageNumber)) {
        restored = backingStore_.readPage(process.getPid(), pageNumber, pageBytes);
    }
    for (size_t i = 0; i < memPerFrame_; ++i) {
        physicalMemory_[start + i] = (restored && i < pageBytes.size()) ? pageBytes[i] : 0;
    }

    // Update our bookkeeping: frame table, page table, FIFO line, counters.
    FrameInfo& frame = frames_[frameIndex];
    frame.occupied = true;
    frame.ownerPid = process.getPid();
    frame.pageNumber = pageNumber;
    frame.loadedTick = currentTick;
    frame.lastUsedTick = currentTick;

    table.mapPage(pageNumber, frameIndex, currentTick);
    fifoQueue_.push_back(frameIndex); // newest arrival goes to the back of the line
    ++numPagedIn_;
    return true;
}
