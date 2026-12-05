#include "process.h"
#include "memory.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <ctime>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>
#include <utility>

namespace {
class Parser {
    const std::string& text;
    size_t position = 0;
    size_t count = 0;

    // move past spaces between instruction arguments
    void skipSpaces() {
        while (position < text.size() && std::isspace(static_cast<unsigned char>(text[position]))) {
            ++position;
        }
    }
    bool consume(char ch) {
        skipSpaces();
        if (position == text.size() || text[position] != ch) {
            return false;
        }
        ++position;
        return true;
    }
    std::string readWord() {
        skipSpaces();
        size_t start = position;
        while (position < text.size() &&
               (std::isalnum(static_cast<unsigned char>(text[position])) || text[position] == '_')) {
            ++position;
        }
        return text.substr(start, position - start);
    }
    static bool isVariableName(const std::string& s) {
        return !s.empty() && (s[0] == '_' || std::isalpha(static_cast<unsigned char>(s[0])));
    }
    static bool parseNumber(const std::string& s, uint32_t& value) {
        if (s.empty()) {
            return false;
        }
        auto parseResult = std::from_chars(s.data(), s.data() + s.size(), value);
        return parseResult.ec == std::errc{} && parseResult.ptr == s.data() + s.size();
    }
    static bool parseClampedInteger(const std::string& s, uint16_t& outClamped) {
        if (s.empty()) {
            return false;
        }
        size_t idx = 0;
        bool negative = false;
        if (s[0] == '-') {
            negative = true;
            idx = 1;
        }
        if (idx >= s.size()) {
            return false;
        }
        for (size_t i = idx; i < s.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
                return false;
            }
        }
        int64_t value = 0;
        auto parseResult = std::from_chars(s.data(), s.data() + s.size(), value);
        if (parseResult.ec == std::errc::result_out_of_range) {
            outClamped = negative ? 0 : UINT16_MAX;
            return true;
        }
        if (parseResult.ec != std::errc{} || parseResult.ptr != s.data() + s.size()) {
            return false;
        }
        outClamped = Instruction::clampUint16(value);
        return true;
    }
    bool readOperand(std::string& arg, bool& literal, uint16_t& outLiteralValue) {
        skipSpaces();
        size_t start = position;
        if (position < text.size() && text[position] == '-') {
            ++position;
            while (position < text.size() &&
                   (std::isalnum(static_cast<unsigned char>(text[position])) ||
                    text[position] == '_')) {
                ++position;
            }
            arg = text.substr(start, position - start);
            uint16_t clamped = 0;
            if (!parseClampedInteger(arg, clamped)) {
                literal = false;
                outLiteralValue = 0;
                return false;
            }
            literal = true;
            outLiteralValue = clamped;
            arg = std::to_string(clamped);
            return true;
        }

        arg = readWord();
        uint16_t clamped = 0;
        if (parseClampedInteger(arg, clamped)) {
            literal = true;
            outLiteralValue = clamped;
            arg = std::to_string(clamped);
            return true;
        }
        literal = false;
        outLiteralValue = 0;
        return isVariableName(arg);
    }
    bool readQuotedString(std::string& out) {
        if (!consume('"')) {
            return false;
        }
        out.clear();
        while (position < text.size() && text[position] != '"') {
            if (text[position] == '\\' && ++position == text.size()) {
                return false;
            }
            out += text[position++];
        }
        return consume('"');
    }
    bool readPrintPart(PrintPart& part) {
        skipSpaces();
        if (position < text.size() && text[position] == '"') {
            part.isVariable = false;
            return readQuotedString(part.text);
        }
        std::string arg;
        bool isLit = false;
        uint16_t litVal = 0;
        if (!readOperand(arg, isLit, litVal)) {
            return false;
        }
        if (isLit) {
            part.isVariable = false;
            part.text = std::to_string(litVal);
        } else {
            part.isVariable = true;
            part.text = std::move(arg);
        }
        return true;
    }
    bool readInstruction(Instruction& instruction, unsigned depth) {
        skipSpaces();
        size_t start = position;
        if (depth == 0 && ++count > Instruction::MAX_CUSTOM_INSTRUCTIONS) {
            return false;
        }
        auto command = readWord();
        // keep quoted messages together even when they contain a semicolon
        if (command == "PRINT") {
            instruction.type = InstructionType::PRINT;
            if (!consume('(')) {
                return false;
            }
            skipSpaces();
            if (!consume(')')) {
                do {
                    PrintPart part;
                    if (!readPrintPart(part)) {
                        return false;
                    }
                    instruction.printParts.push_back(std::move(part));
                } while (consume('+'));
                if (!consume(')')) {
                    return false;
                }
            }
            if (instruction.printParts.size() == 1 && !instruction.printParts[0].isVariable) {
                instruction.message = instruction.printParts[0].text;
            } else if (instruction.printParts.size() == 1 && instruction.printParts[0].isVariable) {
                instruction.arg1 = instruction.printParts[0].text;
            } else if (instruction.printParts.size() == 2 &&
                       !instruction.printParts[0].isVariable &&
                       instruction.printParts[1].isVariable) {
                instruction.message = instruction.printParts[0].text;
                instruction.arg1 = instruction.printParts[1].text;
            }
        } else if (command == "FOR") {
            instruction.type = InstructionType::FOR;
            if (depth >= 3 || !consume('(') || !consume('[')) {
                return false;
            }
            // read the loop body before its repeat count (allowing optional trailing ';')
            do {
                Instruction child;
                if (!readInstruction(child, depth + 1)) {
                    return false;
                }
                instruction.nestedInstructions.push_back(std::move(child));
                if (!(consume(';') || consume(','))) {
                    break;
                }
                skipSpaces();
            } while (position < text.size() && text[position] != ']');
            if (!consume(']') || !consume(',') || !parseNumber(readWord(), instruction.repeatCount) ||
                !consume(')')) {
                return false;
            }
        } else {
            bool hasParentheses = consume('(');
            auto separator = [&] { return !hasParentheses || consume(','); };
            if (command == "WRITE") {
                instruction.type = InstructionType::WRITE;
                if (!Instruction::parseHexAddress(readWord(), instruction.memoryAddress) ||
                    !separator() ||
                    !readOperand(instruction.arg1, instruction.isArg1Literal,
                                 instruction.literalValue)) {
                    return false;
                }
            } else if (command == "SLEEP") {
                instruction.type = InstructionType::SLEEP;
                std::string ticksWord = readWord();
                uint32_t ticks = 0;
                if (!parseNumber(ticksWord, ticks) || ticks > UINT8_MAX) {
                    return false;
                }
                instruction.arg1 = std::move(ticksWord);
                instruction.isArg1Literal = true;
                instruction.literalValue = static_cast<uint16_t>(ticks);
            } else {
                instruction.varName = readWord();
                if (!isVariableName(instruction.varName) || !separator()) {
                    return false;
                }
                if (command == "READ") {
                    instruction.type = InstructionType::READ;
                    if (!Instruction::parseHexAddress(readWord(), instruction.memoryAddress)) {
                        return false;
                    }
                } else {
                    if (!readOperand(instruction.arg1, instruction.isArg1Literal,
                                     instruction.literalValue)) {
                        return false;
                    }
                    if (command == "DECLARE") {
                        instruction.type = InstructionType::DECLARE;
                        if (!instruction.isArg1Literal) {
                            return false;
                        }
                    } else {
                        if (command != "ADD" && command != "SUBTRACT") {
                            return false;
                        }
                        instruction.type =
                            command == "ADD" ? InstructionType::ADD : InstructionType::SUBTRACT;
                        if (!separator() ||
                            !readOperand(instruction.arg2, instruction.isArg2Literal,
                                         instruction.literalValue2)) {
                            return false;
                        }
                    }
                }
            }
            if (hasParentheses && !consume(')')) {
                return false;
            }
        }
        instruction.rawText = text.substr(start, position - start);
        return true;
    }

  public:
    explicit Parser(const std::string& input) : text(input) {}
    bool parse(std::vector<Instruction>& out, bool singleInstruction) {
        do {
            Instruction instruction;
            if (!readInstruction(instruction, 0)) {
                return false;
            }
            out.push_back(std::move(instruction));
            skipSpaces();
            if (position == text.size()) {
                return true;
            }
            if (singleInstruction || !consume(';')) {
                return false;
            }
            skipSpaces();
        } while (position < text.size());
        return true;
    }
};

size_t roll(size_t low, size_t high) {
    static thread_local std::mt19937 engine(std::random_device{}());
    return std::uniform_int_distribution<size_t>(low, high)(engine);
}

Instruction generate(size_t bytes, unsigned depth) {
    std::ostringstream line;
    // stop generating nested loops after the third level
    size_t instructionType = roll(0, depth < 3 ? 7 : 6);
    size_t value = roll(0, 30);
    switch (instructionType) {
        case 0:
            line << "PRINT()";
            break;
        case 1:
            line << "DECLARE x " << value;
            break;
        case 2:
            line << "ADD x x " << value;
            break;
        case 3:
            line << "SUBTRACT x x " << value;
            break;
        case 4:
            line << "SLEEP " << roll(1, 5);
            break;
        case 5: {
            const size_t minAddr =
                (bytes > Process::SYMBOL_TABLE_SIZE_BYTES) ? Process::SYMBOL_TABLE_SIZE_BYTES : 0;
            line << "READ x 0x" << std::hex << roll(minAddr, bytes - 2);
            break;
        }
        case 6: {
            const size_t minAddr =
                (bytes > Process::SYMBOL_TABLE_SIZE_BYTES) ? Process::SYMBOL_TABLE_SIZE_BYTES : 0;
            line << "WRITE 0x" << std::hex << roll(minAddr, bytes - 2) << " x";
            break;
        }
        default:
            line << "FOR([" << generate(bytes, depth + 1).rawText << "], " << roll(1, 3) << ')';
    }
    Instruction instruction;
    std::string error;
    Instruction::parseSingleInstruction(line.str(), instruction, error);
    return instruction;
}
} // namespace

bool Instruction::parseCustomInstructions(const std::string& text, std::vector<Instruction>& out,
                                          std::string& error) {
    // TODO: Split rawBlock by ';', ignore empty trailing whitespace, validate count in
    // [MIN_CUSTOM_INSTRUCTIONS, MAX_CUSTOM_INSTRUCTIONS] (1..50), and parse each statement.
    out.clear();
    if (!Parser(text).parse(out, false)) {
        out.clear();
        error = "invalid command";
        return false;
    }
    error.clear();
    return true;
}

bool Instruction::parseSingleInstruction(const std::string& text, Instruction& out, std::string& error) {
    // TODO: Parse PRINT, DECLARE, ADD, SUBTRACT, SLEEP, FOR, READ, and WRITE syntax.
    std::vector<Instruction> parsed;
    if (!Parser(text).parse(parsed, true)) {
        out = {};
        error = "invalid command";
        return false;
    }
    out = std::move(parsed.front());
    error.clear();
    return true;
}

bool Instruction::parseHexAddress(const std::string& s, uint64_t& address) {
    if (s.size() < 3 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) {
        return false;
    }
    uint64_t value = 0;
    auto parseResult = std::from_chars(s.data() + 2, s.data() + s.size(), value, 16);
    if (parseResult.ec != std::errc{} || parseResult.ptr != s.data() + s.size()) {
        return false;
    }
    address = value;
    return true;
}

uint16_t Instruction::clampUint16(int64_t value) {
    // TODO: Clamp value into [0, 65535].
    return static_cast<uint16_t>(std::clamp<int64_t>(value, 0, UINT16_MAX));
}

std::string Instruction::toString() const {
    // TODO: Return formatted representation of this instruction.
    return rawText;
}

std::vector<Instruction> InstructionGenerator::generateRandomInstructions(size_t count,
                                                                          size_t bytes) const {
    // TODO: Populate vector with `count` randomized MO1 + MO2 (READ/WRITE) instructions.
    std::vector<Instruction> result;
    if (bytes < 2) {
        return result;
    }
    result.reserve(count);
    while (result.size() < count) {
        result.push_back(generate(bytes, 0));
    }
    return result;
}

size_t InstructionGenerator::rollInstructionCount(const Config& config) const {
    // TODO: Return random value in [config.minIns, config.maxIns].
    return roll(config.minIns, config.maxIns);
}

size_t InstructionGenerator::rollProcessMemorySize(const Config& config) const {
    // TODO: Pick random power-of-2 size between config.minMemPerProc and config.maxMemPerProc.
    size_t steps = 0;
    for (size_t size = config.minMemPerProc; size < config.maxMemPerProc; size *= 2) {
        ++steps;
    }
    return config.minMemPerProc << roll(0, steps);
}

size_t Config::getTotalFrames() const {
    if (memPerFrame == 0) {
        return 0;
    }
    return maxOverallMem / memPerFrame;
}

bool Config::isPowerOfTwo(size_t value) { return value != 0 && (value & (value - 1)) == 0; }

bool Config::isValidMemorySize(size_t value, size_t minimum) {
    return value >= minimum && value <= MAX_MEMORY_BYTES && isPowerOfTwo(value);
}

Process::Process(int pid, std::string name, size_t memorySizeBytes, size_t pageSizeBytes,
                 std::vector<Instruction> instructions, MemoryManager* memoryManager)
    : pid_(pid), name_(std::move(name)), memorySizeBytes_(memorySizeBytes),
      pageSizeBytes_(pageSizeBytes),
      numPages_(pageSizeBytes > 0
                    ? (memorySizeBytes / pageSizeBytes + (memorySizeBytes % pageSizeBytes != 0))
                    : 0),
      instructions_(std::move(instructions)), memoryManager_(memoryManager) {
    // TODO: Capture formatted creation timestamp (e.g., MM/DD/YYYY, HH:MM:SS AM/PM)
    // and handle ceiling division if memorySizeBytes is not divisible by pageSizeBytes.
    std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::ostringstream stamp;
    stamp << std::put_time(&local, "%m/%d/%Y, %I:%M:%S %p");
    creationTimestamp_ = stamp.str();
    cursor_.push_back({&instructions_, 0, 1});
    seekNext();
}

int Process::getPid() const { return pid_; }

const std::string& Process::getName() const { return name_; }

const std::string& Process::getCreationTimestamp() const { return creationTimestamp_; }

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

size_t Process::getMemorySizeBytes() const { return memorySizeBytes_; }

size_t Process::getPageSizeBytes() const { return pageSizeBytes_; }

size_t Process::nextAdmissionPage() {
    // Only the worker holding this process advances admission.
    const size_t page = admissionPage_;
    admissionPage_ = (page + 1) % numPages_;
    return page;
}

size_t Process::getNumPages() const { return numPages_; }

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
    return state_ != ProcessState::MEMORY_VIOLATION && state_ != ProcessState::FINISHED &&
           !cursor_.empty();
}

const Instruction& Process::peekCurrentInstruction() const {
    // TODO: Ensure caller checks hasNextInstruction() before peeking; handle nested FOR expansion.
    static const Instruction empty{};
    std::lock_guard<std::mutex> lock(mutex_);
    if (cursor_.empty()) {
        return empty;
    }
    const auto& frame = cursor_.back();
    return (*frame.body)[frame.index];
}

// skip loops whose bodies have no executable instructions
static bool hasWork(const Instruction& i) {
    return i.type != InstructionType::FOR ||
           (i.repeatCount &&
            std::any_of(i.nestedInstructions.begin(), i.nestedInstructions.end(), hasWork));
}

void Process::seekNext() {
    // keep the outer instruction index on the loop until its last repeat
    while (!cursor_.empty()) {
        auto& frame = cursor_.back();
        currentInstructionIndex_ = cursor_.front().index;
        if (frame.index == frame.body->size()) {
            if (--frame.remaining > 0) {
                frame.index = 0;
            } else {
                cursor_.pop_back();
                if (!cursor_.empty()) {
                    ++cursor_.back().index;
                }
            }
            continue;
        }
        const auto& instruction = (*frame.body)[frame.index];
        if (instruction.type != InstructionType::FOR) {
            return;
        }
        if (hasWork(instruction)) {
            cursor_.push_back({&instruction.nestedInstructions, 0, instruction.repeatCount});
        } else {
            ++frame.index;
        }
    }
    currentInstructionIndex_ = instructions_.size();
}

void Process::advanceInstruction() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cursor_.empty()) {
        ++cursor_.back().index;
        seekNext();
    }
}

bool Process::isFinished() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_ == ProcessState::FINISHED;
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

bool Process::declareVariable(const std::string& varName,
                              uint16_t value,
                              uint64_t tick,
                              MemoryAccessResult* outMemResult) {
    return setVariable(varName, value, tick, outMemResult);
}

bool Process::setVariable(const std::string& varName,
                          uint16_t value,
                          uint64_t tick,
                          MemoryAccessResult* outMemResult) {
    if (outMemResult) {
        *outMemResult = MemoryAccessResult::SUCCESS;
    }

    bool isNew = false;
    uint16_t address = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = symbolTable_.find(varName);
        isNew = (it == symbolTable_.end());
        if (isNew && symbolTable_.size() >= std::min<size_t>(MAX_VARIABLES, memorySizeBytes_ / VARIABLE_SIZE_BYTES)) {
            return false;
        }
        address = isNew ? static_cast<uint16_t>(symbolTable_.size() * VARIABLE_SIZE_BYTES)
                        : it->second.address;
        if (!memoryManager_) {
            symbolTable_[varName] = {address, value};
            return true;
        }
    }

    // Perform paged memory write outside Process::mutex_ so MemoryManager / disk flush never
    // blocks scheduler queue inspection or CLI threads.
    const MemoryAccessResult result = memoryManager_->writeUint16(*this, address, value, tick);
    if (outMemResult) {
        *outMemResult = result;
    }
    if (result != MemoryAccessResult::SUCCESS &&
        result != MemoryAccessResult::PAGE_FAULT_RESOLVED) {
        return false;
    }

    if (isNew) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (symbolTable_.find(varName) == symbolTable_.end()) {
            symbolTable_[varName] = {address, 0};
        }
    }
    return true;
}

bool Process::getVariable(const std::string& varName,
                          uint16_t& outValue,
                          uint64_t tick,
                          MemoryAccessResult* outMemResult) const {
    if (outMemResult) {
        *outMemResult = MemoryAccessResult::SUCCESS;
    }

    VariableSlot slot{0, 0};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = symbolTable_.find(varName);
        if (it == symbolTable_.end()) {
            outValue = 0;
            return false;
        }
        slot = it->second;
        if (!memoryManager_) {
            outValue = slot.standaloneValue;
            return true;
        }
    }

    const MemoryAccessResult result = memoryManager_->readUint16(*this, slot.address, outValue, tick);
    if (outMemResult) {
        *outMemResult = result;
    }
    return result == MemoryAccessResult::SUCCESS ||
           result == MemoryAccessResult::PAGE_FAULT_RESOLVED;
}

bool Process::getOrDeclareVariable(const std::string& varName,
                                   uint16_t& outValue,
                                   uint64_t tick,
                                   MemoryAccessResult* outMemResult) {
    if (outMemResult) {
        *outMemResult = MemoryAccessResult::SUCCESS;
    }

    bool exists = false;
    VariableSlot slot{0, 0};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = symbolTable_.find(varName);
        if (it != symbolTable_.end()) {
            exists = true;
            slot = it->second;
            if (!memoryManager_) {
                outValue = slot.standaloneValue;
                return true;
            }
        }
    }

    if (exists) {
        const MemoryAccessResult result =
            memoryManager_->readUint16(*this, slot.address, outValue, tick);
        if (outMemResult) {
            *outMemResult = result;
        }
        return result == MemoryAccessResult::SUCCESS ||
               result == MemoryAccessResult::PAGE_FAULT_RESOLVED;
    }

    outValue = 0;
    return setVariable(varName, 0, tick, outMemResult);
}

bool Process::canDeclareVariables(const Instruction& instruction) const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t required = symbolTable_.size();
    if (!symbolTable_.count(instruction.varName)) {
        ++required;
    }
    if (instruction.type == InstructionType::ADD || instruction.type == InstructionType::SUBTRACT) {
        if (!instruction.isArg1Literal && instruction.arg1 != instruction.varName &&
            !symbolTable_.count(instruction.arg1)) {
            ++required;
        }
        if (!instruction.isArg2Literal && instruction.arg2 != instruction.varName &&
            (instruction.isArg1Literal || instruction.arg2 != instruction.arg1) &&
            !symbolTable_.count(instruction.arg2)) {
            ++required;
        }
    }
    return required <= std::min<size_t>(MAX_VARIABLES, memorySizeBytes_ / VARIABLE_SIZE_BYTES);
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

bool Process::isValidMemoryAddress(uint64_t address, size_t accessBytes) const {
    return address < memorySizeBytes_ && accessBytes <= memorySizeBytes_ - address;
}

void Process::markMemoryViolation(uint64_t faultingAddress, const std::string& timestamp) {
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
