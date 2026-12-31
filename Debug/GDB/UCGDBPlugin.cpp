// Apps/IDE/Debug/GDB/UCGDBPlugin.cpp
// GDB Debugger Plugin Implementation for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-28
// Author: UltraCanvas Framework / ULTRA IDE

#include "UCGDBPlugin.h"
#include <iostream>
#include <sstream>
#include <chrono>
#include <algorithm>
#include <cstdlib>
#include "../../Build/UCProcess.h"

namespace UltraCanvas {
namespace CoderBox {

namespace {
// The program's arguments as -exec-arguments takes them: as they are, with
// no MI quoting - a quote or a backslash in them reached the program.
#ifdef _WIN32
// gdb puts them on the program's command line, which the program splits
// again: quoted as Windows programs read them. (No shell either way.)
std::string GDBArguments(const std::vector<std::string>& args, bool& needsShell) {
    needsShell = false;
    return WindowsCommandLine(args);
}
#else
// Started without a shell, gdb splits them at each blank and keeps quotes
// and backslashes (gdb 15: "a b" reached the program as "a and b"). Each one
// without a blank goes as it is; a run with one that has a blank, or is
// empty, needs the shell (startup-with-shell), and each quoted as sh reads it.
std::string GDBArguments(const std::vector<std::string>& args, bool& needsShell) {
    needsShell = std::any_of(args.begin(), args.end(), [](const std::string& arg) {
        return arg.empty() || arg.find_first_of(" \t\n") != std::string::npos;
    });
    std::string line;
    for (const auto& arg : args) {
        if (!line.empty()) line += ' ';
        if (!needsShell) {
            line += arg;
            continue;
        }
        line += '\'';
        for (char c : arg) {
            if (c == '\'') line += "'\\''";   // ' ends the quote, \' is one, ' opens it again
            else line += c;
        }
        line += '\'';
    }
    return line;
}
#endif
} // namespace

// ============================================================================
// CONFIGURATION
// ============================================================================

GDBPluginConfig GDBPluginConfig::Default() {
    GDBPluginConfig config;
    config.useMI = true;
    config.prettyPrinting = true;
    config.asyncMode = true;
    config.commandTimeout = 5000;
    return config;
}

// ============================================================================
// CONSTRUCTOR / DESTRUCTOR
// ============================================================================

UCGDBPlugin::UCGDBPlugin() : UCGDBPlugin(GDBPluginConfig::Default()) {}

UCGDBPlugin::UCGDBPlugin(const GDBPluginConfig& config) 
    : config_(config) {
    parser_ = std::make_unique<UCGDBMIParser>();
    
    // Find GDB
    if (config_.gdbPath.empty()) {
        gdbPath_ = FindGDBExecutable();
    } else {
        gdbPath_ = config_.gdbPath;
    }
    
    available_ = !gdbPath_.empty();
    if (available_) {
        gdbVersion_ = GetGDBVersion(gdbPath_);
    }
}

UCGDBPlugin::~UCGDBPlugin() {
    // Detach every callback BEFORE tearing down. The plugin is owned by a static
    // registry singleton, so it can be destroyed at process exit — after the UI
    // app is already gone. Terminate() -> SetState() would otherwise fire
    // onStateChange into a destroyed object (pure-virtual crash).
    onStateChange = nullptr;
    onTargetStop = nullptr;
    onTargetContinue = nullptr;
    onBreakpointHit = nullptr;
    onBreakpointChange = nullptr;
    onOutput = nullptr;
    onProgramOutput = nullptr;
    onBeforeRun = nullptr;
    onError = nullptr;
    onException = nullptr;
    onThreadCreate = nullptr;
    onThreadExit = nullptr;
    onModuleLoad = nullptr;
    onModuleUnload = nullptr;
    onDebugEvent = nullptr;
    Terminate();
}

// ============================================================================
// PLUGIN IDENTIFICATION
// ============================================================================

std::string UCGDBPlugin::GetPluginName() const {
    return "GDB Debugger Plugin";
}

std::string UCGDBPlugin::GetPluginVersion() const {
    return "1.0.0";
}

DebuggerType UCGDBPlugin::GetDebuggerType() const {
    return DebuggerType::GDB;
}

std::string UCGDBPlugin::GetDebuggerName() const {
    return "GDB";
}

// ============================================================================
// DEBUGGER DETECTION
// ============================================================================

bool UCGDBPlugin::IsAvailable() {
    return available_;
}

std::string UCGDBPlugin::GetDebuggerPath() {
    return gdbPath_;
}

void UCGDBPlugin::SetDebuggerPath(const std::string& path) {
    gdbPath_ = path;
    available_ = !gdbPath_.empty();
    if (available_) {
        gdbVersion_ = GetGDBVersion(gdbPath_);
    }
}

std::string UCGDBPlugin::GetDebuggerVersion() {
    return gdbVersion_;
}

std::vector<std::string> UCGDBPlugin::GetSupportedExtensions() const {
    return { "", ".exe", ".out", ".elf", ".bin" };
}

// ============================================================================
// SESSION CONTROL
// ============================================================================

bool UCGDBPlugin::Launch(const DebugLaunchConfig& config) {
    // Reject only while a session is genuinely in progress. After a previous
    // session ended (Terminated / ErrorState / Inactive) a relaunch is allowed —
    // Cleanup() below resets the process, output thread, and pending commands so
    // a fresh session can start without restarting the whole IDE.
    if (state_ == DebugSessionState::Starting ||
        state_ == DebugSessionState::Stopping ||
        IsSessionActive()) {
        return false;
    }

    if (!available_) {
        if (onError) onError("GDB not available");
        return false;
    }

    Cleanup();   // idempotent: tear down any leftover state from a prior session

    SetState(DebugSessionState::Starting);

    // Start GDB process
    process_ = std::make_unique<UCGDBProcess>();
    
    // NOTE: async mode is an MI runtime setting ("-gdb-set mi-async on"), not a
    // GDB command-line flag — passing "--async" makes GDB exit immediately.
    std::vector<std::string> gdbArgs = config_.gdbArgs;

    if (!process_->Start(gdbPath_, gdbArgs)) {
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start GDB");
        return false;
    }
    
    // Setup process callbacks
    process_->onStdout = [this](const std::string& line) {
        // Output handled by output thread
    };
    
    process_->onStderr = [this](const std::string& err) {
        if (onError) onError(err);
    };
    
    process_->onExit = [this](int code) {
        SetState(DebugSessionState::Terminated);
    };

    // Start the output-processing thread NOW, before any SendCommand: it is what
    // matches GDB's result records to pending commands. Starting it later would
    // make every setup command below time out.
    stopOutputThread_ = false;
    outputThread_ = std::thread(&UCGDBPlugin::ProcessOutput, this);

    // Wait for initial prompt
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Set executable
    if (!config.executablePath.empty()) {
        std::string cmd = "-file-exec-and-symbols \"" + 
                          UCGDBMIParser::Escape(config.executablePath) + "\"";
        GDBMIRecord result = SendCommand(cmd);
        if (result.IsError()) {
            Terminate();
            if (onError) onError("Failed to load executable: " + result.GetError());
            return false;
        }
    }
    
    // Set working directory
    if (!config.workingDirectory.empty()) {
        SendCommand("-environment-cd \"" + 
                    UCGDBMIParser::Escape(config.workingDirectory) + "\"");
    }
    
    // The program's environment: gdb's own (CoderBox's, with SHELL as gdb
    // has it - UCGDBProcess::Start), with the program's SHELL and the
    // configuration's variables
#ifndef _WIN32
    const std::string shell = GetEnvVar("SHELL");
    SendCommand(shell.empty() ? std::string("-interpreter-exec console \"unset environment SHELL\"")
                              : "-interpreter-exec console \"set environment SHELL=" +
                                    UCGDBMIParser::Escape(shell) + "\"");
#endif
    for (const auto& [name, value] : config.environment) {
        SendCommand("-interpreter-exec console \"set environment " + UCGDBMIParser::Escape(name) + "=" +
                    UCGDBMIParser::Escape(value) + "\"");
    }

    // Set arguments
    bool argumentsNeedShell = false;
    if (!config.arguments.empty()) {
        SendCommand("-exec-arguments " + GDBArguments(config.arguments, argumentsNeedShell));
    }
    
    // Enable pretty printing
    if (config_.prettyPrinting) {
        SendCommand("-enable-pretty-printing");
    }
    
    // Enable background execution (all-stop async) so the target runs without
    // blocking the MI channel and *stopped events flow to the output thread.
    // This is the modern spelling; "target-async" is a deprecated alias and
    // "non-stop" is intentionally left off (all-stop keeps stepping simple).
    if (config_.asyncMode) {
        SendCommand("-gdb-set mi-async on");
    }

    // The program started by gdb itself, as a rule: only arguments with a
    // blank in them, or empty ones, need the shell (GDBArguments). The shell
    // is /bin/sh (UCGDBProcess::Start); one that is not - a SHELL that starts
    // another shell, or none at all - cost every breakpoint, or the run.
    // (An earlier note here had the shell hang the program with gdb's
    // input and output on pipes: not so with gdb 15, nor with a SHELL whose
    // start-up runs other programs.)
    SendCommand(argumentsNeedShell ? "-gdb-set startup-with-shell on" : "-gdb-set startup-with-shell off");

    // Start the program
    if (config.stopOnEntry) {
        // Set temporary breakpoint at main
        SendCommand("-break-insert -t main");
    }

    // Insert user breakpoints now — the program is loaded but not yet running, so
    // they bind reliably (inserting them after -exec-run races with the target).
    if (onBeforeRun) onBeforeRun();

    GDBMIRecord runResult = SendCommand("-exec-run");
    if (runResult.IsError()) {
        if (onError) onError("Failed to start program: " + runResult.GetError());
        return false;
    }
    
    SetState(DebugSessionState::Running);
    sessionActive = true;

    return true;
}

bool UCGDBPlugin::Attach(int pid) {
    if (state_ != DebugSessionState::Inactive) {
        return false;
    }
    
    SetState(DebugSessionState::Starting);
    
    process_ = std::make_unique<UCGDBProcess>();
    if (!process_->Start(gdbPath_, config_.gdbArgs)) {
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    GDBMIRecord result = SendCommand("-target-attach " + std::to_string(pid));
    if (result.IsError()) {
        Terminate();
        if (onError) onError("Failed to attach: " + result.GetError());
        return false;
    }
    
    SetState(DebugSessionState::Paused);
    sessionActive = true;
    
    stopOutputThread_ = false;
    outputThread_ = std::thread(&UCGDBPlugin::ProcessOutput, this);
    
    return true;
}

bool UCGDBPlugin::AttachByName(const std::string& processName) {
    // GDB doesn't support attach by name directly
    // We would need to use platform-specific code to find the PID
    if (onError) onError("Attach by name not supported - use PID");
    return false;
}

bool UCGDBPlugin::ConnectRemote(const std::string& host, int port) {
    if (state_ != DebugSessionState::Inactive) {
        return false;
    }
    
    SetState(DebugSessionState::Starting);
    
    process_ = std::make_unique<UCGDBProcess>();
    if (!process_->Start(gdbPath_, config_.gdbArgs)) {
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    std::string target = host + ":" + std::to_string(port);
    GDBMIRecord result = SendCommand("-target-select remote " + target);
    if (result.IsError()) {
        Terminate();
        if (onError) onError("Failed to connect: " + result.GetError());
        return false;
    }
    
    SetState(DebugSessionState::Paused);
    sessionActive = true;
    
    stopOutputThread_ = false;
    outputThread_ = std::thread(&UCGDBPlugin::ProcessOutput, this);
    
    return true;
}

bool UCGDBPlugin::LoadCoreDump(const std::string& corePath, const std::string& executablePath) {
    if (state_ != DebugSessionState::Inactive) {
        return false;
    }
    
    SetState(DebugSessionState::Starting);
    
    process_ = std::make_unique<UCGDBProcess>();
    if (!process_->Start(gdbPath_, config_.gdbArgs)) {
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    // Load executable
    GDBMIRecord result = SendCommand("-file-exec-and-symbols \"" + 
                                     UCGDBMIParser::Escape(executablePath) + "\"");
    if (result.IsError()) {
        Terminate();
        return false;
    }
    
    // Load core
    result = SendCommand("-target-select core \"" + 
                         UCGDBMIParser::Escape(corePath) + "\"");
    if (result.IsError()) {
        Terminate();
        if (onError) onError("Failed to load core: " + result.GetError());
        return false;
    }
    
    SetState(DebugSessionState::Paused);
    sessionActive = true;
    
    return true;
}

bool UCGDBPlugin::Detach() {
    if (!IsSessionActive()) return true;
    
    GDBMIRecord result = SendCommand("-target-detach");
    
    Cleanup();
    SetState(DebugSessionState::Inactive);
    
    return result.IsSuccess();
}

bool UCGDBPlugin::Terminate() {
    if (state_ == DebugSessionState::Inactive) {
        return true;
    }
    
    SetState(DebugSessionState::Stopping);
    
    // Send kill command
    if (process_ && process_->IsRunning()) {
        SendCommandNoWait("-exec-abort");
        SendCommandNoWait("-gdb-exit");
    }
    
    Cleanup();
    SetState(DebugSessionState::Terminated);
    
    return true;
}

DebugSessionState UCGDBPlugin::GetSessionState() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return state_;
}

bool UCGDBPlugin::IsSessionActive() const {
    return sessionActive;
}

// ============================================================================
// EXECUTION CONTROL
// ============================================================================

bool UCGDBPlugin::Continue() {
    if (state_ != DebugSessionState::Paused) return false;
    DropRunToCursorBreakpoint();
    GDBMIRecord result = SendCommand("-exec-continue");
    if (result.IsSuccess() || result.resultClass == GDBMIResultClass::Running) {
        SetState(DebugSessionState::Running);
        if (onTargetContinue) onTargetContinue();
        return true;
    }
    return false;
}

bool UCGDBPlugin::Pause() {
    if (state_ != DebugSessionState::Running) return false;
    
    GDBMIRecord result = SendCommand("-exec-interrupt");
    return result.IsSuccess();
}

bool UCGDBPlugin::StepOver() {
    if (state_ != DebugSessionState::Paused) return false;
    DropRunToCursorBreakpoint();
    SetState(DebugSessionState::Stepping);
    GDBMIRecord result = SendCommand("-exec-next");
    return result.IsSuccess() || result.resultClass == GDBMIResultClass::Running;
}

bool UCGDBPlugin::StepInto() {
    if (state_ != DebugSessionState::Paused) return false;
    DropRunToCursorBreakpoint();
    SetState(DebugSessionState::Stepping);
    GDBMIRecord result = SendCommand("-exec-step");
    return result.IsSuccess() || result.resultClass == GDBMIResultClass::Running;
}

bool UCGDBPlugin::StepOut() {
    if (state_ != DebugSessionState::Paused) return false;
    DropRunToCursorBreakpoint();
    SetState(DebugSessionState::Stepping);
    GDBMIRecord result = SendCommand("-exec-finish");
    return result.IsSuccess() || result.resultClass == GDBMIResultClass::Running;
}

bool UCGDBPlugin::StepTo(const std::string& file, int line) {
    return RunToCursor(file, line);
}

bool UCGDBPlugin::RunToCursor(const std::string& file, int line) {
    if (state_ != DebugSessionState::Paused) return false;
    DropRunToCursorBreakpoint();

    // A one-shot breakpoint, by basename like AddBreakpoint (a full path may
    // not match the one in the debug info), then continue.
    size_t slash = file.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? file : file.substr(slash + 1);
    if (base.empty()) base = file;
    std::string location = "\"" + UCGDBMIParser::Escape(base + ":" + std::to_string(line)) + "\"";
    GDBMIRecord bpResult = SendCommand("-break-insert -t " + location);
    if (bpResult.IsError()) return false;
    auto bkpt = bpResult.results.find("bkpt");
    if (bkpt != bpResult.results.end() && bkpt->second.IsTuple()) {
        auto num = bkpt->second.tupleValue.find("number");
        if (num != bkpt->second.tupleValue.end()) runToCursorBp_ = std::atoi(num->second.stringValue.c_str());
    }
    stoppedSinceRunToCursor_ = false;

    return Continue();
}

void UCGDBPlugin::DropRunToCursorBreakpoint() {
    // Only once the program has stopped since: until then it is the target of
    // a Run to Cursor in flight (RunToCursor's own Continue comes through here).
    if (runToCursorBp_ < 0 || !stoppedSinceRunToCursor_) return;
    // GDB has deleted it already if it was hit; then this is a harmless error.
    SendCommand(GDBMICommandBuilder::BreakDelete(runToCursorBp_));
    runToCursorBp_ = -1;
}

bool UCGDBPlugin::SetNextStatement(const std::string& file, int line) {
    if (state_ != DebugSessionState::Paused) return false;
    
    std::string location = file + ":" + std::to_string(line);
    GDBMIRecord result = SendCommand("-exec-jump \"" + 
                                     UCGDBMIParser::Escape(location) + "\"");
    return result.IsSuccess();
}

bool UCGDBPlugin::StepInstruction() {
    if (state_ != DebugSessionState::Paused) return false;
    DropRunToCursorBreakpoint();
    SetState(DebugSessionState::Stepping);
    GDBMIRecord result = SendCommand("-exec-step-instruction");
    return result.IsSuccess() || result.resultClass == GDBMIResultClass::Running;
}

bool UCGDBPlugin::StepIntoInstruction() {
    return StepInstruction();
}

// ============================================================================
// STATE MANAGEMENT
// ============================================================================

void UCGDBPlugin::SetState(DebugSessionState newState) {
    DebugSessionState oldState;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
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

void UCGDBPlugin::Cleanup() {
    stopOutputThread_ = true;
    
    if (outputThread_.joinable()) {
        outputThread_.join();
    }
    
    if (process_) {
        process_->Stop();
        process_.reset();
    }
    
    // Clear state. Reset the breakpoint-id counter too: a fresh GDB process
    // restarts its breakpoint numbering at 1, so the plugin id must follow suit.
    breakpoints_.clear();
    nextBreakpointId_ = 1;
    watchpoints_.clear();
    variableObjects_.clear();
    pendingCommands_.clear();
    
    sessionActive = false;
}

int UCGDBPlugin::GetNextToken() {
    return nextToken_++;
}

} // namespace CoderBox
} // namespace UltraCanvas
