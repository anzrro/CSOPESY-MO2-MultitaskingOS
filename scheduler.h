#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "memory.h"
#include "process.h"

class Scheduler;

struct CpuTickStats {
    uint64_t idleCpuTicks = 0;
    uint64_t activeCpuTicks = 0;
    uint64_t totalCpuTicks = 0;
    int activeCores = 0;
    int totalCores = 0;
};

class CPUWorker {
public:
    CPUWorker(int coreId,
              Scheduler& scheduler,
              MemoryManager& memoryManager,
              const Config& config);
    ~CPUWorker();

    CPUWorker(const CPUWorker&) = delete;
    CPUWorker& operator=(const CPUWorker&) = delete;

    void start();
    void stop();
    void join();

    bool isBusy() const;
    int getCoreId() const;
    std::shared_ptr<Process> getCurrentProcess() const;

private:
    enum class ExecutionOutcome {
        COMPLETED,
        MEMORY_VIOLATION,
        RETRY_MEMORY
    };

    int coreId_ = 0;
    Scheduler& scheduler_;
    MemoryManager& memoryManager_;
    const Config& config_;

    std::atomic<bool> running_{false};
    std::atomic<bool> busy_{false};
    std::thread workerThread_;
    std::shared_ptr<Process> currentProcess_;
    mutable std::mutex processMutex_;
    std::mutex stopMutex_;
    std::condition_variable stopCv_;

    void workerLoop();
    ExecutionOutcome executeOneCycle(const std::shared_ptr<Process>& process, uint64_t currentTick);
    ExecutionOutcome executeInstruction(Process& process, const Instruction& instruction, uint64_t currentTick);
    void sleepForCycle();
};

class Scheduler {
public:
    explicit Scheduler(MemoryManager& memoryManager);
    ~Scheduler();

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    // Lifecycle
    void initialize(const Config& config);
    void shutdown();

    void startBatchProcessGeneration();
    void stopBatchProcessGeneration();
    bool isBatchGenerationRunning() const;

    // Process creation & lookup
    std::shared_ptr<Process> createProcess(const std::string& name,
                                           size_t memorySizeBytes,
                                           std::string& errorMessage);

    std::shared_ptr<Process> createCustomProcess(const std::string& name,
                                                 size_t memorySizeBytes,
                                                 const std::vector<Instruction>& instructions,
                                                 std::string& errorMessage);

    std::shared_ptr<Process> getProcess(const std::string& name) const;
    std::vector<std::shared_ptr<Process>> getAllProcesses() const;
    std::vector<std::shared_ptr<Process>> getRunningProcesses() const;
    std::vector<std::shared_ptr<Process>> getFinishedProcesses() const;

    // CPUWorker coordination
    std::shared_ptr<Process> popNextReadyProcess();
    void waitForWorkOrCycle(uint32_t timeoutMs);
    void requeueProcess(const std::shared_ptr<Process>& process);
    void onProcessCompleted(const std::shared_ptr<Process>& process);
    void onProcessMemoryViolation(const std::shared_ptr<Process>& process, uint64_t faultingAddress);

    void recordIdleTick();
    void recordActiveTick();
    uint64_t getCurrentTick() const;

    CpuTickStats getCpuStats() const;
    const Config& getConfig() const;

    // System monitors & reporting (process-smi, vmstat, screen -ls, report-util)
    std::string formatProcessSmi() const;
    std::string formatProcessScreenSmi(const Process& process) const;
    std::string formatVmstat() const;
    std::string formatScreenLs() const;
    bool writeReportUtil(const std::string& outputFilePath = "csopesy-log.txt") const;

private:
    Config config_;
    MemoryManager& memoryManager_;
    InstructionGenerator instructionGenerator_;

    std::vector<std::unique_ptr<CPUWorker>> workers_;
    std::deque<std::shared_ptr<Process>> readyQueue_;
    std::unordered_map<std::string, std::shared_ptr<Process>> processRegistry_;

    std::atomic<int> nextPid_{1};
    std::atomic<bool> initialized_{false};
    std::atomic<bool> batchRunning_{false};
    std::thread batchThread_;

    uint64_t idleCpuTicks_ = 0;
    uint64_t activeCpuTicks_ = 0;
    uint64_t totalCpuTicks_ = 0;
    std::atomic<uint64_t> globalCycles_{0};
    std::atomic<uint64_t> batchProcessCounter_{1};

    mutable std::mutex queueMutex_;
    mutable std::mutex registryMutex_;
    mutable std::mutex batchMutex_;
    mutable std::mutex tickStatsMutex_;
    std::condition_variable queueCv_;
    std::condition_variable batchCv_;

    void batchGeneratorLoop();
    void onTickAdvanced(uint64_t newTotalTicks);
    void wakeSleepingProcesses();
    std::shared_ptr<Process> registerAndEnqueueProcess(const std::string& name,
                                                       size_t memorySizeBytes,
                                                       std::vector<Instruction> instructions,
                                                       std::string& errorMessage);
};
