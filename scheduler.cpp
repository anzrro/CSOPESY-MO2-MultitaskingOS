#include "scheduler.h"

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
    // TODO: Set running_ = true and launch workerThread_(&CPUWorker::workerLoop, this).
}

void CPUWorker::stop() {
    running_.store(false);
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

void CPUWorker::workerLoop() {
    // TODO: Implement FCFS and Round-Robin CPU scheduling loop with idle/active tick tracking.
}

bool CPUWorker::executeOneCycle(const std::shared_ptr<Process>& process, uint64_t currentTick) {
    // TODO: Implement busy-waiting delays-per-exec and dispatch executeInstruction().
    (void)process;
    (void)currentTick;
    return false;
}

bool CPUWorker::executeInstruction(Process& process,
                                   const Instruction& instruction,
                                   uint64_t currentTick) {
    // TODO: Implement PRINT, DECLARE, ADD, SUBTRACT, SLEEP, FOR, READ, WRITE with demand paging & violation checks.
    (void)process;
    (void)instruction;
    (void)currentTick;
    return true;
}

Scheduler::Scheduler(MemoryManager& memoryManager)
    : memoryManager_(memoryManager) {
}

Scheduler::~Scheduler() {
    shutdown();
}

void Scheduler::initialize(const Config& config) {
    // TODO: Store config_, create config_.numCpu CPUWorker instances, and start them.
    config_ = config;
    initialized_.store(true);
}

void Scheduler::shutdown() {
    // TODO: Stop batch generation, wake/stop/join workers_, and clear state.
    stopBatchProcessGeneration();
    for (auto& worker : workers_) {
        if (worker) {
            worker->stop();
        }
    }
    queueCv_.notify_all();
    for (auto& worker : workers_) {
        if (worker) {
            worker->join();
        }
    }
    workers_.clear();
    initialized_.store(false);
}

void Scheduler::startBatchProcessGeneration() {
    // TODO: Start batchThread_ running batchGeneratorLoop() if not already running.
    batchRunning_.store(true);
}

void Scheduler::stopBatchProcessGeneration() {
    // TODO: Signal batchRunning_ = false and join batchThread_ if joinable.
    batchRunning_.store(false);
    if (batchThread_.joinable()) {
        batchThread_.join();
    }
}

bool Scheduler::isBatchGenerationRunning() const {
    return batchRunning_.load();
}

std::shared_ptr<Process> Scheduler::createProcess(const std::string& name,
                                                  size_t memorySizeBytes,
                                                  std::string& errorMessage) {
    // TODO: Check duplicate process name, generate instructions via instructionGenerator_,
    // construct Process, register with memoryManager_, and push to readyQueue_.
    (void)name;
    (void)memorySizeBytes;
    errorMessage = "Scheduler::createProcess not yet implemented.";
    return nullptr;
}

std::shared_ptr<Process> Scheduler::createCustomProcess(const std::string& name,
                                                        size_t memorySizeBytes,
                                                        const std::vector<Instruction>& instructions,
                                                        std::string& errorMessage) {
    // TODO: Check duplicate process name, construct Process with custom instructions,
    // register with memoryManager_, and push to readyQueue_.
    (void)name;
    (void)memorySizeBytes;
    (void)instructions;
    errorMessage = "Scheduler::createCustomProcess not yet implemented.";
    return nullptr;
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
    return result;
}

std::vector<std::shared_ptr<Process>> Scheduler::getRunningProcesses() const {
    // TODO: Filter processRegistry_ for active/ready/running/sleeping processes.
    return {};
}

std::vector<std::shared_ptr<Process>> Scheduler::getFinishedProcesses() const {
    // TODO: Filter processRegistry_ for FINISHED processes.
    return {};
}

std::shared_ptr<Process> Scheduler::popNextReadyProcess() {
    // TODO: Pop next process eligible to run from readyQueue_.
    std::lock_guard<std::mutex> lock(queueMutex_);
    if (readyQueue_.empty()) {
        return nullptr;
    }
    auto proc = readyQueue_.front();
    readyQueue_.pop_front();
    return proc;
}

void Scheduler::requeueProcess(const std::shared_ptr<Process>& process) {
    // TODO: Push preempted/sleeping process back to readyQueue_ and notify workers.
    std::lock_guard<std::mutex> lock(queueMutex_);
    if (process) {
        readyQueue_.push_back(process);
        queueCv_.notify_one();
    }
}

void Scheduler::onProcessCompleted(const std::shared_ptr<Process>& process) {
    // TODO: Mark process FINISHED and call memoryManager_.releaseProcess(process->getPid()).
    if (process) {
        process->setState(ProcessState::FINISHED);
        memoryManager_.releaseProcess(process->getPid());
    }
}

void Scheduler::onProcessMemoryViolation(const std::shared_ptr<Process>& process,
                                         uint32_t faultingAddress) {
    // TODO: Capture timestamp <HH:MM:SS>, mark process MEMORY_VIOLATION, and release its memory.
    if (process) {
        process->markMemoryViolation(faultingAddress, "00:00:00");
        memoryManager_.releaseProcess(process->getPid());
    }
}

void Scheduler::recordIdleTick() {
    idleCpuTicks_.fetch_add(1);
    totalCpuTicks_.fetch_add(1);
}

void Scheduler::recordActiveTick() {
    activeCpuTicks_.fetch_add(1);
    totalCpuTicks_.fetch_add(1);
}

uint64_t Scheduler::getCurrentTick() const {
    return totalCpuTicks_.load();
}

CpuTickStats Scheduler::getCpuStats() const {
    // TODO: Populate activeCores by querying workers_[i]->isBusy().
    CpuTickStats stats;
    stats.idleCpuTicks = idleCpuTicks_.load();
    stats.activeCpuTicks = activeCpuTicks_.load();
    stats.totalCpuTicks = totalCpuTicks_.load();
    stats.totalCores = static_cast<int>(workers_.size());
    return stats;
}

const Config& Scheduler::getConfig() const {
    return config_;
}

std::string Scheduler::formatProcessSmi() const {
    // TODO: Query getCpuStats(), getRunningProcesses(), and memoryManager_.getStats()
    // to render PROCESS-SMI summary.
    return "";
}

std::string Scheduler::formatProcessScreenSmi(const Process& process) const {
    // TODO: Render process name, ID, logs, and instruction progress (or Finished!).
    (void)process;
    return "";
}

std::string Scheduler::formatVmstat() const {
    // TODO: Render total/used/free memory in bytes, idle/active/total CPU ticks,
    // and num paged in / num paged out from memoryManager_.getStats().
    return "";
}

std::string Scheduler::formatScreenLs() const {
    // TODO: Render CPU utilization, cores used/available, running processes, and finished processes.
    return "";
}

bool Scheduler::writeReportUtil(const std::string& outputFilePath) const {
    // TODO: Write formatScreenLs() to outputFilePath.
    (void)outputFilePath;
    return false;
}

void Scheduler::batchGeneratorLoop() {
    // TODO: Every config_.batchProcessFreq CPU cycles, roll memory size & instruction count
    // and call createProcess(...).
}
