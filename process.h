#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

enum class SchedulerType {
    FCFS,
    RR
};

struct Config {
    static constexpr uint32_t MIN_CPU_COUNT = 1;
    static constexpr uint32_t MAX_CPU_COUNT = 128;
    static constexpr size_t MIN_CONFIG_MEMORY_BYTES = 8;
    static constexpr size_t MIN_MEMORY_BYTES = 64;    // 2^6
    static constexpr size_t MAX_MEMORY_BYTES = 65536; // 2^16

    // MO1 Parameters
    uint32_t numCpu = 4;
    SchedulerType scheduler = SchedulerType::RR;
    uint32_t quantumCycles = 5;
    uint32_t batchProcessFreq = 1;
    uint32_t minIns = 1000;
    uint32_t maxIns = 2000;
    uint32_t delaysPerExec = 0;

    // MO2 Parameters (memory sizes are powers of two)
    size_t maxOverallMem = 16384;
    size_t memPerFrame = 256;
    size_t minMemPerProc = 1024;
    size_t maxMemPerProc = 4096;

    size_t getTotalFrames() const;
    static bool isPowerOfTwo(size_t value);
    static bool isValidMemorySize(size_t value, size_t minimum = MIN_MEMORY_BYTES);
};

enum class InstructionType {
    PRINT,
    DECLARE,
    ADD,
    SUBTRACT,
    SLEEP,
    FOR,
    READ,
    WRITE
};

struct PrintPart {
    bool isVariable = false;
    std::string text;
};

struct Instruction {
    static constexpr size_t MIN_CUSTOM_INSTRUCTIONS = 1;
    static constexpr size_t MAX_CUSTOM_INSTRUCTIONS = 50; // Strictly 1 to 50 inclusive (not 150)

    InstructionType type = InstructionType::PRINT;
    std::string varName;
    std::string arg1;
    std::string arg2;
    uint16_t literalValue = 0;
    uint16_t literalValue2 = 0;
    bool isArg1Literal = false;
    bool isArg2Literal = false;
    uint64_t memoryAddress = 0;
    std::string message;
    std::vector<PrintPart> printParts;
    uint32_t repeatCount = 0;
    std::vector<Instruction> nestedInstructions;
    std::string rawText;

    // Parse semicolon-separated user-defined instructions from "screen -c".
    // Enforces strictly 1 to 50 top-level instructions (inclusive); returns false with "invalid command" otherwise.
    static bool parseCustomInstructions(const std::string& rawBlock,
                                        std::vector<Instruction>& outInstructions,
                                        std::string& errorMessage);

    // Parse a single instruction statement:
    // - PRINT(...)
    // - DECLARE <var> <int64_clamped_uint16>
    // - ADD <dest> <op1> <op2>
    // - SUBTRACT <dest> <op1> <op2>
    // - SLEEP <ticks>
    // - FOR([<nested>], <repeats>)
    // - READ <var> <hex_address>
    // - WRITE <hex_address> <value_or_var>
    static bool parseSingleInstruction(const std::string& statement,
                                       Instruction& outInstruction,
                                       std::string& errorMessage);

    // Parse hexadecimal memory address string (e.g. "0x500", "0x100000000") into uint64_t.
    static bool parseHexAddress(const std::string& hexStr, uint64_t& outAddress);

    // TODO: Clamp signed 64-bit arithmetic result into [0, UINT16_MAX].
    static uint16_t clampUint16(int64_t value);

    // TODO: Format instruction back into a human-readable string for debugging/logs.
    std::string toString() const;
};

class InstructionGenerator {
public:
    // TODO: Generate a randomized sequence of `count` instructions for a process with
    // `processMemorySizeBytes` allocated virtual memory:
    // - Include MO1 instructions (PRINT, DECLARE, ADD, SUBTRACT, SLEEP, FOR up to 3 nesting levels)
    // - Include MO2 memory access instructions (READ, WRITE) targeting hex addresses within
    //   [0, processMemorySizeBytes).
    std::vector<Instruction> generateRandomInstructions(size_t count,
                                                        size_t processMemorySizeBytes) const;

    // TODO: Roll a random instruction count uniformly in [config.minIns, config.maxIns].
    size_t rollInstructionCount(const Config& config) const;

    // TODO: Roll a valid power-of-2 memory size in [config.minMemPerProc, config.maxMemPerProc].
    size_t rollProcessMemorySize(const Config& config) const;
};

enum class ProcessState {
    READY,
    RUNNING,
    SLEEPING,
    FINISHED,
    MEMORY_VIOLATION,
    WAITING_FOR_MEMORY
};

struct MemoryViolationInfo {
    bool occurred = false;
    uint64_t faultingAddress = 0;
    std::string timestamp;
};

struct ProcessLogEntry {
    std::string timestamp;
    int coreId = -1;
    std::string message;
};

class MemoryManager;
enum class MemoryAccessResult;

class Process {
public:
    static constexpr size_t SYMBOL_TABLE_SIZE_BYTES = 64;
    static constexpr size_t MAX_VARIABLES = 32;
    static constexpr size_t VARIABLE_SIZE_BYTES = 2; // uint16_t = 2 bytes
    static constexpr uint64_t SYMBOL_TABLE_BASE_ADDRESS = 0x0000;

    Process(int pid,
            std::string name,
            size_t memorySizeBytes,
            size_t pageSizeBytes,
            std::vector<Instruction> instructions,
            MemoryManager* memoryManager = nullptr);

    // Identity & metadata
    int getPid() const;
    const std::string& getName() const;
    const std::string& getCreationTimestamp() const;

    // Lifecycle state & core assignment
    ProcessState getState() const;
    void setState(ProcessState state);
    int getAssignedCoreId() const;
    void setAssignedCoreId(int coreId);

    // Memory geometry
    size_t getMemorySizeBytes() const;
    size_t getPageSizeBytes() const;
    size_t getNumPages() const;
    size_t nextAdmissionPage();

    // Instruction execution progress
    size_t getCurrentInstructionIndex() const;
    size_t getTotalInstructions() const;
    bool hasNextInstruction() const;
    const Instruction& peekCurrentInstruction() const;
    void advanceInstruction();
    bool isFinished() const;

    // Sleep / Round-Robin quantum / busy-wait delay counters
    uint32_t getSleepTicksRemaining() const;
    void setSleepTicksRemaining(uint32_t ticks);
    void decrementSleepTick();

    uint32_t getQuantumTicksUsed() const;
    void incrementQuantumTicksUsed();
    void resetQuantumTicksUsed();

    uint32_t getDelayTicksRemaining() const;
    void setDelayTicksRemaining(uint32_t ticks);
    void decrementDelayTick();

    // Symbol table (64-byte segment, max 32 uint16_t variables)
    bool declareVariable(const std::string& varName,
                         uint16_t value,
                         uint64_t tick = 0,
                         MemoryAccessResult* outMemResult = nullptr);
    bool setVariable(const std::string& varName,
                     uint16_t value,
                     uint64_t tick = 0,
                     MemoryAccessResult* outMemResult = nullptr);
    bool getVariable(const std::string& varName,
                     uint16_t& outValue,
                     uint64_t tick = 0,
                     MemoryAccessResult* outMemResult = nullptr) const;
    // create an arithmetic operand with value 0 on first use
    bool getOrDeclareVariable(const std::string& varName,
                              uint16_t& outValue,
                              uint64_t tick = 0,
                              MemoryAccessResult* outMemResult = nullptr);
    bool canDeclareVariables(const Instruction& instruction) const;
    bool hasVariable(const std::string& varName) const;
    size_t getVariableCount() const;
    size_t getSymbolTableBytesUsed() const;

    // Memory bounds & access violation tracking (MO2 screen -r reporting)
    bool isValidMemoryAddress(uint64_t address, size_t accessBytes = VARIABLE_SIZE_BYTES) const;
    void markMemoryViolation(uint64_t faultingAddress, const std::string& timestamp);
    MemoryViolationInfo getMemoryViolationInfo() const;

    // Execution output logs (for PRINT instructions and process-smi)
    void appendLog(const std::string& timestamp, int coreId, const std::string& message);
    std::vector<ProcessLogEntry> getLogs() const;

private:
    int pid_ = -1;
    std::string name_;
    std::string creationTimestamp_;
    ProcessState state_ = ProcessState::READY;
    int assignedCoreId_ = -1;

    size_t memorySizeBytes_ = 0;
    size_t pageSizeBytes_ = 0;
    size_t numPages_ = 0;
    size_t admissionPage_ = 0;

    std::vector<Instruction> instructions_;
    size_t currentInstructionIndex_ = 0;

    struct CursorFrame {
        const std::vector<Instruction>* body;
        size_t index;
        uint32_t remaining;
    };
    std::vector<CursorFrame> cursor_;
    void seekNext();

    uint32_t sleepTicksRemaining_ = 0;
    uint32_t quantumTicksUsed_ = 0;
    uint32_t delayTicksRemaining_ = 0;

    // 64-byte symbol table segment storing up to 32 uint16_t variables
    struct VariableSlot {
        uint16_t address;
        uint16_t standaloneValue; // used by processes constructed without a pager
    };
    std::unordered_map<std::string, VariableSlot> symbolTable_;
    MemoryManager* memoryManager_;
    MemoryViolationInfo violationInfo_;
    std::vector<ProcessLogEntry> logs_;

    mutable std::mutex mutex_;
};
