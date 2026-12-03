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

    // TODO: Spawn worker thread running workerLoop().
    void start();

    // TODO: Signal worker thread to stop at the next cycle boundary.
    void stop();

    // TODO: Join worker thread cleanly on shutdown.
    void join();

    bool isBusy() const;
    int getCoreId() const;
    std::shared_ptr<Process> getCurrentProcess() const;

private:
    int coreId_ = 0;
    Scheduler& scheduler_;
    MemoryManager& memoryManager_;
    const Config& config_;

    std::atomic<bool> running_{false};
    std::atomic<bool> busy_{false};
    std::thread workerThread_;
    std::shared_ptr<Process> currentProcess_;
    mutable std::mutex processMutex_;

    // TODO: Main per-core execution loop:
    // - Fetch ready process from scheduler_ (or recordIdleTick() if queue is empty)
    // - Execute instruction cycle(s) respecting FCFS (run to completion/sleep) vs RR (quantumCycles)
    // - Handle preemption, sleep, completion (scheduler_.onProcessCompleted), and memory violations
    void workerLoop();

    // TODO: Execute a single CPU tick on `process`:
    // - Record active tick via scheduler_.recordActiveTick()
    // - Handle busy-wait delays-per-exec (process remains on CPU while delayTicksRemaining > 0)
    // - Otherwise execute current instruction and update quantum counter
    bool executeOneCycle(const std::shared_ptr<Process>& process, uint64_t currentTick);

    // TODO: Execute one instruction with demand paging integration:
    // - Ensure symbol table segment is resident via memoryManager_.ensureSymbolTableLoaded before DECLARE/var ops
    // - For READ/WRITE: retry demand paging on page fault until valid frame is found;
    //   on ACCESS_VIOLATION, invoke scheduler_.onProcessMemoryViolation(...) and return false
    // - Handle PRINT, DECLARE, ADD, SUBTRACT, SLEEP, FOR, READ, WRITE
    bool executeInstruction(Process& process, const Instruction& instruction, uint64_t currentTick);
};

class Scheduler {
public:
    explicit Scheduler(MemoryManager& memoryManager);
    ~Scheduler();

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    // Lifecycle
    // TODO: Store config, spawn config.numCpu CPUWorker threads, and start scheduler loop.
    void initialize(const Config& config);

    // TODO: Stop batch generation, stop/join all CPUWorker threads, and clean up.
    void shutdown();

    // TODO: Start/stop "scheduler-start" / "scheduler-stop" batch process generation thread
    // using config.batchProcessFreq, rolled instruction counts, and rolled memory sizes.
    void startBatchProcessGeneration();
    void stopBatchProcessGeneration();
    bool isBatchGenerationRunning() const;

    // Process creation & lookup
    // TODO: Create process with randomized MO1+MO2 instructions via InstructionGenerator,
    // register with memoryManager_, and enqueue into readyQueue_.
    std::shared_ptr<Process> createProcess(const std::string& name,
                                           size_t memorySizeBytes,
                                           std::string& errorMessage);

    // TODO: Create process with user-supplied 1..50 instructions from "screen -c".
    std::shared_ptr<Process> createCustomProcess(const std::string& name,
                                                 size_t memorySizeBytes,
                                                 const std::vector<Instruction>& instructions,
                                                 std::string& errorMessage);

    std::shared_ptr<Process> getProcess(const std::string& name) const;
    std::vector<std::shared_ptr<Process>> getAllProcesses() const;
    std::vector<std::shared_ptr<Process>> getRunningProcesses() const;
    std::vector<std::shared_ptr<Process>> getFinishedProcesses() const;

    // CPUWorker coordination
    // TODO: Pop next ready process (respecting sleeping processes whose sleep ticks expired).
    std::shared_ptr<Process> popNextReadyProcess();
    void requeueProcess(const std::shared_ptr<Process>& process);
    void onProcessCompleted(const std::shared_ptr<Process>& process);
    void onProcessMemoryViolation(const std::shared_ptr<Process>& process, uint32_t faultingAddress);

    void recordIdleTick();
    void recordActiveTick();
    uint64_t getCurrentTick() const;

    CpuTickStats getCpuStats() const;
    const Config& getConfig() const;

    // System monitors & reporting (process-smi, vmstat, screen -ls, report-util)
    // TODO: Format main-menu "process-smi" (CPU-Util, Memory Usage, Memory Util, running processes).
    std::string formatProcessSmi() const;

    // TODO: Format attached process screen "process-smi" (name, ID, logs, progress, or Finished!).
    std::string formatProcessScreenSmi(const Process& process) const;

    // TODO: Format "vmstat" (total/used/free memory in bytes, idle/active/total ticks, paged in/out).
    std::string formatVmstat() const;

    // TODO: Format "screen -ls" (CPU utilization, cores used/available, running & finished processes).
    std::string formatScreenLs() const;

    // TODO: Write "report-util" snapshot (screen -ls summary) to outputFilePath ("csopesy-log.txt").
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

    std::atomic<uint64_t> idleCpuTicks_{0};
    std::atomic<uint64_t> activeCpuTicks_{0};
    std::atomic<uint64_t> totalCpuTicks_{0};

    mutable std::mutex queueMutex_;
    mutable std::mutex registryMutex_;
    std::condition_variable queueCv_;

    // TODO: Periodically generate processes every config_.batchProcessFreq CPU cycles while batchRunning_ is true.
    void batchGeneratorLoop();
};
