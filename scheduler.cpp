#include "scheduler.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace {

constexpr uint32_t kCycleDurationMs = 10;

std::string formatCurrentTimestamp(const char* pattern) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::ostringstream oss;
    oss << std::put_time(&local, pattern);
    return oss.str();
}

std::string formatHexAddress(uint64_t address) {
    std::ostringstream oss;
    oss << "0x" << std::hex << address;
    return oss.str();
}

std::string formatBatchProcessName(uint64_t index) {
    std::ostringstream oss;
    oss << "process";
    if (index < 10) {
        oss << '0';
    }
    oss << index;
    return oss.str();
}

} // namespace

CPUWorker::CPUWorker(int coreId,
                     Scheduler& scheduler,
                     MemoryManager& memoryManager,
                     const Config& config)
    : coreId_(coreId),
      scheduler_(scheduler),
      memoryManager_(memoryManager),
      config_(config) {
}

CPUWorker::~CPUWorker() {
    stop();
    join();
}

void CPUWorker::start() {
    if (running_.exchange(true)) {
        return;
    }
    workerThread_ = std::thread(&CPUWorker::workerLoop, this);
}

void CPUWorker::stop() {
    running_.store(false);
    stopCv_.notify_all();
}

void CPUWorker::join() {
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
}

bool CPUWorker::isBusy() const {
    return busy_.load();
}

int CPUWorker::getCoreId() const {
    return coreId_;
}

std::shared_ptr<Process> CPUWorker::getCurrentProcess() const {
    std::lock_guard<std::mutex> lock(processMutex_);
    return currentProcess_;
}

void CPUWorker::sleepForCycle() {
    std::unique_lock<std::mutex> lock(stopMutex_);
    stopCv_.wait_for(lock, std::chrono::milliseconds(kCycleDurationMs), [this]() {
        return !running_.load();
    });
}

void CPUWorker::workerLoop() {
    while (running_.load()) {
        std::shared_ptr<Process> proc = scheduler_.popNextReadyProcess();
        if (!proc) {
            {
                std::lock_guard<std::mutex> lock(processMutex_);
                currentProcess_.reset();
            }
            busy_.store(false);

            // Wait a full cycle interval before recording an idle tick so early wakeups
            // (where another core takes the process) never inflate idle CPU ticks.
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(kCycleDurationMs);
            while (running_.load()) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) {
                    scheduler_.recordIdleTick();
                    break;
                }
                const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - now).count();
                scheduler_.waitForWorkOrCycle(
                    static_cast<uint32_t>(remainingMs > 0 ? remainingMs : 1));
                if (!running_.load()) {
                    break;
                }
                proc = scheduler_.popNextReadyProcess();
                if (proc) {
                    break;
                }
            }
            if (!proc) {
                continue;
            }
        }

        if (proc->getState() == ProcessState::WAITING_FOR_MEMORY) {
            // Stage one page per attempt. The request cannot be fully resident,
            // so no instruction executes and this core accrues an idle tick.
            memoryManager_.ensurePageLoaded(*proc, proc->nextAdmissionPage(),
                                            scheduler_.getCurrentTick());
            sleepForCycle();
            scheduler_.recordIdleTick();
            scheduler_.requeueProcess(proc);
            continue;
        }

        if (!proc->hasNextInstruction()) {
            scheduler_.onProcessCompleted(proc);
            continue;
        }

        {
            std::lock_guard<std::mutex> lock(processMutex_);
            currentProcess_ = proc;
        }
        busy_.store(true);
        proc->setState(ProcessState::RUNNING);
        proc->setAssignedCoreId(coreId_);
        proc->resetQuantumTicksUsed();

        while (running_.load()) {
            const uint64_t currentTick = scheduler_.getCurrentTick();
            const ExecutionOutcome outcome = executeOneCycle(proc, currentTick);

            // Hold the process on this core across the cycle sleep so CPU-Util / Core assignment
            // stay accurate under RR (including quantum-cycles 1) and no other core can
            // double-execute this process in the same millisecond.
            sleepForCycle();

            if (outcome == ExecutionOutcome::MEMORY_VIOLATION) {
                {
                    std::lock_guard<std::mutex> lock(processMutex_);
                    currentProcess_.reset();
                }
                busy_.store(false);
                break;
            }

            if (outcome != ExecutionOutcome::RETRY_MEMORY &&
                !proc->hasNextInstruction() &&
                proc->getState() != ProcessState::SLEEPING) {
                scheduler_.onProcessCompleted(proc);
                {
                    std::lock_guard<std::mutex> lock(processMutex_);
                    currentProcess_.reset();
                }
                busy_.store(false);
                break;
            }

            if (!running_.load()) {
                break;
            }

            if (outcome == ExecutionOutcome::RETRY_MEMORY) {
                if (config_.scheduler == SchedulerType::RR &&
                    proc->getQuantumTicksUsed() >= config_.quantumCycles) {
                    proc->resetQuantumTicksUsed();
                    proc->setState(ProcessState::READY);
                    proc->setAssignedCoreId(-1);
                    scheduler_.requeueProcess(proc);
                    {
                        std::lock_guard<std::mutex> lock(processMutex_);
                        currentProcess_.reset();
                    }
                    busy_.store(false);
                    break;
                }
                continue;
            }

            if (proc->getState() == ProcessState::SLEEPING) {
                proc->setAssignedCoreId(-1);
                proc->resetQuantumTicksUsed();
                scheduler_.requeueProcess(proc);
                {
                    std::lock_guard<std::mutex> lock(processMutex_);
                    currentProcess_.reset();
                }
                busy_.store(false);
                break;
            }

            if (config_.scheduler == SchedulerType::RR &&
                proc->getQuantumTicksUsed() >= config_.quantumCycles) {
                proc->resetQuantumTicksUsed();
                proc->setState(ProcessState::READY);
                proc->setAssignedCoreId(-1);
                scheduler_.requeueProcess(proc);
                {
                    std::lock_guard<std::mutex> lock(processMutex_);
                    currentProcess_.reset();
                }
                busy_.store(false);
                break;
            }
        }

        if (!running_.load()) {
            std::shared_ptr<Process> leftover;
            {
                std::lock_guard<std::mutex> lock(processMutex_);
                leftover = currentProcess_;
                currentProcess_.reset();
            }
            busy_.store(false);
            if (leftover) {
                ProcessState state = leftover->getState();
                if (state == ProcessState::RUNNING) {
                    leftover->setState(ProcessState::READY);
                }
                leftover->setAssignedCoreId(-1);
            }
        }
    }
}

CPUWorker::ExecutionOutcome CPUWorker::executeOneCycle(const std::shared_ptr<Process>& process,
                                                       uint64_t currentTick) {
    (void)currentTick;
    scheduler_.recordActiveTick();
    const uint64_t activeTick = scheduler_.getCurrentTick();

    if (process->getDelayTicksRemaining() > 0) {
        process->decrementDelayTick();
        process->incrementQuantumTicksUsed();
        return ExecutionOutcome::COMPLETED;
    }

    if (!process->hasNextInstruction()) {
        return ExecutionOutcome::COMPLETED;
    }

    const Instruction instruction = process->peekCurrentInstruction();
    const ExecutionOutcome outcome = executeInstruction(*process, instruction, activeTick);
    if (outcome == ExecutionOutcome::MEMORY_VIOLATION) {
        scheduler_.onProcessMemoryViolation(process, instruction.memoryAddress);
        return ExecutionOutcome::MEMORY_VIOLATION;
    }
    if (outcome == ExecutionOutcome::RETRY_MEMORY) {
        // Do not advance instruction pointer; retry on the next cycle until a valid frame is obtained.
        process->incrementQuantumTicksUsed();
        return ExecutionOutcome::RETRY_MEMORY;
    }

    process->advanceInstruction();
    process->incrementQuantumTicksUsed();

    if (process->getState() != ProcessState::SLEEPING &&
        process->hasNextInstruction() &&
        config_.delaysPerExec > 0) {
        process->setDelayTicksRemaining(config_.delaysPerExec);
    }

    return ExecutionOutcome::COMPLETED;
}

CPUWorker::ExecutionOutcome CPUWorker::executeInstruction(Process& process,
                                                          const Instruction& instruction,
                                                          uint64_t currentTick) {
    auto checkMemResult = [](MemoryAccessResult res, ExecutionOutcome& outFailure) -> bool {
        if (res == MemoryAccessResult::ACCESS_VIOLATION) {
            outFailure = ExecutionOutcome::MEMORY_VIOLATION;
            return false;
        }
        if (res == MemoryAccessResult::OUT_OF_MEMORY) {
            outFailure = ExecutionOutcome::RETRY_MEMORY;
            return false;
        }
        return true;
    };

    // Keep atomic variable-capacity guard for DECLARE/ADD/SUBTRACT only.
    // READ must always bounds-check and read memory first so out-of-bounds reads still fault.
    if ((instruction.type == InstructionType::DECLARE ||
         instruction.type == InstructionType::ADD ||
         instruction.type == InstructionType::SUBTRACT) &&
        !process.canDeclareVariables(instruction)) {
        return ExecutionOutcome::COMPLETED;
    }

    ExecutionOutcome failure = ExecutionOutcome::COMPLETED;
    switch (instruction.type) {
    case InstructionType::DECLARE: {
        MemoryAccessResult symRes = memoryManager_.ensureSymbolTableLoaded(process, currentTick);
        if (!checkMemResult(symRes, failure)) {
            return failure;
        }
        MemoryAccessResult varRes = MemoryAccessResult::SUCCESS;
        process.declareVariable(instruction.varName, instruction.literalValue, currentTick, &varRes);
        if (!checkMemResult(varRes, failure)) {
            return failure;
        }
        return ExecutionOutcome::COMPLETED;
    }

    case InstructionType::ADD:
    case InstructionType::SUBTRACT: {
        MemoryAccessResult symRes = memoryManager_.ensureSymbolTableLoaded(process, currentTick);
        if (!checkMemResult(symRes, failure)) {
            return failure;
        }

        uint16_t lhs = 0;
        if (instruction.isArg1Literal) {
            lhs = instruction.literalValue;
        } else {
            MemoryAccessResult lhsRes = MemoryAccessResult::SUCCESS;
            process.getOrDeclareVariable(instruction.arg1, lhs, currentTick, &lhsRes);
            if (!checkMemResult(lhsRes, failure)) {
                return failure;
            }
        }

        uint16_t rhs = 0;
        if (instruction.isArg2Literal) {
            rhs = instruction.literalValue2;
        } else {
            MemoryAccessResult rhsRes = MemoryAccessResult::SUCCESS;
            process.getOrDeclareVariable(instruction.arg2, rhs, currentTick, &rhsRes);
            if (!checkMemResult(rhsRes, failure)) {
                return failure;
            }
        }

        const int64_t raw = (instruction.type == InstructionType::ADD)
            ? (static_cast<int64_t>(lhs) + static_cast<int64_t>(rhs))
            : (static_cast<int64_t>(lhs) - static_cast<int64_t>(rhs));

        MemoryAccessResult storeRes = MemoryAccessResult::SUCCESS;
        process.setVariable(instruction.varName, Instruction::clampUint16(raw), currentTick, &storeRes);
        if (!checkMemResult(storeRes, failure)) {
            return failure;
        }
        return ExecutionOutcome::COMPLETED;
    }

    case InstructionType::READ: {
        uint16_t value = 0;
        MemoryAccessResult res = memoryManager_.readUint16(
            process, instruction.memoryAddress, value, currentTick);
        if (!checkMemResult(res, failure)) {
            return failure;
        }

        if (!process.canDeclareVariables(instruction)) {
            return ExecutionOutcome::COMPLETED;
        }

        MemoryAccessResult symRes = memoryManager_.ensureSymbolTableLoaded(process, currentTick);
        if (!checkMemResult(symRes, failure)) {
            return failure;
        }

        MemoryAccessResult storeRes = MemoryAccessResult::SUCCESS;
        process.setVariable(instruction.varName, value, currentTick, &storeRes);
        if (!checkMemResult(storeRes, failure)) {
            return failure;
        }
        return ExecutionOutcome::COMPLETED;
    }

    case InstructionType::WRITE: {
        if (!process.isValidMemoryAddress(instruction.memoryAddress, Process::VARIABLE_SIZE_BYTES)) {
            return ExecutionOutcome::MEMORY_VIOLATION;
        }

        uint16_t value = 0;
        if (instruction.isArg1Literal) {
            value = instruction.literalValue;
        } else {
            MemoryAccessResult symRes = memoryManager_.ensureSymbolTableLoaded(process, currentTick);
            if (!checkMemResult(symRes, failure)) {
                return failure;
            }
            // Read undeclared variables as 0 without consuming a symbol table slot.
            MemoryAccessResult varRes = MemoryAccessResult::SUCCESS;
            process.getVariable(instruction.arg1, value, currentTick, &varRes);
            if (!checkMemResult(varRes, failure)) {
                return failure;
            }
        }

        MemoryAccessResult res = memoryManager_.writeUint16(
            process, instruction.memoryAddress, value, currentTick);
        if (!checkMemResult(res, failure)) {
            return failure;
        }
        return ExecutionOutcome::COMPLETED;
    }

    case InstructionType::PRINT: {
        std::string output;
        if (instruction.printParts.empty()) {
            if (!instruction.message.empty() || !instruction.arg1.empty()) {
                output = instruction.message;
                if (!instruction.arg1.empty()) {
                    if (instruction.isArg1Literal) {
                        output += std::to_string(instruction.literalValue);
                    } else {
                        MemoryAccessResult symRes =
                            memoryManager_.ensureSymbolTableLoaded(process, currentTick);
                        if (!checkMemResult(symRes, failure)) {
                            return failure;
                        }
                        uint16_t value = 0;
                        MemoryAccessResult varRes = MemoryAccessResult::SUCCESS;
                        process.getVariable(instruction.arg1, value, currentTick, &varRes);
                        if (!checkMemResult(varRes, failure)) {
                            return failure;
                        }
                        output += std::to_string(value);
                    }
                }
            } else {
                output = "Hello world from " + process.getName() + "!";
            }
        } else {
            bool needsSymbolTable = false;
            for (const auto& part : instruction.printParts) {
                if (part.isVariable) {
                    needsSymbolTable = true;
                    break;
                }
            }
            if (needsSymbolTable) {
                MemoryAccessResult symRes =
                    memoryManager_.ensureSymbolTableLoaded(process, currentTick);
                if (!checkMemResult(symRes, failure)) {
                    return failure;
                }
            }
            for (const auto& part : instruction.printParts) {
                if (part.isVariable) {
                    uint16_t value = 0;
                    MemoryAccessResult varRes = MemoryAccessResult::SUCCESS;
                    process.getVariable(part.text, value, currentTick, &varRes);
                    if (!checkMemResult(varRes, failure)) {
                        return failure;
                    }
                    output += std::to_string(value);
                } else {
                    output += part.text;
                }
            }
        }
        process.appendLog(formatCurrentTimestamp("%m/%d/%Y, %I:%M:%S %p"), coreId_, output);
        return ExecutionOutcome::COMPLETED;
    }

    case InstructionType::SLEEP: {
        if (instruction.literalValue > 0) {
            process.setSleepTicksRemaining(instruction.literalValue);
            process.setState(ProcessState::SLEEPING);
        }
        return ExecutionOutcome::COMPLETED;
    }

    case InstructionType::FOR:
        return ExecutionOutcome::COMPLETED;
    }

    return ExecutionOutcome::COMPLETED;
}

Scheduler::Scheduler(MemoryManager& memoryManager)
    : memoryManager_(memoryManager) {
}

Scheduler::~Scheduler() {
    shutdown();
}

void Scheduler::initialize(const Config& config) {
    if (initialized_.load()) {
        shutdown();
    }

    config_ = config;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        readyQueue_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(registryMutex_);
        processRegistry_.clear();
    }

    nextPid_.store(1);
    {
        std::lock_guard<std::mutex> lock(tickStatsMutex_);
        idleCpuTicks_ = 0;
        activeCpuTicks_ = 0;
        totalCpuTicks_ = 0;
    }
    globalCycles_.store(0);
    batchProcessCounter_.store(1);

    workers_.clear();
    workers_.reserve(config_.numCpu);
    for (uint32_t i = 0; i < config_.numCpu; ++i) {
        workers_.push_back(std::make_unique<CPUWorker>(
            static_cast<int>(i), *this, memoryManager_, config_));
    }

    initialized_.store(true);
    for (auto& worker : workers_) {
        if (worker) {
            worker->start();
        }
    }
}

void Scheduler::shutdown() {
    stopBatchProcessGeneration();
    initialized_.store(false);

    for (auto& worker : workers_) {
        if (worker) {
            worker->stop();
        }
    }
    queueCv_.notify_all();
    batchCv_.notify_all();

    for (auto& worker : workers_) {
        if (worker) {
            worker->join();
        }
    }
    workers_.clear();

    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        readyQueue_.clear();
    }
}

void Scheduler::startBatchProcessGeneration() {
    if (!initialized_.load()) {
        return;
    }
    if (batchRunning_.exchange(true)) {
        return;
    }
    if (batchThread_.joinable()) {
        batchThread_.join();
    }
    batchThread_ = std::thread(&Scheduler::batchGeneratorLoop, this);
}

void Scheduler::stopBatchProcessGeneration() {
    batchRunning_.store(false);
    batchCv_.notify_all();
    if (batchThread_.joinable()) {
        batchThread_.join();
    }
}

bool Scheduler::isBatchGenerationRunning() const {
    return batchRunning_.load();
}

std::shared_ptr<Process> Scheduler::registerAndEnqueueProcess(const std::string& name,
                                                              size_t memorySizeBytes,
                                                              std::vector<Instruction> instructions,
                                                              std::string& errorMessage) {
    if (!initialized_.load()) {
        errorMessage = "Scheduler is not initialized.";
        return nullptr;
    }
    if (name.empty()) {
        errorMessage = "Process name cannot be empty.";
        return nullptr;
    }
    if (!Config::isValidMemorySize(memorySizeBytes, Config::MIN_CONFIG_MEMORY_BYTES)) {
        errorMessage = "invalid memory allocation";
        return nullptr;
    }

    std::shared_ptr<Process> process;
    {
        std::lock_guard<std::mutex> lock(registryMutex_);
        if (processRegistry_.find(name) != processRegistry_.end()) {
            errorMessage = "Process '" + name + "' already exists.";
            return nullptr;
        }

        const int pid = nextPid_.fetch_add(1);
        process = std::make_shared<Process>(
            pid, name, memorySizeBytes, config_.memPerFrame, std::move(instructions), &memoryManager_);
        processRegistry_.emplace(name, process);
    }

    memoryManager_.registerProcess(process);
    // Requests larger than physical RAM remain in memory admission.
    if (memorySizeBytes > config_.maxOverallMem) {
        process->setState(ProcessState::WAITING_FOR_MEMORY);
    }

    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        readyQueue_.push_back(process);
    }
    queueCv_.notify_one();
    errorMessage.clear();
    return process;
}

std::shared_ptr<Process> Scheduler::createProcess(const std::string& name,
                                                  size_t memorySizeBytes,
                                                  std::string& errorMessage) {
    const size_t instructionCount = instructionGenerator_.rollInstructionCount(config_);
    std::vector<Instruction> instructions =
        instructionGenerator_.generateRandomInstructions(instructionCount, memorySizeBytes);
    return registerAndEnqueueProcess(name, memorySizeBytes, std::move(instructions), errorMessage);
}

std::shared_ptr<Process> Scheduler::createCustomProcess(const std::string& name,
                                                        size_t memorySizeBytes,
                                                        const std::vector<Instruction>& instructions,
                                                        std::string& errorMessage) {
    if (instructions.size() < Instruction::MIN_CUSTOM_INSTRUCTIONS ||
        instructions.size() > Instruction::MAX_CUSTOM_INSTRUCTIONS) {
        errorMessage = "invalid command";
        return nullptr;
    }
    return registerAndEnqueueProcess(name, memorySizeBytes, instructions, errorMessage);
}

std::shared_ptr<Process> Scheduler::getProcess(const std::string& name) const {
    std::lock_guard<std::mutex> lock(registryMutex_);
    auto it = processRegistry_.find(name);
    if (it == processRegistry_.end()) {
        return nullptr;
    }
    return it->second;
}

std::vector<std::shared_ptr<Process>> Scheduler::getAllProcesses() const {
    std::lock_guard<std::mutex> lock(registryMutex_);
    std::vector<std::shared_ptr<Process>> result;
    result.reserve(processRegistry_.size());
    for (const auto& pair : processRegistry_) {
        result.push_back(pair.second);
    }
    std::sort(result.begin(), result.end(),
              [](const std::shared_ptr<Process>& a, const std::shared_ptr<Process>& b) {
                  return a->getPid() < b->getPid();
              });
    return result;
}

std::vector<std::shared_ptr<Process>> Scheduler::getRunningProcesses() const {
    const std::vector<std::shared_ptr<Process>> all = getAllProcesses();
    std::vector<std::shared_ptr<Process>> running;
    for (const auto& proc : all) {
        if (!proc) {
            continue;
        }
        const ProcessState state = proc->getState();
        if (state == ProcessState::READY ||
            state == ProcessState::RUNNING ||
            state == ProcessState::SLEEPING || state == ProcessState::WAITING_FOR_MEMORY) {
            running.push_back(proc);
        }
    }
    return running;
}

std::vector<std::shared_ptr<Process>> Scheduler::getFinishedProcesses() const {
    const std::vector<std::shared_ptr<Process>> all = getAllProcesses();
    std::vector<std::shared_ptr<Process>> finished;
    for (const auto& proc : all) {
        if (!proc) {
            continue;
        }
        if (proc->getState() == ProcessState::FINISHED) {
            finished.push_back(proc);
        }
    }
    return finished;
}

std::shared_ptr<Process> Scheduler::popNextReadyProcess() {
    std::lock_guard<std::mutex> lock(queueMutex_);
    for (auto it = readyQueue_.begin(); it != readyQueue_.end();) {
        const std::shared_ptr<Process> proc = *it;
        if (!proc) {
            it = readyQueue_.erase(it);
            continue;
        }
        const ProcessState state = proc->getState();
        if (state == ProcessState::FINISHED || state == ProcessState::MEMORY_VIOLATION) {
            it = readyQueue_.erase(it);
            continue;
        }
        if (state == ProcessState::SLEEPING && proc->getSleepTicksRemaining() > 0) {
            ++it;
            continue;
        }
        readyQueue_.erase(it);
        return proc;
    }
    return nullptr;
}

void Scheduler::waitForWorkOrCycle(uint32_t timeoutMs) {
    std::unique_lock<std::mutex> lock(queueMutex_);
    queueCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() {
        if (!initialized_.load()) {
            return true;
        }
        for (const auto& proc : readyQueue_) {
            if (!proc) {
                continue;
            }
            const ProcessState state = proc->getState();
            if (state == ProcessState::READY || state == ProcessState::WAITING_FOR_MEMORY ||
                (state == ProcessState::SLEEPING && proc->getSleepTicksRemaining() == 0)) {
                return true;
            }
        }
        return false;
    });
}

void Scheduler::requeueProcess(const std::shared_ptr<Process>& process) {
    if (!process) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        readyQueue_.push_back(process);
    }
    queueCv_.notify_one();
}

void Scheduler::onProcessCompleted(const std::shared_ptr<Process>& process) {
    if (process) {
        process->setState(ProcessState::FINISHED);
        process->setAssignedCoreId(-1);
        memoryManager_.releaseProcess(process->getPid());
    }
}

void Scheduler::onProcessMemoryViolation(const std::shared_ptr<Process>& process,
                                         uint64_t faultingAddress) {
    if (process) {
        process->markMemoryViolation(faultingAddress, formatCurrentTimestamp("%H:%M:%S"));
        process->setAssignedCoreId(-1);
        memoryManager_.releaseProcess(process->getPid());
    }
}

void Scheduler::recordIdleTick() {
    uint64_t newTotal = 0;
    {
        std::lock_guard<std::mutex> lock(tickStatsMutex_);
        ++idleCpuTicks_;
        totalCpuTicks_ = idleCpuTicks_ + activeCpuTicks_;
        newTotal = totalCpuTicks_;
    }
    onTickAdvanced(newTotal);
}

void Scheduler::recordActiveTick() {
    uint64_t newTotal = 0;
    {
        std::lock_guard<std::mutex> lock(tickStatsMutex_);
        ++activeCpuTicks_;
        totalCpuTicks_ = idleCpuTicks_ + activeCpuTicks_;
        newTotal = totalCpuTicks_;
    }
    onTickAdvanced(newTotal);
}

void Scheduler::onTickAdvanced(uint64_t newTotalTicks) {
    if (config_.numCpu > 0 && (newTotalTicks % config_.numCpu) == 0) {
        globalCycles_.fetch_add(1);
        wakeSleepingProcesses();
        batchCv_.notify_all();
    }
}

void Scheduler::wakeSleepingProcesses() {
    bool wokeAny = false;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        for (const auto& proc : readyQueue_) {
            if (proc && proc->getState() == ProcessState::SLEEPING) {
                proc->decrementSleepTick();
                if (proc->getSleepTicksRemaining() == 0) {
                    proc->setState(ProcessState::READY);
                    wokeAny = true;
                }
            }
        }
    }
    if (wokeAny) {
        queueCv_.notify_all();
    }
}

uint64_t Scheduler::getCurrentTick() const {
    std::lock_guard<std::mutex> lock(tickStatsMutex_);
    return totalCpuTicks_;
}

CpuTickStats Scheduler::getCpuStats() const {
    CpuTickStats stats;
    {
        std::lock_guard<std::mutex> lock(tickStatsMutex_);
        stats.idleCpuTicks = idleCpuTicks_;
        stats.activeCpuTicks = activeCpuTicks_;
        stats.totalCpuTicks = idleCpuTicks_ + activeCpuTicks_;
    }
    stats.totalCores = static_cast<int>(workers_.size());
    int active = 0;
    for (const auto& worker : workers_) {
        if (worker && worker->isBusy()) {
            ++active;
        }
    }
    stats.activeCores = active;
    return stats;
}

const Config& Scheduler::getConfig() const {
    return config_;
}

std::string Scheduler::formatProcessSmi() const {
    const CpuTickStats cpu = getCpuStats();
    const MemoryStats mem = memoryManager_.getStats();
    const std::vector<std::shared_ptr<Process>> running = getRunningProcesses();

    const uint64_t cpuUtil = cpu.totalCores > 0
        ? (static_cast<uint64_t>(cpu.activeCores) * 100ULL) / static_cast<uint64_t>(cpu.totalCores)
        : 0;
    const uint64_t memUtil = mem.totalMemoryBytes > 0
        ? (static_cast<uint64_t>(mem.usedMemoryBytes) * 100ULL) / static_cast<uint64_t>(mem.totalMemoryBytes)
        : 0;

    std::ostringstream oss;
    oss << "--------------------------------------------\n"
        << "| PROCESS-SMI V01.00 Driver Version: 01.00 |\n"
        << "--------------------------------------------\n"
        << "CPU-Util: " << cpuUtil << "%\n"
        << "Memory Usage: " << mem.usedMemoryBytes << "B / " << mem.totalMemoryBytes << "B\n"
        << "Memory Util: " << memUtil << "%\n\n"
        << "============================================\n"
        << "Running processes and memory usage:\n"
        << "--------------------------------------------\n";

    bool printedAny = false;
    for (const auto& proc : running) {
        const size_t residentBytes = memoryManager_.getProcessResidentMemoryBytes(proc->getPid());
        if (proc->getState() == ProcessState::WAITING_FOR_MEMORY) {
            oss << proc->getName() << " " << residentBytes << "B (waiting for memory)\n";
            printedAny = true;
        } else if (residentBytes > 0) {
            oss << proc->getName() << " " << residentBytes << "B\n";
            printedAny = true;
        }
    }
    if (!printedAny) {
        oss << "No running processes.\n";
    }

    oss << "--------------------------------------------\n";
    return oss.str();
}

std::string Scheduler::formatProcessScreenSmi(const Process& process) const {
    std::ostringstream oss;
    oss << "Process name: " << process.getName() << '\n'
        << "ID: " << process.getPid() << '\n'
        << "Logs:\n";

    const std::vector<ProcessLogEntry> logs = process.getLogs();
    for (const auto& entry : logs) {
        oss << "(" << entry.timestamp << ") Core:" << entry.coreId
            << " \"" << entry.message << "\"\n";
    }

    oss << '\n';
    const ProcessState state = process.getState();
    const MemoryViolationInfo violation = process.getMemoryViolationInfo();
    if (state == ProcessState::MEMORY_VIOLATION || violation.occurred) {
        oss << "Process " << process.getName()
            << " shut down due to memory access violation error that occurred at "
            << violation.timestamp << ". "
            << formatHexAddress(violation.faultingAddress) << " invalid.\n";
    } else if (state == ProcessState::FINISHED || process.isFinished()) {
        oss << "Finished!\n";
    } else {
        oss << "Current instruction line: " << process.getCurrentInstructionIndex() << '\n'
            << "Lines of code: " << process.getTotalInstructions() << '\n';
    }
    return oss.str();
}

std::string Scheduler::formatVmstat() const {
    const MemoryStats mem = memoryManager_.getStats();
    const CpuTickStats cpu = getCpuStats();

    std::ostringstream oss;
    oss << std::setw(12) << mem.totalMemoryBytes << " B total memory\n"
        << std::setw(12) << mem.usedMemoryBytes << " B used memory\n"
        << std::setw(12) << mem.freeMemoryBytes << " B free memory\n"
        << std::setw(12) << cpu.idleCpuTicks << " idle cpu ticks\n"
        << std::setw(12) << cpu.activeCpuTicks << " active cpu ticks\n"
        << std::setw(12) << cpu.totalCpuTicks << " total cpu ticks\n"
        << std::setw(12) << mem.numPagedIn << " num paged in\n"
        << std::setw(12) << mem.numPagedOut << " num paged out\n";
    return oss.str();
}

std::string Scheduler::formatScreenLs() const {
    const CpuTickStats cpu = getCpuStats();
    const std::vector<std::shared_ptr<Process>> running = getRunningProcesses();
    const std::vector<std::shared_ptr<Process>> finished = getFinishedProcesses();

    const int availableCores = std::max(0, cpu.totalCores - cpu.activeCores);
    const uint64_t cpuUtil = cpu.totalCores > 0
        ? (static_cast<uint64_t>(cpu.activeCores) * 100ULL) / static_cast<uint64_t>(cpu.totalCores)
        : 0;

    std::ostringstream oss;
    oss << "CPU utilization: " << cpuUtil << "%\n"
        << "Cores used: " << cpu.activeCores << '\n'
        << "Cores available: " << availableCores << "\n\n"
        << "--------------------------------------\n"
        << "Running processes:\n";

    if (running.empty()) {
        oss << "None\n";
    } else {
        for (const auto& proc : running) {
            const int coreId = proc->getAssignedCoreId();
            oss << std::left << std::setw(14) << proc->getName()
                << " (" << proc->getCreationTimestamp() << ")   ";
            if (coreId >= 0) {
                oss << "Core: " << coreId;
            } else {
                oss << "Core: N/A";
            }
            oss << "   " << proc->getCurrentInstructionIndex()
                << " / " << proc->getTotalInstructions() << '\n';
        }
    }

    oss << "\nFinished processes:\n";
    if (finished.empty()) {
        oss << "None\n";
    } else {
        for (const auto& proc : finished) {
            oss << std::left << std::setw(14) << proc->getName()
                << " (" << proc->getCreationTimestamp() << ")   Finished   "
                << proc->getTotalInstructions() << " / " << proc->getTotalInstructions() << '\n';
        }
    }

    oss << "--------------------------------------\n";
    return oss.str();
}

bool Scheduler::writeReportUtil(const std::string& outputFilePath) const {
    std::ofstream out(outputFilePath, std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out << formatScreenLs();
    return static_cast<bool>(out);
}

void Scheduler::batchGeneratorLoop() {
    uint64_t lastGeneratedCycle = globalCycles_.load();

    while (batchRunning_.load()) {
        {
            std::unique_lock<std::mutex> lock(batchMutex_);
            batchCv_.wait_for(lock, std::chrono::milliseconds(50), [this, lastGeneratedCycle]() {
                if (!batchRunning_.load()) {
                    return true;
                }
                const uint64_t currentCycle = globalCycles_.load();
                return currentCycle >= lastGeneratedCycle &&
                       (currentCycle - lastGeneratedCycle) >= config_.batchProcessFreq;
            });
        }

        if (!batchRunning_.load()) {
            break;
        }

        while (batchRunning_.load()) {
            const uint64_t currentCycle = globalCycles_.load();
            if (currentCycle < lastGeneratedCycle ||
                (currentCycle - lastGeneratedCycle) < config_.batchProcessFreq) {
                break;
            }
            lastGeneratedCycle += config_.batchProcessFreq;

            std::string name;
            do {
                const uint64_t idx = batchProcessCounter_.fetch_add(1);
                name = formatBatchProcessName(idx);
            } while (getProcess(name) != nullptr);

            const size_t memSize = instructionGenerator_.rollProcessMemorySize(config_);
            std::string err;
            createProcess(name, memSize, err);
        }
    }
}
