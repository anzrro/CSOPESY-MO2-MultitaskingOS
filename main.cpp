#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include "memory.h"
#include "process.h"
#include "scheduler.h"

namespace {

enum class ConsoleMode { MAIN_MENU, PROCESS_SCREEN };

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

struct Token {
  std::string text;
  bool wasQuoted = false;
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

std::string trimWhitespace(const std::string &str) {
  size_t start = 0;
  while (start < str.size() &&
         std::isspace(static_cast<unsigned char>(str[start]))) {
    ++start;
  }
  size_t end = str.size();
  while (end > start &&
         std::isspace(static_cast<unsigned char>(str[end - 1]))) {
    --end;
  }
  return str.substr(start, end - start);
}

void stripTrailingCR(std::string &line) {
  if (!line.empty() && line.back() == '\r') {
    line.pop_back();
  }
}

bool parseStrictUint64(const std::string &text, uint64_t &outValue) {
  if (text.empty()) {
    return false;
  }
  uint64_t result = 0;
  for (char ch : text) {
    if (!std::isdigit(static_cast<unsigned char>(ch))) {
      return false;
    }
    const uint64_t digit = static_cast<uint64_t>(ch - '0');
    if (result > (std::numeric_limits<uint64_t>::max() - digit) / 10ULL) {
      return false;
    }
    result = result * 10ULL + digit;
  }
  outValue = result;
  return true;
}

bool parseStrictSizeT(const std::string &text, size_t &outValue) {
  uint64_t raw = 0;
  if (!parseStrictUint64(text, raw)) {
    return false;
  }
  if (raw > std::numeric_limits<size_t>::max()) {
    return false;
  }
  outValue = static_cast<size_t>(raw);
  return true;
}

std::string stripSurroundingQuotes(const std::string &text) {
  if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
    return text.substr(1, text.size() - 2);
  }
  return text;
}

std::string toLowerAscii(std::string text) {
  for (char &ch : text) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return text;
}

std::string unescapeQuotedContent(const std::string &text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size() &&
        (text[i + 1] == '"' || text[i + 1] == '\\')) {
      out.push_back(text[i + 1]);
      ++i;
      continue;
    }
    out.push_back(text[i]);
  }
  return out;
}

bool isTrailingQuoteEscaped(const std::string &text) {
  if (text.size() < 2 || text.back() != '"') {
    return false;
  }
  size_t backslashes = 0;
  size_t idx = text.size() - 1;
  while (idx > 0 && text[idx - 1] == '\\') {
    ++backslashes;
    --idx;
  }
  return (backslashes % 2) == 1;
}

std::string formatHexAddress(uint32_t address) {
  std::ostringstream oss;
  oss << "0x" << std::hex << address;
  return oss.str();
}

void clearConsole() {
#ifdef _WIN32
  std::system("cls");
#else
  std::cout << "\033[2J\033[H" << std::flush;
#endif
}

void printOutputBlock(const std::string &text) {
  if (text.empty()) {
    return;
  }
  std::cout << text;
  if (text.back() != '\n') {
    std::cout << '\n';
  }
}

bool validateConfig(const Config &config, std::string &errorMessage) {
  if (config.numCpu < Config::MIN_CPU_COUNT ||
      config.numCpu > Config::MAX_CPU_COUNT) {
    errorMessage = "num-cpu must be in range [1, 128].";
    return false;
  }
  if (config.scheduler != SchedulerType::FCFS &&
      config.scheduler != SchedulerType::RR) {
    errorMessage = "scheduler must be \"fcfs\" or \"rr\".";
    return false;
  }
  if (config.quantumCycles < 1) {
    errorMessage = "quantum-cycles must be in range [1, 2^32].";
    return false;
  }
  if (config.batchProcessFreq < 1) {
    errorMessage = "batch-process-freq must be in range [1, 2^32].";
    return false;
  }
  if (config.minIns < 1) {
    errorMessage = "min-ins must be in range [1, 2^32].";
    return false;
  }
  if (config.maxIns < 1) {
    errorMessage = "max-ins must be in range [1, 2^32].";
    return false;
  }
  if (config.minIns > config.maxIns) {
    errorMessage = "min-ins must be less than or equal to max-ins.";
    return false;
  }
  if (!Config::isValidMemorySize(config.maxOverallMem)) {
    errorMessage = "max-overall-mem must be a power of 2 in range [64, 65536].";
    return false;
  }
  if (!Config::isValidMemorySize(config.memPerFrame)) {
    errorMessage = "mem-per-frame must be a power of 2 in range [64, 65536].";
    return false;
  }
  if (!Config::isValidMemorySize(config.minMemPerProc)) {
    errorMessage =
        "min-mem-per-proc must be a power of 2 in range [64, 65536].";
    return false;
  }
  if (!Config::isValidMemorySize(config.maxMemPerProc)) {
    errorMessage =
        "max-mem-per-proc must be a power of 2 in range [64, 65536].";
    return false;
  }
  if (config.memPerFrame > config.maxOverallMem) {
    errorMessage =
        "mem-per-frame must be less than or equal to max-overall-mem.";
    return false;
  }
  if (config.minMemPerProc > config.maxMemPerProc) {
    errorMessage =
        "min-mem-per-proc must be less than or equal to max-mem-per-proc.";
    return false;
  }

  errorMessage.clear();
  return true;
}

bool loadConfigFromFile(const std::string &filePath, Config &outConfig,
                        std::string &errorMessage) {
  std::ifstream file(filePath);
  if (!file.is_open()) {
    errorMessage = "Unable to open configuration file: " + filePath;
    return false;
  }

  static const std::vector<std::string> requiredKeys = {
      "num-cpu",         "scheduler",
      "quantum-cycles",  "batch-process-freq",
      "min-ins",         "max-ins",
      "delays-per-exec", "max-overall-mem",
      "mem-per-frame",   "min-mem-per-proc",
      "max-mem-per-proc"};

  Config parsed;
  std::unordered_set<std::string> seenKeys;
  std::string line;
  size_t lineNumber = 0;

  while (std::getline(file, line)) {
    ++lineNumber;
    stripTrailingCR(line);
    std::string trimmed = trimWhitespace(line);
    if (trimmed.empty()) {
      continue;
    }

    std::istringstream iss(trimmed);
    std::string key;
    std::string valueStr;
    std::string extra;
    if (!(iss >> key >> valueStr) || (iss >> extra)) {
      errorMessage =
          "Malformed config entry at line " + std::to_string(lineNumber) + ".";
      return false;
    }

    if (!seenKeys.insert(key).second) {
      errorMessage = "Duplicate config key '" + key + "' at line " +
                     std::to_string(lineNumber) + ".";
      return false;
    }

    if (key == "scheduler") {
      std::string schedVal = toLowerAscii(stripSurroundingQuotes(valueStr));
      if (schedVal == "fcfs") {
        parsed.scheduler = SchedulerType::FCFS;
      } else if (schedVal == "rr") {
        parsed.scheduler = SchedulerType::RR;
      } else {
        errorMessage = "Invalid scheduler value '" + valueStr +
                       "' (expected \"fcfs\" or \"rr\").";
        return false;
      }
      continue;
    }

    uint64_t numericVal = 0;
    if (!parseStrictUint64(valueStr, numericVal)) {
      errorMessage = "Invalid numeric value for '" + key + "' at line " +
                     std::to_string(lineNumber) + ".";
      return false;
    }

    constexpr uint64_t kMaxUint32 = std::numeric_limits<uint32_t>::max();
    constexpr uint64_t kTwoPow32 = 1ULL << 32;

    if (key == "num-cpu") {
      if (numericVal < Config::MIN_CPU_COUNT ||
          numericVal > Config::MAX_CPU_COUNT) {
        errorMessage = "num-cpu out of range [1, 128].";
        return false;
      }
      parsed.numCpu = static_cast<uint32_t>(numericVal);
    } else if (key == "quantum-cycles") {
      if (numericVal < 1 || numericVal > kTwoPow32) {
        errorMessage = "quantum-cycles out of range [1, 2^32].";
        return false;
      }
      parsed.quantumCycles = static_cast<uint32_t>(
          numericVal > kMaxUint32 ? kMaxUint32 : numericVal);
    } else if (key == "batch-process-freq") {
      if (numericVal < 1 || numericVal > kTwoPow32) {
        errorMessage = "batch-process-freq out of range [1, 2^32].";
        return false;
      }
      parsed.batchProcessFreq = static_cast<uint32_t>(
          numericVal > kMaxUint32 ? kMaxUint32 : numericVal);
    } else if (key == "min-ins") {
      if (numericVal < 1 || numericVal > kTwoPow32) {
        errorMessage = "min-ins out of range [1, 2^32].";
        return false;
      }
      parsed.minIns = static_cast<uint32_t>(
          numericVal > kMaxUint32 ? kMaxUint32 : numericVal);
    } else if (key == "max-ins") {
      if (numericVal < 1 || numericVal > kTwoPow32) {
        errorMessage = "max-ins out of range [1, 2^32].";
        return false;
      }
      parsed.maxIns = static_cast<uint32_t>(
          numericVal > kMaxUint32 ? kMaxUint32 : numericVal);
    } else if (key == "delays-per-exec") {
      if (numericVal > kTwoPow32) {
        errorMessage = "delays-per-exec out of range [0, 2^32].";
        return false;
      }
      parsed.delaysPerExec = static_cast<uint32_t>(
          numericVal > kMaxUint32 ? kMaxUint32 : numericVal);
    } else if (key == "max-overall-mem") {
      if (numericVal > std::numeric_limits<size_t>::max()) {
        errorMessage = "max-overall-mem out of range [64, 65536].";
        return false;
      }
      parsed.maxOverallMem = static_cast<size_t>(numericVal);
    } else if (key == "mem-per-frame") {
      if (numericVal > std::numeric_limits<size_t>::max()) {
        errorMessage = "mem-per-frame out of range [64, 65536].";
        return false;
      }
      parsed.memPerFrame = static_cast<size_t>(numericVal);
    } else if (key == "min-mem-per-proc") {
      if (numericVal > std::numeric_limits<size_t>::max()) {
        errorMessage = "min-mem-per-proc out of range [64, 65536].";
        return false;
      }
      parsed.minMemPerProc = static_cast<size_t>(numericVal);
    } else if (key == "max-mem-per-proc") {
      if (numericVal > std::numeric_limits<size_t>::max()) {
        errorMessage = "max-mem-per-proc out of range [64, 65536].";
        return false;
      }
      parsed.maxMemPerProc = static_cast<size_t>(numericVal);
    } else {
      errorMessage = "Unknown config parameter '" + key + "' at line " +
                     std::to_string(lineNumber) + ".";
      return false;
    }
  }

  for (const auto &requiredKey : requiredKeys) {
    if (seenKeys.find(requiredKey) == seenKeys.end()) {
      errorMessage = "Missing required config parameter: " + requiredKey;
      return false;
    }
  }

  if (!validateConfig(parsed, errorMessage)) {
    return false;
  }

  outConfig = parsed;
  return true;
}

bool tokenizeCommand(const std::string &input, std::vector<Token> &outTokens,
                     std::string &errorMessage) {
  outTokens.clear();
  errorMessage.clear();

  bool inQuotes = false;
  bool hasCurrent = false;
  Token current;

  for (size_t i = 0; i < input.size(); ++i) {
    const char ch = input[i];

    if (inQuotes) {
      if (ch == '\\' && i + 1 < input.size()) {
        const char next = input[i + 1];
        if (next == '"' || next == '\\') {
          current.text.push_back(next);
          ++i;
          continue;
        }
      }
      if (ch == '"') {
        inQuotes = false;
        continue;
      }
      current.text.push_back(ch);
      continue;
    }

    if (std::isspace(static_cast<unsigned char>(ch))) {
      if (hasCurrent) {
        outTokens.push_back(current);
        current = Token{};
        hasCurrent = false;
      }
      continue;
    }

    if (ch == '"') {
      inQuotes = true;
      hasCurrent = true;
      current.wasQuoted = true;
      continue;
    }

    hasCurrent = true;
    current.text.push_back(ch);
  }

  if (inQuotes) {
    outTokens.clear();
    errorMessage = "Error: Unclosed quote in command.";
    return false;
  }

  if (hasCurrent) {
    outTokens.push_back(current);
  }

  return true;
}

ParsedCommand parseMainMenuCommand(const std::string &input) {
  ParsedCommand cmd;
  cmd.rawInput = input;

  std::string trimmed = trimWhitespace(input);
  if (trimmed.empty()) {
    cmd.type = CommandType::EMPTY;
    return cmd;
  }

  // Special-case "screen -c <name> <mem_size> \"<instructions>\"" before
  // generic tokenization so both escaped and unescaped inner quotes parse
  // cleanly.
  {
    auto readWord = [&](size_t &pos, std::string &out) -> bool {
      while (pos < trimmed.size() &&
             std::isspace(static_cast<unsigned char>(trimmed[pos]))) {
        ++pos;
      }
      if (pos >= trimmed.size()) {
        return false;
      }
      size_t start = pos;
      while (pos < trimmed.size() &&
             !std::isspace(static_cast<unsigned char>(trimmed[pos]))) {
        ++pos;
      }
      out = trimmed.substr(start, pos - start);
      return true;
    };

    size_t pos = 0;
    std::string w0;
    std::string w1;
    if (readWord(pos, w0) && w0 == "screen" && readWord(pos, w1) &&
        w1 == "-c") {
      std::string procName;
      std::string memSizeStr;
      if (!readWord(pos, procName) || !readWord(pos, memSizeStr)) {
        cmd.errorMessage = "invalid command";
        return cmd;
      }
      while (pos < trimmed.size() &&
             std::isspace(static_cast<unsigned char>(trimmed[pos]))) {
        ++pos;
      }
      if (pos >= trimmed.size() || trimmed[pos] != '"') {
        cmd.errorMessage = "invalid command";
        return cmd;
      }
      std::string quotedBlock = trimmed.substr(pos);
      if (quotedBlock.size() < 2 || quotedBlock.back() != '"' ||
          isTrailingQuoteEscaped(quotedBlock)) {
        cmd.errorMessage = "Error: Unclosed quote in command.";
        return cmd;
      }

      cmd.type = CommandType::SCREEN_CUSTOM;
      cmd.processName = procName;
      size_t memSize = 0;
      if (parseStrictSizeT(memSizeStr, memSize)) {
        cmd.hasMemorySize = true;
        cmd.processMemorySize = memSize;
      } else {
        cmd.hasMemorySize = false;
        cmd.processMemorySize = 0;
      }
      cmd.customInstructionsRaw =
          unescapeQuotedContent(quotedBlock.substr(1, quotedBlock.size() - 2));
      return cmd;
    }
  }

  std::vector<Token> tokens;
  std::string tokErr;
  if (!tokenizeCommand(trimmed, tokens, tokErr)) {
    cmd.type = CommandType::UNKNOWN;
    cmd.errorMessage = tokErr;
    return cmd;
  }

  if (tokens.empty()) {
    cmd.type = CommandType::EMPTY;
    return cmd;
  }

  const std::string &first = tokens[0].text;

  if (first == "initialize") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: initialize";
      return cmd;
    }
    cmd.type = CommandType::INITIALIZE;
    return cmd;
  }

  if (first == "exit") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: exit";
      return cmd;
    }
    cmd.type = CommandType::EXIT;
    return cmd;
  }

  if (first == "clear" || first == "cls") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: clear";
      return cmd;
    }
    cmd.type = CommandType::CLEAR;
    return cmd;
  }

  if (first == "scheduler-start" || first == "scheduler-test" ||
      first == "scheduler_start") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: scheduler-start";
      return cmd;
    }
    cmd.type = CommandType::SCHEDULER_START;
    return cmd;
  }

  if (first == "scheduler-stop") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: scheduler-stop";
      return cmd;
    }
    cmd.type = CommandType::SCHEDULER_STOP;
    return cmd;
  }

  if (first == "report-util") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: report-util";
      return cmd;
    }
    cmd.type = CommandType::REPORT_UTIL;
    return cmd;
  }

  if (first == "process-smi") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: process-smi";
      return cmd;
    }
    cmd.type = CommandType::PROCESS_SMI;
    return cmd;
  }

  if (first == "vmstat") {
    if (tokens.size() != 1) {
      cmd.errorMessage = "Usage: vmstat";
      return cmd;
    }
    cmd.type = CommandType::VMSTAT;
    return cmd;
  }

  if (first == "screen") {
    if (tokens.size() < 2) {
      cmd.errorMessage = "invalid command";
      return cmd;
    }

    const std::string &flag = tokens[1].text;

    if (flag == "-ls") {
      if (tokens.size() != 2) {
        cmd.errorMessage = "Usage: screen -ls";
        return cmd;
      }
      cmd.type = CommandType::SCREEN_LIST;
      return cmd;
    }

    if (flag == "-r") {
      if (tokens.size() != 3 || tokens[2].text.empty()) {
        cmd.errorMessage = "Usage: screen -r <process_name>";
        return cmd;
      }
      cmd.type = CommandType::SCREEN_RESUME;
      cmd.processName = tokens[2].text;
      return cmd;
    }

    if (flag == "-s") {
      if (tokens.size() != 4 || tokens[2].text.empty()) {
        cmd.errorMessage =
            "Usage: screen -s <process_name> <process_memory_size>";
        return cmd;
      }
      cmd.type = CommandType::SCREEN_START;
      cmd.processName = tokens[2].text;
      size_t memSize = 0;
      if (parseStrictSizeT(tokens[3].text, memSize)) {
        cmd.hasMemorySize = true;
        cmd.processMemorySize = memSize;
      } else {
        cmd.hasMemorySize = false;
        cmd.processMemorySize = 0;
      }
      return cmd;
    }

    if (flag == "-c") {
      if (tokens.size() != 5 || tokens[2].text.empty() ||
          !tokens[4].wasQuoted) {
        cmd.errorMessage = "invalid command";
        return cmd;
      }
      cmd.type = CommandType::SCREEN_CUSTOM;
      cmd.processName = tokens[2].text;
      size_t memSize = 0;
      if (parseStrictSizeT(tokens[3].text, memSize)) {
        cmd.hasMemorySize = true;
        cmd.processMemorySize = memSize;
      } else {
        cmd.hasMemorySize = false;
        cmd.processMemorySize = 0;
      }
      cmd.customInstructionsRaw = tokens[4].text;
      return cmd;
    }

    cmd.errorMessage = "invalid command";
    return cmd;
  }

  cmd.errorMessage = "Unknown command: " + first;
  return cmd;
}

ParsedCommand parseProcessScreenCommand(const std::string &input) {
  ParsedCommand cmd;
  cmd.rawInput = input;

  std::string trimmed = trimWhitespace(input);
  if (trimmed.empty()) {
    cmd.type = CommandType::EMPTY;
    return cmd;
  }

  std::vector<Token> tokens;
  std::string tokErr;
  if (!tokenizeCommand(trimmed, tokens, tokErr)) {
    cmd.type = CommandType::UNKNOWN;
    cmd.errorMessage = tokErr;
    return cmd;
  }

  if (tokens.empty()) {
    cmd.type = CommandType::EMPTY;
    return cmd;
  }

  const std::string &first = tokens[0].text;
  if (first == "process-smi" && tokens.size() == 1) {
    cmd.type = CommandType::PROCESS_SMI;
    return cmd;
  }
  if ((first == "clear" || first == "cls") && tokens.size() == 1) {
    cmd.type = CommandType::CLEAR;
    return cmd;
  }
  if (first == "exit" && tokens.size() == 1) {
    cmd.type = CommandType::EXIT;
    return cmd;
  }

  cmd.errorMessage = "Unknown command in process screen. Available "
                     "commands: process-smi, clear, exit";
  return cmd;
}

class ConsoleManager {
public:
  ConsoleManager() : scheduler_(memoryManager_) {}

  void run() {
    printHeader();

    std::string line;
    while (running_) {
      if (mode_ == ConsoleMode::MAIN_MENU) {
        std::cout << "root:\\> " << std::flush;
      } else {
        std::cout << activeProcessName_ << "> " << std::flush;
      }

      if (!std::getline(std::cin, line)) {
        break;
      }
      stripTrailingCR(line);

      if (mode_ == ConsoleMode::MAIN_MENU) {
        ParsedCommand cmd = parseMainMenuCommand(line);
        handleMainMenuCommand(cmd);
      } else {
        ParsedCommand cmd = parseProcessScreenCommand(line);
        handleProcessScreenCommand(cmd);
      }
    }

    if (isInitialized_) {
      scheduler_.shutdown();
      isInitialized_ = false;
    }
  }

private:
  Config config_;
  bool isInitialized_ = false;
  bool running_ = true;
  ConsoleMode mode_ = ConsoleMode::MAIN_MENU;
  std::string activeProcessName_;

  MemoryManager memoryManager_;
  Scheduler scheduler_;

  void printHeader() const {
    std::cout << "   _____  _____  ____  _____  ______  _______     __\n"
              << "  / ____|/ ____|/ __ \\|  __ \\|  ____|/ ____\\ \\   / /\n"
              << " | |    | (___ | |  | | |__) | |__  | (___  \\ \\_/ / \n"
              << " | |     \\___ \\| |  | |  ___/|  __|  \\___ \\  \\   /  \n"
              << " | |____ ____) | |__| | |    | |____ ____) |  | |   \n"
              << "  \\_____|_____/ \\____/|_|    |______|_____/   |_|   \n"
              << "----------------------------------------------------\n"
              << "Welcome to CSOPESY Emulator!\n\n"
              << "Developers: Romero, Tiangson, Vito, & Laus\n"
              << "Group 8\n\n"
              << "Last updated: 12-03-2026\n"
              << "----------------------------------------------------\n";
  }

  void handleMainMenuCommand(const ParsedCommand &cmd) {
    if (cmd.type == CommandType::EMPTY) {
      return;
    }

    if (cmd.type == CommandType::EXIT) {
      running_ = false;
      return;
    }

    if (!isInitialized_ && cmd.type != CommandType::INITIALIZE) {
      std::cout << "Please run 'initialize' first.\n";
      return;
    }

    switch (cmd.type) {
    case CommandType::INITIALIZE:
      handleInitialize();
      break;
    case CommandType::CLEAR:
      clearConsole();
      printHeader();
      break;
    case CommandType::SCREEN_START:
      handleScreenStart(cmd);
      break;
    case CommandType::SCREEN_CUSTOM:
      handleScreenCustom(cmd);
      break;
    case CommandType::SCREEN_RESUME:
      handleScreenResume(cmd);
      break;
    case CommandType::SCREEN_LIST:
      handleScreenList();
      break;
    case CommandType::SCHEDULER_START:
      handleSchedulerStart();
      break;
    case CommandType::SCHEDULER_STOP:
      handleSchedulerStop();
      break;
    case CommandType::REPORT_UTIL:
      handleReportUtil();
      break;
    case CommandType::PROCESS_SMI:
      handleProcessSmi();
      break;
    case CommandType::VMSTAT:
      handleVmstat();
      break;
    case CommandType::UNKNOWN:
      std::cout << (cmd.errorMessage.empty() ? "invalid command"
                                             : cmd.errorMessage)
                << '\n';
      break;
    case CommandType::EMPTY:
    case CommandType::EXIT:
      break;
    }
  }

  void handleProcessScreenCommand(const ParsedCommand &cmd) {
    switch (cmd.type) {
    case CommandType::EMPTY:
      return;
    case CommandType::CLEAR:
      clearConsole();
      break;
    case CommandType::PROCESS_SMI: {
      auto proc = scheduler_.getProcess(activeProcessName_);
      if (!proc) {
        std::cout << "Process " << activeProcessName_ << " not found.\n";
        return;
      }
      printOutputBlock(scheduler_.formatProcessScreenSmi(*proc));
      break;
    }
    case CommandType::EXIT:
      activeProcessName_.clear();
      mode_ = ConsoleMode::MAIN_MENU;
      clearConsole();
      printHeader();
      break;
    case CommandType::UNKNOWN:
    default:
      std::cout << (cmd.errorMessage.empty() ? "invalid command"
                                             : cmd.errorMessage)
                << '\n';
      break;
    }
  }

  void handleInitialize() {
    if (isInitialized_) {
      std::cout << "Emulator is already initialized.\n";
      return;
    }

    Config loadedConfig;
    std::string errorMessage;
    if (!loadConfigFromFile("config.txt", loadedConfig, errorMessage)) {
      std::cout << "Initialization failed: " << errorMessage << '\n';
      return;
    }

    if (!memoryManager_.initialize(loadedConfig)) {
      std::cout << "Initialization failed: Unable to initialize memory "
                   "manager.\n";
      return;
    }

    config_ = loadedConfig;
    scheduler_.initialize(config_);
    isInitialized_ = true;
    std::cout << "Emulator initialized successfully.\n";
  }

  void handleScreenStart(const ParsedCommand &cmd) {
    if (!cmd.hasMemorySize ||
        !Config::isValidMemorySize(cmd.processMemorySize)) {
      std::cout << "invalid memory allocation\n";
      return;
    }

    std::string errorMessage;
    auto proc = scheduler_.createProcess(cmd.processName, cmd.processMemorySize,
                                         errorMessage);
    if (!proc) {
      std::cout << (errorMessage.empty() ? "Failed to create process."
                                         : errorMessage)
                << '\n';
      return;
    }

    clearConsole();
    activeProcessName_ = proc->getName();
    mode_ = ConsoleMode::PROCESS_SCREEN;
    printOutputBlock(scheduler_.formatProcessScreenSmi(*proc));
  }

  void handleScreenCustom(const ParsedCommand &cmd) {
    if (!cmd.hasMemorySize ||
        !Config::isValidMemorySize(cmd.processMemorySize)) {
      std::cout << "invalid memory allocation\n";
      return;
    }

    std::vector<Instruction> parsedInstructions;
    std::string parseError;
    if (!Instruction::parseCustomInstructions(cmd.customInstructionsRaw,
                                              parsedInstructions, parseError) ||
        parsedInstructions.size() < Instruction::MIN_CUSTOM_INSTRUCTIONS ||
        parsedInstructions.size() > Instruction::MAX_CUSTOM_INSTRUCTIONS) {
      std::cout << "invalid command\n";
      return;
    }

    std::string createError;
    auto proc =
        scheduler_.createCustomProcess(cmd.processName, cmd.processMemorySize,
                                       parsedInstructions, createError);
    if (!proc) {
      std::cout << (createError.empty() ? "Failed to create process."
                                        : createError)
                << '\n';
      return;
    }

    clearConsole();
    activeProcessName_ = proc->getName();
    mode_ = ConsoleMode::PROCESS_SCREEN;
    printOutputBlock(scheduler_.formatProcessScreenSmi(*proc));
  }

  void handleScreenResume(const ParsedCommand &cmd) {
    auto proc = scheduler_.getProcess(cmd.processName);
    if (!proc) {
      std::cout << "Process " << cmd.processName << " not found.\n";
      return;
    }

    const ProcessState state = proc->getState();
    const MemoryViolationInfo violation = proc->getMemoryViolationInfo();
    if (state == ProcessState::MEMORY_VIOLATION || violation.occurred) {
      std::cout << "Process " << cmd.processName
                << " shut down due to memory access violation error that "
                   "occurred at "
                << violation.timestamp << ". "
                << formatHexAddress(violation.faultingAddress) << " invalid.\n";
      return;
    }

    if (state == ProcessState::FINISHED || proc->isFinished()) {
      std::cout << "Process " << cmd.processName << " not found.\n";
      return;
    }

    clearConsole();
    activeProcessName_ = proc->getName();
    mode_ = ConsoleMode::PROCESS_SCREEN;
    printOutputBlock(scheduler_.formatProcessScreenSmi(*proc));
  }

  void handleScreenList() { printOutputBlock(scheduler_.formatScreenLs()); }

  void handleSchedulerStart() {
    if (scheduler_.isBatchGenerationRunning()) {
      std::cout << "Scheduler batch process generation is already running.\n";
      return;
    }
    scheduler_.startBatchProcessGeneration();
    std::cout << "Scheduler batch process generation started.\n";
  }

  void handleSchedulerStop() {
    if (!scheduler_.isBatchGenerationRunning()) {
      std::cout << "Scheduler batch process generation is not running.\n";
      return;
    }
    scheduler_.stopBatchProcessGeneration();
    std::cout << "Scheduler batch process generation stopped.\n";
  }

  void handleReportUtil() {
    if (scheduler_.writeReportUtil("csopesy-log.txt")) {
      std::cout << "Report generated at csopesy-log.txt.\n";
    } else {
      std::cout << "Failed to generate report at csopesy-log.txt.\n";
    }
  }

  void handleProcessSmi() { printOutputBlock(scheduler_.formatProcessSmi()); }

  void handleVmstat() { printOutputBlock(scheduler_.formatVmstat()); }
};

} // namespace

int main() {
  ConsoleManager console;
  console.run();
  return 0;
}
