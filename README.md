# CSOPESY MO2: Multitasking OS Emulator

## Task Delegation

### Track 1: CLI, Command Parsing & Config
**Assignee:** [anzzro]
**Files:** `main.cpp`, `config.txt`

### Track 2: Process Representation, Symbol Table & Instructions
**Assignee:** []
**Files:** `process.h`, `process.cpp`

### Track 3: Demand Paging Memory Manager & Backing Store
**Assignee:** []
**Files:** `memory.h`, `memory.cpp`

### Track 4: Scheduler, CPU Workers & System Monitors
**Assignee:** []
**Files:** `scheduler.h`, `scheduler.cpp`

## How to Run
1. Build the executable on Windows (requires MinGW/MSYS2 `g++` in PATH):
   ```bat
   build.bat
2. Launch the emulator:
    csopesy.exe

Type initialize first to load config.txt before running any other commands.

## Commands
- initialize: Initialize the emulator.
- schedule [FCFS|RR]: Schedule processes using the specified algorithm.
- process-smi [process_name]: Start the Process Status Monitor.
- screen -ls: List all active screens.
- screen -c <process_name> <process_memory_size> "<instructions>": Create a new screen for the given process.
- vmstat: Display virtual memory statistics.
- report-util: Display system utilization statistics.