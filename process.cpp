#include "process.h"

#include <limits>
#include <utility>

size_t Config::getTotalFrames() const {
    if (memPerFrame == 0) {
        return 0;
    }
    return maxOverallMem / memPerFrame;
}

bool Config::isPowerOfTwo(size_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

bool Config::isValidMemorySize(size_t value) {
    return value >= MIN_MEMORY_BYTES && value <= MAX_MEMORY_BYTES && isPowerOfTwo(value);
}

bool Instruction::parseCustomInstructions(const std::string& rawBlock,
                                          std::vector<Instruction>& outInstructions,
                                          std::string& errorMessage) {
    // TODO: Split rawBlock by ';', ignore empty trailing whitespace, validate count in
    // [MIN_CUSTOM_INSTRUCTIONS, MAX_CUSTOM_INSTRUCTIONS] (1..50), and parse each statement.
    (void)rawBlock;
    outInstructions.clear();
    errorMessage = "invalid command";
    return false;
}

bool Instruction::parseSingleInstruction(const std::string& statement,
                                         Instruction& outInstruction,
                                         std::string& errorMessage) {
    // TODO: Parse PRINT, DECLARE, ADD, SUBTRACT, SLEEP, FOR, READ, and WRITE syntax.
    (void)statement;
    outInstruction = Instruction{};
    errorMessage = "invalid command";
    return false;
}

bool Instruction::parseHexAddress(const std::string& hexStr, uint32_t& outAddress) {
    // TODO: Validate "0x"/"0X" prefix and parse hexadecimal digits safely.
    (void)hexStr;
    outAddress = 0;
    return false;
}

uint16_t Instruction::clampUint16(int64_t value) {
    // TODO: Clamp value into [0, 65535].
    if (value < 0) {
        return 0;
    }
    if (value > std::numeric_limits<uint16_t>::max()) {
        return std::numeric_limits<uint16_t>::max();
    }
    return static_cast<uint16_t>(value);
}

std::string Instruction::toString() const {
    // TODO: Return formatted representation of this instruction.
    return rawText;
}

std::vector<Instruction> InstructionGenerator::generateRandomInstructions(
    size_t count,
    size_t processMemorySizeBytes) const {
    // TODO: Populate vector with `count` randomized MO1 + MO2 (READ/WRITE) instructions.
    (void)count;
    (void)processMemorySizeBytes;
    return {};
}

size_t InstructionGenerator::rollInstructionCount(const Config& config) const {
    // TODO: Return random value in [config.minIns, config.maxIns].
    return config.minIns;
}

size_t InstructionGenerator::rollProcessMemorySize(const Config& config) const {
    // TODO: Pick random power-of-2 size between config.minMemPerProc and config.maxMemPerProc.
    return config.minMemPerProc;
}

Process::Process(int pid,
                 std::string name,
                 size_t memorySizeBytes,
                 size_t pageSizeBytes,
                 std::vector<Instruction> instructions)
    : pid_(pid),
      name_(std::move(name)),
      memorySizeBytes_(memorySizeBytes),
      pageSizeBytes_(pageSizeBytes),
      numPages_(pageSizeBytes > 0 ? (memorySizeBytes / pageSizeBytes) : 0),
      instructions_(std::move(instructions)) {
    // TODO: Capture formatted creation timestamp (e.g., MM/DD/YYYY, HH:MM:SS AM/PM)
    // and handle ceiling division if memorySizeBytes is not divisible by pageSizeBytes.
}

int Process::getPid() const {
    return pid_;
}

const std::string& Process::getName() const {
    return name_;
}

const std::string& Process::getCreationTimestamp() const {
    return creationTimestamp_;
}

ProcessState Process::getState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

void Process::setState(ProcessState state) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = state;
}

int Process::getAssignedCoreId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return assignedCoreId_;
}

void Process::setAssignedCoreId(int coreId) {
    std::lock_guard<std::mutex> lock(mutex_);
    assignedCoreId_ = coreId;
}

size_t Process::getMemorySizeBytes() const {
    return memorySizeBytes_;
}

size_t Process::getPageSizeBytes() const {
    return pageSizeBytes_;
}

size_t Process::getNumPages() const {
    return numPages_;
}

size_t Process::getCurrentInstructionIndex() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return currentInstructionIndex_;
}

size_t Process::getTotalInstructions() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return instructions_.size();
}

bool Process::hasNextInstruction() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return currentInstructionIndex_ < instructions_.size();
}

const Instruction& Process::peekCurrentInstruction() const {
    // TODO: Ensure caller checks hasNextInstruction() before peeking; handle nested FOR expansion.
    static const Instruction emptyInstruction{};
    std::lock_guard<std::mutex> lock(mutex_);
    if (currentInstructionIndex_ >= instructions_.size()) {
        return emptyInstruction;
    }
    return instructions_[currentInstructionIndex_];
}

void Process::advanceInstruction() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (currentInstructionIndex_ < instructions_.size()) {
        ++currentInstructionIndex_;
    }
}

bool Process::isFinished() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_ == ProcessState::FINISHED || currentInstructionIndex_ >= instructions_.size();
}

uint32_t Process::getSleepTicksRemaining() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sleepTicksRemaining_;
}

void Process::setSleepTicksRemaining(uint32_t ticks) {
    std::lock_guard<std::mutex> lock(mutex_);
    sleepTicksRemaining_ = ticks;
}

void Process::decrementSleepTick() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (sleepTicksRemaining_ > 0) {
        --sleepTicksRemaining_;
    }
}

uint32_t Process::getQuantumTicksUsed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return quantumTicksUsed_;
}

void Process::incrementQuantumTicksUsed() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++quantumTicksUsed_;
}

void Process::resetQuantumTicksUsed() {
    std::lock_guard<std::mutex> lock(mutex_);
    quantumTicksUsed_ = 0;
}

uint32_t Process::getDelayTicksRemaining() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return delayTicksRemaining_;
}

void Process::setDelayTicksRemaining(uint32_t ticks) {
    std::lock_guard<std::mutex> lock(mutex_);
    delayTicksRemaining_ = ticks;
}

void Process::decrementDelayTick() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (delayTicksRemaining_ > 0) {
        --delayTicksRemaining_;
    }
}

bool Process::declareVariable(const std::string& varName, uint16_t value) {
    // TODO: If varName already exists, update it; otherwise check symbolTable_.size() < MAX_VARIABLES
    // (64-byte / 32-variable limit) and ignore new declarations if limit is reached.
    std::lock_guard<std::mutex> lock(mutex_);
    (void)varName;
    (void)value;
    return false;
}

bool Process::setVariable(const std::string& varName, uint16_t value) {
    // TODO: Update existing variable or declare if within 32-variable limit.
    std::lock_guard<std::mutex> lock(mutex_);
    (void)varName;
    (void)value;
    return false;
}

bool Process::getVariable(const std::string& varName, uint16_t& outValue) const {
    // TODO: Look up variable in symbolTable_; return 0 or false if undeclared per spec.
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = symbolTable_.find(varName);
    if (it == symbolTable_.end()) {
        outValue = 0;
        return false;
    }
    outValue = it->second;
    return true;
}

bool Process::hasVariable(const std::string& varName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return symbolTable_.find(varName) != symbolTable_.end();
}

size_t Process::getVariableCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return symbolTable_.size();
}

size_t Process::getSymbolTableBytesUsed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return symbolTable_.size() * VARIABLE_SIZE_BYTES;
}

bool Process::isValidMemoryAddress(uint32_t address, size_t accessBytes) const {
    // TODO: Check for integer overflow and verify address + accessBytes <= memorySizeBytes_.
    return static_cast<size_t>(address) + accessBytes <= memorySizeBytes_;
}

void Process::markMemoryViolation(uint32_t faultingAddress, const std::string& timestamp) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = ProcessState::MEMORY_VIOLATION;
    violationInfo_.occurred = true;
    violationInfo_.faultingAddress = faultingAddress;
    violationInfo_.timestamp = timestamp;
}

MemoryViolationInfo Process::getMemoryViolationInfo() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return violationInfo_;
}

void Process::appendLog(const std::string& timestamp, int coreId, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    logs_.push_back(ProcessLogEntry{timestamp, coreId, message});
}

std::vector<ProcessLogEntry> Process::getLogs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return logs_;
}
