# CSOPESY MO2: Multitasking OS Emulator

## Task Delegation

### Track 1: CLI, Command Parsing & Config

**Assignee:** [anzrro]  
**Files:** `main.cpp`, `config.txt`

### Track 2: Process Representation, Symbol Table & Instructions

**Assignee:** [siul6]  
**Files:** `process.h`, `process.cpp`

### Track 3: Demand Paging Memory Manager & Backing Store

**Assignee:** [rancelaus]  
**Files:** `memory.h`, `memory.cpp`

### Track 4: Scheduler, CPU Workers & System Monitors

**Assignee:** [ezppectre]  
**Files:** `scheduler.h`, `scheduler.cpp`

## How to Run

1. Build the executable on Windows (requires MinGW/MSYS2 `g++` in PATH):
   ```bat
   build.bat
   ```
2. Launch the emulator:  
   csopesy.exe
   - Type initialize first to load config.txt before running any other commands.

## Commands

initialize: Load config.txt and initialize the emulator.

screen -s <process_name> <process_memory_size>: Create a new process with a power-of-2 memory size ([64, 65536] bytes) and attach to its screen.

screen -c <process_name> <process_memory_size> "<instructions>": Create a new process with 1–50 semicolon-separated custom instructions and attach to its screen.

screen -r <process_name>: Re-attach to an active process screen (or print memory access violation shutdown details).

screen -ls: List all running and finished processes.

scheduler-start / scheduler-stop: Start or stop automatic batch process generation.

process-smi: Display summarized CPU/memory utilization and per-process memory usage.

vmstat: Display detailed memory, CPU tick, and paging statistics.

report-util: Save the utilization report to csopesy-log.txt.

clear: Clear the console screen.

exit: Return to the main menu (when inside a process screen) or exit the emulator.
