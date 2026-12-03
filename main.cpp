#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

#include "memory.h"
#include "process.h"
#include "scheduler.h"

namespace {

enum class ConsoleMode {
    MAIN_MENU,
    PROCESS_SCREEN
};

enum class CommandType {
    UNKNOWN,
    EMPTY,
    INITIALIZE,
    EXIT,
    CLEAR,
    SCREEN_START,
    SCREEN_CUSTOM,
    SCREEN_RESUME,
    SCREEN_LIST,
    SCHEDULER_START,
    SCHEDULER_STOP,
    REPORT_UTIL,
    PROCESS_SMI,
    VMSTAT
};

struct ParsedCommand {
    CommandType type = CommandType::UNKNOWN;
    std::string rawInput;
    std::string processName;
    size_t processMemorySize = 0;
    bool hasMemorySize = false;
    std::string customInstructionsRaw;
    std::string errorMessage;
};

// TODO: Parse space-separated config.txt into Config struct and validate all MO1 & MO2 parameters:
// - num-cpu in [1, 128]
// - scheduler: "fcfs" or "rr"
// - quantum-cycles, batch-process-freq, min-ins, max-ins in [1, 2^32], min-ins <= max-ins
// - delays-per-exec in [0, 2^32]
// - max-overall-mem, mem-per-frame, min-mem-per-proc, max-mem-per-proc in [2^6, 2^16] & power of 2
bool validateConfig(const Config& config, std::string& errorMessage) {
    (void)config;
    errorMessage.clear();
    return true;
}

bool loadConfigFromFile(const std::string& filePath, Config& outConfig, std::string& errorMessage) {
    // TODO: Open filePath ("config.txt"), parse space-separated parameters, strip quotes on scheduler,
    // and validate via validateConfig(outConfig, errorMessage).
    (void)filePath;
    (void)outConfig;
    errorMessage = "loadConfigFromFile not yet implemented.";
    return false;
}

// TODO: Tokenize command input while preserving double-quoted segments and \" escapes.
std::vector<std::string> tokenizeCommand(const std::string& input) {
    (void)input;
    return {};
}

// TODO: Parse standardized hyphenated main menu commands:
// initialize, exit, clear, scheduler-start, scheduler-stop, report-util, process-smi, vmstat,
// screen -s <process_name> <process_memory_size>,
// screen -c <process_name> <process_memory_size> "<instructions>",
// screen -r <process_name>, screen -ls
ParsedCommand parseMainMenuCommand(const std::string& input) {
    ParsedCommand cmd;
    cmd.rawInput = input;
    if (input.empty()) {
        cmd.type = CommandType::EMPTY;
    }
    return cmd;
}

// TODO: Parse attached process screen commands: process-smi, exit, clear.
ParsedCommand parseProcessScreenCommand(const std::string& input) {
    ParsedCommand cmd;
    cmd.rawInput = input;
    if (input.empty()) {
        cmd.type = CommandType::EMPTY;
    }
    return cmd;
}

class ConsoleManager {
public:
    ConsoleManager()
        : scheduler_(memoryManager_) {
    }

    // TODO: Run interactive REPL loop:
    // - Print CSOPESY header banner
    // - Gate all commands except "initialize" (and "exit") until initialized
    // - Prompt "root:\>" in MAIN_MENU or attached process prompt in PROCESS_SCREEN
    // - Gracefully shut down scheduler_ on "exit" from MAIN_MENU
    void run() {
        printHeader();
    }

private:
    Config config_;
    bool isInitialized_ = false;
    ConsoleMode mode_ = ConsoleMode::MAIN_MENU;
    std::string activeProcessName_;

    MemoryManager memoryManager_;
    Scheduler scheduler_;

    void printHeader() const {
        // TODO: Print CSOPESY ASCII art banner, welcome message, developers, and last updated date.
        std::cout << "Welcome to CSOPESY Emulator!\n";
    }

    void handleMainMenuCommand(const ParsedCommand& cmd) {
        // TODO: Enforce initialize gate, then dispatch to handler methods below.
        (void)cmd;
    }

    void handleProcessScreenCommand(const ParsedCommand& cmd) {
        // TODO: Handle process-smi (via scheduler_.formatProcessScreenSmi), clear, and exit to MAIN_MENU.
        (void)cmd;
    }

    void handleInitialize() {
        // TODO: Call loadConfigFromFile("config.txt", config_, err), memoryManager_.initialize(config_),
        // scheduler_.initialize(config_), and set isInitialized_ = true.
    }

    void handleScreenStart(const ParsedCommand& cmd) {
        // TODO: Validate cmd.processMemorySize via Config::isValidMemorySize (else print "invalid memory allocation"),
        // call scheduler_.createProcess(...), and attach to PROCESS_SCREEN.
        (void)cmd;
    }

    void handleScreenCustom(const ParsedCommand& cmd) {
        // TODO: Validate memory size, parse 1..50 instructions via Instruction::parseCustomInstructions
        // (else print "invalid command"), call scheduler_.createCustomProcess(...), and attach to PROCESS_SCREEN.
        std::vector<Instruction> parsedInstructions;
        std::string errorMessage;
        (void)Instruction::parseCustomInstructions(cmd.customInstructionsRaw, parsedInstructions, errorMessage);
    }

    void handleScreenResume(const ParsedCommand& cmd) {
        // TODO: Look up process via scheduler_.getProcess(cmd.processName):
        // - If missing or finished: print "Process <process name> not found."
        // - If memory violation occurred: print
        //   "Process <process name> shut down due to memory access violation error that occurred at <HH:MM:SS>. <Hex memory address> invalid."
        // - Otherwise switch to PROCESS_SCREEN and print scheduler_.formatProcessScreenSmi(*proc).
        (void)cmd;
    }

    void handleScreenList() {
        // TODO: Print scheduler_.formatScreenLs().
    }

    void handleSchedulerStart() {
        // TODO: Call scheduler_.startBatchProcessGeneration().
    }

    void handleSchedulerStop() {
        // TODO: Call scheduler_.stopBatchProcessGeneration().
    }

    void handleReportUtil() {
        // TODO: Call scheduler_.writeReportUtil().
    }

    void handleProcessSmi() {
        // TODO: Print scheduler_.formatProcessSmi().
    }

    void handleVmstat() {
        // TODO: Print scheduler_.formatVmstat().
    }

    // Silence unused-function warnings while skeleton handlers are stubbed.
    void touchStubsForCompilation() {
        ParsedCommand dummy;
        (void)validateConfig(config_, dummy.errorMessage);
        (void)loadConfigFromFile("config.txt", config_, dummy.errorMessage);
        (void)tokenizeCommand("");
        dummy = parseMainMenuCommand("");
        dummy = parseProcessScreenCommand("");
        handleMainMenuCommand(dummy);
        handleProcessScreenCommand(dummy);
        handleInitialize();
        handleScreenStart(dummy);
        handleScreenCustom(dummy);
        handleScreenResume(dummy);
        handleScreenList();
        handleSchedulerStart();
        handleSchedulerStop();
        handleReportUtil();
        handleProcessSmi();
        handleVmstat();
        (void)isInitialized_;
        (void)mode_;
        (void)activeProcessName_;
    }
};

} // namespace

int main() {
    ConsoleManager console;
    console.run();
    return 0;
}
