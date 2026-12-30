// Apps/IDE/Debug/LLDB/UCLLDBPlugin.cpp
// LLDB Debugger Plugin Implementation for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-28
// Author: UltraCanvas Framework / ULTRA IDE

#include "../GDB/UCLLDBPlugin.h"   // the header is in GDB/
#include "../../Build/UCPathUtf8.h"
#include <filesystem>
#include <iostream>
#include <sstream>
#include <fstream>
#include <chrono>
#include <thread>
#include <algorithm>
#include <cstring>
#include <regex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace UltraCanvas {
namespace CoderBox {

namespace {
// Text in double quotes, as lldb reads it back: in them \\, \" and \`
// are escapes (a backtick alone starts an expression), any other backslash
// is itself - so a Windows path needs only these three
std::string LLDBQuoted(const std::string& text) {
    std::string quoted = "\"";
    for (char c : text) {
        if (c == '\\' || c == '"' || c == '`') quoted += '\\';
        quoted += c;
    }
    return quoted + "\"";
}
} // namespace

// ============================================================================
// CONFIGURATION
// ============================================================================

LLDBPluginConfig LLDBPluginConfig::Default() {
    LLDBPluginConfig config;
    config.commandTimeout = 5000;
    return config;
}

// ============================================================================
// CONSTRUCTOR / DESTRUCTOR
// ============================================================================

UCLLDBPlugin::UCLLDBPlugin() : UCLLDBPlugin(LLDBPluginConfig::Default()) {}

UCLLDBPlugin::UCLLDBPlugin(const LLDBPluginConfig& config) : config_(config) {
    if (config_.lldbPath.empty()) {
        lldbPath_ = FindLLDBExecutable();
    } else {
        lldbPath_ = config_.lldbPath;
    }
    
    // Available when it answers: an lldb that is there but does not start
    // (as LLVM's on the Windows CI runner) is not
    if (!lldbPath_.empty()) {
        lldbVersion_ = GetLLDBVersion(lldbPath_);
    }
    available_ = !lldbVersion_.empty();
}

UCLLDBPlugin::~UCLLDBPlugin() {
    Terminate();
}

// ============================================================================
// PLUGIN IDENTIFICATION
// ============================================================================

std::string UCLLDBPlugin::GetPluginName() const { return "LLDB Debugger Plugin"; }
std::string UCLLDBPlugin::GetPluginVersion() const { return "1.0.0"; }
DebuggerType UCLLDBPlugin::GetDebuggerType() const { return DebuggerType::LLDB; }
std::string UCLLDBPlugin::GetDebuggerName() const { return "LLDB"; }

// ============================================================================
// DEBUGGER DETECTION
// ============================================================================

bool UCLLDBPlugin::IsAvailable() { return available_; }
std::string UCLLDBPlugin::GetDebuggerPath() { return lldbPath_; }

void UCLLDBPlugin::SetDebuggerPath(const std::string& path) {
    lldbPath_ = path;
    lldbVersion_ = lldbPath_.empty() ? "" : GetLLDBVersion(lldbPath_);
    available_ = !lldbVersion_.empty();   // as in the constructor
}

std::string UCLLDBPlugin::GetDebuggerVersion() { return lldbVersion_; }

std::vector<std::string> UCLLDBPlugin::GetSupportedExtensions() const {
    return { "", ".exe", ".out", ".app", ".dylib", ".so" };
}

// ============================================================================
// SESSION CONTROL
// ============================================================================

bool UCLLDBPlugin::Launch(const DebugLaunchConfig& config) {
    if (state_ != DebugSessionState::Inactive) return false;
    if (!available_) {
        if (onError) onError("LLDB not available");
        return false;
    }
    
    SetState(DebugSessionState::Starting);
    
    if (!StartLLDB({})) {
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start LLDB");
        return false;
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    
    // Load executable
    if (!config.executablePath.empty()) {
        std::string cmd = "file " + LLDBQuoted(config.executablePath);
        std::string result = SendCommand(cmd);
        if (result.find("error") != std::string::npos) {
            Terminate();
            if (onError) onError("Failed to load executable");
            return false;
        }
    }
    
    // Set working directory
    if (!config.workingDirectory.empty()) {
        SendCommand("settings set target.process.working-directory " + LLDBQuoted(config.workingDirectory));
    }
    
    // Set arguments
    if (!config.arguments.empty()) {
        std::ostringstream args;
        // "--": an argument such as "--verbose" is the program's, not an
        // option of settings set (which refused it)
        args << "settings set -- target.run-args";
        for (const auto& arg : config.arguments) {
            args << " " << LLDBQuoted(arg);
        }
        SendCommand(args.str());
    }
    
    // Set stop on entry
    if (config.stopOnEntry) {
        SendCommand("breakpoint set --name main");
    }
    
    // Run
    std::string runResult = SendCommand("run");
    if (runResult.find("error") != std::string::npos) {
        if (onError) onError("Failed to run program");
        return false;
    }
    NoteTargetPid(runResult);   // "Process 1234 launched: ..."
    
    SetState(DebugSessionState::Running);
    sessionActive = true;
    
    stopOutputThread_ = false;
    outputThread_ = std::thread([this]() {
        while (!stopOutputThread_) {
            std::string output = SendCommand("");
            if (!output.empty()) {
                ProcessOutput(output);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    
    return true;
}

bool UCLLDBPlugin::Attach(int pid) {
    if (state_ != DebugSessionState::Inactive) return false;
    
    SetState(DebugSessionState::Starting);
    
    // Start LLDB process (similar to Launch)
    if (!StartLLDB({})) {
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start LLDB");
        return false;
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    
    std::string result = SendCommand("attach -p " + std::to_string(pid));
    if (result.find("error") != std::string::npos) {
        Terminate();
        if (onError) onError("Failed to attach");
        return false;
    }
    targetPid_ = pid;
    
    SetState(DebugSessionState::Paused);
    sessionActive = true;
    return true;
}

bool UCLLDBPlugin::AttachByName(const std::string& processName) {
    if (state_ != DebugSessionState::Inactive) return false;
    
    // Similar setup as Attach
    SetState(DebugSessionState::Starting);
    
    if (!StartLLDB({})) {
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start LLDB");
        return false;
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    
    std::string result = SendCommand("attach -n " + LLDBQuoted(processName));
    if (result.find("error") != std::string::npos) {
        Terminate();
        return false;
    }
    NoteTargetPid(result);   // "Process 1234 stopped"
    
    SetState(DebugSessionState::Paused);
    sessionActive = true;
    return true;
}

bool UCLLDBPlugin::ConnectRemote(const std::string& host, int port) {
    std::string url = host + ":" + std::to_string(port);
    std::string result = SendCommand("gdb-remote " + url);
    return result.find("error") == std::string::npos;
}

bool UCLLDBPlugin::LoadCoreDump(const std::string& corePath, const std::string& executablePath) {
    if (state_ != DebugSessionState::Inactive) return false;
    
    SetState(DebugSessionState::Starting);
    
    // Start LLDB and load core
    std::vector<std::string> args = {"-c", corePath};
    if (!executablePath.empty()) args.push_back(executablePath);
    if (!StartLLDB(args)) {
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start LLDB");
        return false;
    }
    
    SetState(DebugSessionState::Paused);
    sessionActive = true;
    return true;
}

bool UCLLDBPlugin::Detach() {
    SendCommand("detach");
    Cleanup();
    SetState(DebugSessionState::Inactive);
    return true;
}

bool UCLLDBPlugin::Terminate() {
    if (state_ == DebugSessionState::Inactive) return true;
    
    // While the program runs, lldb hands what it reads to the program, as
    // its input: "kill" would reach the program, not lldb. Stopped first.
    if (state_ == DebugSessionState::Running && Pause()) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (GetSessionState() == DebugSessionState::Running && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    
    SetState(DebugSessionState::Stopping);
    SendCommand("kill");
    SendCommand("quit");
    Cleanup();
    SetState(DebugSessionState::Terminated);
    return true;
}

DebugSessionState UCLLDBPlugin::GetSessionState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

bool UCLLDBPlugin::IsSessionActive() const { return sessionActive; }

// ============================================================================
// EXECUTION CONTROL
// ============================================================================

bool UCLLDBPlugin::Continue() {
    if (state_ != DebugSessionState::Paused) return false;
    std::string result = SendCommand("continue");
    SetState(DebugSessionState::Running);
    return true;
}

bool UCLLDBPlugin::Pause() {
    if (state_ != DebugSessionState::Running) return false;
    // Not a command: while the program runs, lldb hands what it reads to the
    // program as its input ("process interrupt" would reach the program).
#ifdef _WIN32
    // What lldb's own interrupt does on Windows (ProcessDebugger::HaltProcess):
    // DebugBreakProcess on the program, which its debugger - lldb - sees as a
    // stop. Windows has no Ctrl+C for lldb, which has no console window.
    const long long pid = targetPid_;
    if (pid <= 0) return false;
    HANDLE program = OpenProcess(PROCESS_ALL_ACCESS, FALSE, static_cast<DWORD>(pid));
    if (!program) return false;
    const BOOL broken = DebugBreakProcess(program);
    CloseHandle(program);
    return broken != FALSE;
#else
    // SIGINT, as Ctrl+C at lldb's prompt: lldb stops the program (SIGSTOP)
    return process_.Interrupt();
#endif
}

bool UCLLDBPlugin::StepOver() {
    if (state_ != DebugSessionState::Paused) return false;
    SetState(DebugSessionState::Stepping);
    SendCommand("next");
    return true;
}

bool UCLLDBPlugin::StepInto() {
    if (state_ != DebugSessionState::Paused) return false;
    SetState(DebugSessionState::Stepping);
    SendCommand("step");
    return true;
}

bool UCLLDBPlugin::StepOut() {
    if (state_ != DebugSessionState::Paused) return false;
    SetState(DebugSessionState::Stepping);
    SendCommand("finish");
    return true;
}

bool UCLLDBPlugin::StepTo(const std::string& file, int line) {
    return RunToCursor(file, line);
}

bool UCLLDBPlugin::RunToCursor(const std::string& file, int line) {
    std::string location = file + ":" + std::to_string(line);
    SendCommand("breakpoint set --one-shot true --file " + LLDBQuoted(file) + " --line " + std::to_string(line));
    return Continue();
}

bool UCLLDBPlugin::SetNextStatement(const std::string& file, int line) {
    std::string cmd = "thread jump --file " + LLDBQuoted(file) + " --line " + std::to_string(line);
    std::string result = SendCommand(cmd);
    return result.find("error") == std::string::npos;
}

bool UCLLDBPlugin::StepInstruction() {
    if (state_ != DebugSessionState::Paused) return false;
    SetState(DebugSessionState::Stepping);
    SendCommand("si");
    return true;
}

bool UCLLDBPlugin::StepIntoInstruction() { return StepInstruction(); }

// ============================================================================
// BREAKPOINTS
// ============================================================================

Breakpoint UCLLDBPlugin::AddBreakpoint(const std::string& file, int line) {
    Breakpoint bp;
    bp.id = nextBreakpointId_++;
    bp.location.filePath = file;
    bp.location.line = line;
    bp.type = BreakpointType::LineBreakpoint;
    
    std::string cmd = "breakpoint set --file " + LLDBQuoted(file) + " --line " + std::to_string(line);
    std::string result = SendCommand(cmd);
    
    // Parse breakpoint ID from result
    size_t pos = result.find("Breakpoint ");
    if (pos != std::string::npos) {
        bp.debuggerId = std::stoi(result.substr(pos + 11));
        bp.state = BreakpointState::Active;
        bp.verified = true;
    } else {
        bp.state = BreakpointState::Invalid;
    }
    
    if (bp.debuggerId >= 0) breakpoints_[bp.debuggerId] = bp;  // key by LLDB breakpoint number, not the plugin-internal bp.id
    return bp;
}

Breakpoint UCLLDBPlugin::AddFunctionBreakpoint(const std::string& functionName) {
    Breakpoint bp;
    bp.id = nextBreakpointId_++;
    bp.functionName = functionName;
    bp.type = BreakpointType::FunctionBreakpoint;
    
    std::string result = SendCommand("breakpoint set --name " + LLDBQuoted(functionName));
    
    size_t pos = result.find("Breakpoint ");
    if (pos != std::string::npos) {
        bp.debuggerId = std::stoi(result.substr(pos + 11));
        bp.state = BreakpointState::Active;
        bp.verified = true;
    }
    
    if (bp.debuggerId >= 0) breakpoints_[bp.debuggerId] = bp;  // key by LLDB breakpoint number, not the plugin-internal bp.id
    return bp;
}

Breakpoint UCLLDBPlugin::AddConditionalBreakpoint(const std::string& file, int line,
                                                   const std::string& condition) {
    Breakpoint bp = AddBreakpoint(file, line);
    if (bp.debuggerId >= 0 && !condition.empty()) {
        SendCommand("breakpoint modify -c " + LLDBQuoted(condition) + " " + 
                    std::to_string(bp.debuggerId));
        bp.condition = condition;
        if (bp.debuggerId >= 0) breakpoints_[bp.debuggerId] = bp;  // key by LLDB breakpoint number, not the plugin-internal bp.id
    }
    return bp;
}

Breakpoint UCLLDBPlugin::AddAddressBreakpoint(uint64_t address) {
    Breakpoint bp;
    bp.id = nextBreakpointId_++;
    bp.address = address;
    bp.type = BreakpointType::AddressBreakpoint;
    
    std::ostringstream cmd;
    cmd << "breakpoint set --address 0x" << std::hex << address;
    std::string result = SendCommand(cmd.str());
    
    size_t pos = result.find("Breakpoint ");
    if (pos != std::string::npos) {
        bp.debuggerId = std::stoi(result.substr(pos + 11));
        bp.state = BreakpointState::Active;
    }
    
    if (bp.debuggerId >= 0) breakpoints_[bp.debuggerId] = bp;  // key by LLDB breakpoint number, not the plugin-internal bp.id
    return bp;
}

Breakpoint UCLLDBPlugin::AddLogpoint(const std::string& file, int line,
                                      const std::string& logMessage) {
    Breakpoint bp;
    bp.id = nextBreakpointId_++;
    bp.location.filePath = file;
    bp.location.line = line;
    bp.type = BreakpointType::Logpoint;
    bp.logMessage = logMessage;
    
    std::string cmd = "breakpoint set --file " + LLDBQuoted(file) + " --line " + 
                      std::to_string(line) + " -C \"script print(\\\"" + 
                      logMessage + "\\\")\" --auto-continue true";
    std::string result = SendCommand(cmd);
    
    size_t pos = result.find("Breakpoint ");
    if (pos != std::string::npos) {
        bp.debuggerId = std::stoi(result.substr(pos + 11));
        bp.state = BreakpointState::Active;
    }
    
    if (bp.debuggerId >= 0) breakpoints_[bp.debuggerId] = bp;  // key by LLDB breakpoint number, not the plugin-internal bp.id
    return bp;
}

bool UCLLDBPlugin::RemoveBreakpoint(int breakpointId) {
    auto it = breakpoints_.find(breakpointId);
    if (it == breakpoints_.end()) return false;
    
    SendCommand("breakpoint delete " + std::to_string(it->second.debuggerId));
    breakpoints_.erase(it);
    return true;
}

bool UCLLDBPlugin::SetBreakpointEnabled(int breakpointId, bool enabled) {
    auto it = breakpoints_.find(breakpointId);
    if (it == breakpoints_.end()) return false;
    
    std::string cmd = enabled ? "breakpoint enable " : "breakpoint disable ";
    SendCommand(cmd + std::to_string(it->second.debuggerId));
    it->second.enabled = enabled;
    return true;
}

bool UCLLDBPlugin::SetBreakpointCondition(int breakpointId, const std::string& condition) {
    auto it = breakpoints_.find(breakpointId);
    if (it == breakpoints_.end()) return false;
    
    SendCommand("breakpoint modify -c " + LLDBQuoted(condition) + " " + 
                std::to_string(it->second.debuggerId));
    it->second.condition = condition;
    return true;
}

bool UCLLDBPlugin::SetBreakpointIgnoreCount(int breakpointId, int count) {
    auto it = breakpoints_.find(breakpointId);
    if (it == breakpoints_.end()) return false;
    
    SendCommand("breakpoint modify -i " + std::to_string(count) + " " + 
                std::to_string(it->second.debuggerId));
    it->second.ignoreCount = count;
    return true;
}

std::vector<Breakpoint> UCLLDBPlugin::GetBreakpoints() const {
    std::vector<Breakpoint> result;
    for (const auto& pair : breakpoints_) result.push_back(pair.second);
    return result;
}

Breakpoint UCLLDBPlugin::GetBreakpoint(int breakpointId) const {
    auto it = breakpoints_.find(breakpointId);
    return (it != breakpoints_.end()) ? it->second : Breakpoint();
}

// ============================================================================
// WATCHPOINTS
// ============================================================================

Watchpoint UCLLDBPlugin::AddWatchpoint(const std::string& expression, WatchpointAccess access) {
    Watchpoint wp;
    wp.id = nextWatchpointId_++;
    wp.expression = expression;
    wp.access = access;
    
    std::string accessStr = (access == WatchpointAccess::Read) ? "-r" :
                           (access == WatchpointAccess::ReadWrite) ? "-a" : "-w";
    
    std::string cmd = "watchpoint set expression " + accessStr + " -- " + expression;
    std::string result = SendCommand(cmd);
    
    size_t pos = result.find("Watchpoint ");
    if (pos != std::string::npos) {
        wp.debuggerId = std::stoi(result.substr(pos + 11));
    }
    
    watchpoints_[wp.id] = wp;
    return wp;
}

bool UCLLDBPlugin::RemoveWatchpoint(int watchpointId) {
    auto it = watchpoints_.find(watchpointId);
    if (it == watchpoints_.end()) return false;
    
    SendCommand("watchpoint delete " + std::to_string(it->second.debuggerId));
    watchpoints_.erase(it);
    return true;
}

std::vector<Watchpoint> UCLLDBPlugin::GetWatchpoints() const {
    std::vector<Watchpoint> result;
    for (const auto& pair : watchpoints_) result.push_back(pair.second);
    return result;
}

// ============================================================================
// THREADS & STACK
// ============================================================================

std::vector<ThreadInfo> UCLLDBPlugin::GetThreads() {
    std::vector<ThreadInfo> threads;
    std::string result = SendCommand("thread list");
    // Parse thread list output
    return threads;
}

ThreadInfo UCLLDBPlugin::GetCurrentThread() {
    auto threads = GetThreads();
    for (const auto& t : threads) if (t.isCurrent) return t;
    return threads.empty() ? ThreadInfo() : threads[0];
}

bool UCLLDBPlugin::SwitchThread(int threadId) {
    std::string result = SendCommand("thread select " + std::to_string(threadId));
    if (result.find("error") == std::string::npos) {
        currentThreadId_ = threadId;
        return true;
    }
    return false;
}

std::vector<StackFrame> UCLLDBPlugin::GetCallStack(int maxFrames) {
    return GetCallStack(currentThreadId_, maxFrames);
}

std::vector<StackFrame> UCLLDBPlugin::GetCallStack(int threadId, int maxFrames) {
    std::vector<StackFrame> frames;
    std::string result = SendCommand("bt " + std::to_string(maxFrames));
    // Parse backtrace output
    return frames;
}

bool UCLLDBPlugin::SwitchFrame(int frameLevel) {
    std::string result = SendCommand("frame select " + std::to_string(frameLevel));
    if (result.find("error") == std::string::npos) {
        currentFrameLevel_ = frameLevel;
        return true;
    }
    return false;
}

StackFrame UCLLDBPlugin::GetCurrentFrame() {
    auto frames = GetCallStack(1);
    return frames.empty() ? StackFrame() : frames[0];
}

// ============================================================================
// VARIABLES
// ============================================================================

std::vector<Variable> UCLLDBPlugin::GetLocals() {
    std::vector<Variable> vars;
    std::string result = SendCommand("frame variable --no-args");
    // Parse variable output
    return vars;
}

std::vector<Variable> UCLLDBPlugin::GetArguments() {
    std::vector<Variable> vars;
    std::string result = SendCommand("frame variable --no-locals");
    return vars;
}

std::vector<Variable> UCLLDBPlugin::GetGlobals() { return {}; }

EvaluationResult UCLLDBPlugin::Evaluate(const std::string& expression) {
    return Evaluate(expression, EvaluationContext::Watch);
}

EvaluationResult UCLLDBPlugin::Evaluate(const std::string& expression, EvaluationContext context) {
    EvaluationResult result;
    std::string output = SendCommand("expression -- " + expression);
    
    if (output.find("error") != std::string::npos) {
        result.success = false;
        result.errorMessage = output;
    } else {
        result.success = true;
        result.variable.name = expression;
        result.variable.value = output;
    }
    return result;
}

bool UCLLDBPlugin::SetVariable(const std::string& name, const std::string& value) {
    std::string result = SendCommand("expression " + name + " = " + value);
    return result.find("error") == std::string::npos;
}

std::vector<Variable> UCLLDBPlugin::ExpandVariable(int variablesReference) { return {}; }

// ============================================================================
// REGISTERS & MEMORY
// ============================================================================

std::vector<Register> UCLLDBPlugin::GetRegisters() {
    std::vector<Register> registers;
    std::string result = SendCommand("register read --all");
    return registers;
}

std::vector<Register> UCLLDBPlugin::GetRegisters(RegisterCategory category) {
    return GetRegisters();
}

bool UCLLDBPlugin::SetRegister(const std::string& name, const std::string& value) {
    std::string result = SendCommand("register write " + name + " " + value);
    return result.find("error") == std::string::npos;
}

MemoryRegion UCLLDBPlugin::ReadMemory(uint64_t address, size_t size) {
    MemoryRegion region;
    region.address = address;
    region.size = size;
    
    std::ostringstream cmd;
    cmd << "memory read --size 1 --count " << size << " 0x" << std::hex << address;
    std::string result = SendCommand(cmd.str());
    
    return region;
}

bool UCLLDBPlugin::WriteMemory(uint64_t address, const std::vector<uint8_t>& data) {
    for (size_t i = 0; i < data.size(); i++) {
        std::ostringstream cmd;
        cmd << "memory write 0x" << std::hex << (address + i) << " " << static_cast<int>(data[i]);
        SendCommand(cmd.str());
    }
    return true;
}

// ============================================================================
// DISASSEMBLY & MODULES
// ============================================================================

std::vector<DisassemblyLine> UCLLDBPlugin::GetDisassembly(uint64_t address, int count) {
    std::vector<DisassemblyLine> lines;
    std::ostringstream cmd;
    cmd << "disassemble --start-address 0x" << std::hex << address << " --count " << count;
    std::string result = SendCommand(cmd.str());
    return lines;
}

std::vector<DisassemblyLine> UCLLDBPlugin::GetFunctionDisassembly(const std::string& functionName) {
    std::vector<DisassemblyLine> lines;
    std::string result = SendCommand("disassemble --name " + functionName);
    return lines;
}

std::vector<ModuleInfo> UCLLDBPlugin::GetModules() {
    std::vector<ModuleInfo> modules;
    std::string result = SendCommand("image list");
    return modules;
}

std::vector<DebugCompletionItem> UCLLDBPlugin::GetCompletions(const std::string& text, int column) {
    return {};
}

// ============================================================================
// PRIVATE HELPERS
// ============================================================================

bool UCLLDBPlugin::StartLLDB(const std::vector<std::string>& args) {
    process_.ClosePipes();   // a session before this one's
    std::vector<std::string> commandLine = {lldbPath_};
    commandLine.insert(commandLine.end(), config_.lldbArgs.begin(), config_.lldbArgs.end());
    commandLine.insert(commandLine.end(), args.begin(), args.end());
    // Started as every program CoderBox talks to (PipedProcess): UTF-8 paths
    // on Windows too, and no console window there
    return process_.Start(commandLine, {}, PipedProcess::ErrorOutput::WithOutput);
}

std::string UCLLDBPlugin::SendCommand(const std::string& command) {
    std::lock_guard<std::mutex> lock(mutex_);
    
    if (!command.empty() && !process_.Write(command + "\n")) {
        return "";   // lldb is not running
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    // What it has written by now
    std::string result;
    char buffer[4096];
    int bytesRead;
    while ((bytesRead = process_.ReadOutput(buffer, static_cast<int>(sizeof(buffer)), 0)) > 0) {
        result.append(buffer, static_cast<size_t>(bytesRead));
    }
    return result;
}

void UCLLDBPlugin::NoteTargetPid(const std::string& output) {
    static const std::regex processLine(R"(Process (\d+) (launched|stopped|resuming|attached))");
    std::smatch match;
    if (std::regex_search(output, match, processLine)) {
        targetPid_ = std::stoll(match[1].str());
    }
}

void UCLLDBPlugin::ProcessOutput(const std::string& output) {
    NoteTargetPid(output);
    if (output.find("Process") != std::string::npos && 
        output.find("stopped") != std::string::npos) {
        SetState(DebugSessionState::Paused);
        
        if (onTargetStop) {
            SourceLocation loc;
            onTargetStop(StopReason::Breakpoint, loc);
        }
    }
    
    if (onOutput) onOutput(output);
}

void UCLLDBPlugin::SetState(DebugSessionState newState) {
    DebugSessionState oldState;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        oldState = state_;
        state_ = newState;
    }
    
    if (oldState != newState && onStateChange) {
        onStateChange(oldState, newState);
    }
    
    sessionActive = (newState == DebugSessionState::Running ||
                     newState == DebugSessionState::Paused ||
                     newState == DebugSessionState::Stepping);
}

void UCLLDBPlugin::Cleanup() {
    stopOutputThread_ = true;
    if (outputThread_.joinable()) outputThread_.join();
    
    process_.Stop(500);   // after "quit", gone already as a rule
    process_.ClosePipes();
    
    targetPid_ = 0;
    breakpoints_.clear();
    nextBreakpointId_ = 1;  // fresh session restarts the debugger's breakpoint numbering
    watchpoints_.clear();
    sessionActive = false;
}

// ============================================================================
// HELPER FUNCTIONS
// ============================================================================

std::string FindLLDBExecutable() {
    // Where it is installed, which a program started from the desktop may
    // not have on its PATH
    const std::vector<std::string> paths = {
#if defined(_WIN32)
        "C:\\Program Files\\LLVM\\bin\\lldb.exe",
#elif defined(__APPLE__)
        "/usr/bin/lldb",
        "/Applications/Xcode.app/Contents/Developer/usr/bin/lldb",
        "/Library/Developer/CommandLineTools/usr/bin/lldb",
#else
        "/usr/bin/lldb",
        "/usr/local/bin/lldb",
#endif
    };
    for (const auto& path : paths) {
#ifdef _WIN32
        std::error_code ec;
        if (std::filesystem::is_regular_file(PathFromUtf8(path), ec)) return path;
#else
        if (access(path.c_str(), X_OK) == 0) return path;
#endif
    }
    
    // On the PATH (lldb.exe on Windows): as every program CoderBox looks for
    return FindCommand("lldb");
}

std::string GetLLDBVersion(const std::string& lldbPath) {
    if (lldbPath.empty()) return "";
    
    // Started as the build tools are (RunProgram): no shell, which split a
    // path with a space and read it in the ANSI code page on Windows
    RunOptions options;
    options.timeLimit = std::chrono::seconds(10);
    const ProgramRun run = RunProgram({lldbPath, "--version"}, options);
    std::string version = run.output.substr(0, run.output.find('\n'));   // "lldb version 18.1.3"
    while (!version.empty() && version.back() == '\r') version.pop_back();
    return version;
}

} // namespace CoderBox
} // namespace UltraCanvas
