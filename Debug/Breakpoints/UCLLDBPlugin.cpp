// Apps/IDE/Debug/LLDB/UCLLDBPlugin.cpp
// LLDB Debugger Plugin Implementation for ULTRA IDE
// Version: 2.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / ULTRA IDE
//
// lldb's command line, on pipes (UCLLDBPlugin.h says how its answers are
// told apart). What CoderBox reads back - the stop, the call stack, the
// threads - lldb prints in formats CoderBox sets (Configure); values as
// "frame variable --show-types" prints them. Checked with lldb 18.

#include "../GDB/UCLLDBPlugin.h"   // the header is in GDB/
#include "../../Build/UCPathUtf8.h"
#include <filesystem>
#include <iostream>
#include <sstream>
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

bool EndsWith(const std::string& text, const std::string& end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

std::string Trimmed(std::string text) {
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.pop_back();
    size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
    return text.substr(start);
}

std::vector<std::string> SplitTabs(const std::string& text) {
    std::vector<std::string> fields;
    size_t start = 0;
    for (;;) {
        const size_t tab = text.find('\t', start);
        fields.push_back(text.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
        if (tab == std::string::npos) break;
        start = tab + 1;
    }
    return fields;
}

int ToInt(const std::string& text, int otherwise = 0) {
    try {
        return std::stoi(text);
    } catch (...) {
        return otherwise;
    }
}

uint64_t ToAddress(const std::string& text) {
    try {
        return std::stoull(text, nullptr, 16);
    } catch (...) {
        return 0;
    }
}

// "Process 1234 stopped", "... launched: '...'", "... exited with status = 0 (0x0)"
const std::regex& ProcessLine() {
    static const std::regex line(R"(Process (\d+) (launched|stopped|resuming|attached|exited with status = (-?\d+)))");
    return line;
}

const char* const kMarker = "coderbox-done-";
} // namespace

// ============================================================================
// WHAT LLDB PRINTS
// ============================================================================

namespace LLDBOutput {

bool ParseValueLine(const std::string& line, ValueLine& out) {
    size_t at = 0;
    while (at < line.size() && line[at] == ' ') ++at;
    if (at >= line.size() || line[at] != '(') return false;
    out = ValueLine{};
    out.depth = static_cast<int>(at / 2);
    // The type, in parentheses that may hold others: "(int (*)(int))"
    int open = 0;
    size_t typeEnd = std::string::npos;
    for (size_t i = at; i < line.size(); ++i) {
        if (line[i] == '(') {
            ++open;
        } else if (line[i] == ')' && --open == 0) {
            typeEnd = i;
            break;
        }
    }
    if (typeEnd == std::string::npos || typeEnd + 1 >= line.size() || line[typeEnd + 1] != ' ') return false;
    out.type = line.substr(at + 1, typeEnd - at - 1);
    const size_t nameStart = typeEnd + 2;
    const size_t equals = line.find(" =", nameStart);
    if (equals == std::string::npos || equals == nameStart) return false;
    out.name = line.substr(nameStart, equals - nameStart);
    std::string rest = line.substr(equals + 2);
    if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
    while (!rest.empty() && rest.back() == '\r') rest.pop_back();
    if (EndsWith(rest, "{...}")) {
        out.hasChildren = true;
        rest.erase(rest.size() - 5);
    } else if (rest == "{" || EndsWith(rest, " {")) {
        out.hasChildren = out.opens = true;
        rest.erase(rest.size() - 1);
    }
    rest = Trimmed(rest);
    if (out.opens && !rest.empty() && rest.back() == ':') rest.pop_back();   // a reference: "0x7ffe...: {"
    out.value = rest;
    // A C string's characters are not worth opening
    if (out.hasChildren && !out.opens && (EndsWith(out.type, "char *") || EndsWith(out.type, "char*"))) {
        out.hasChildren = false;
    }
    return true;
}

std::vector<ValueLine> ParseValues(const std::string& text) {
    std::vector<ValueLine> values;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        ValueLine value;
        if (ParseValueLine(line, value)) values.push_back(value);
    }
    return values;
}

bool ChildrenAt(const std::vector<ValueLine>& values, const std::vector<int>& path,
                std::vector<ValueLine>& children) {
    children.clear();
    size_t node = values.size();
    for (size_t i = 0; i < values.size(); ++i) {
        if (values[i].depth == 0) {
            node = i;
            break;
        }
    }
    if (node == values.size()) return false;
    // Down the path: the n-th value one level below, before the next at this level
    for (int index : path) {
        const int depth = values[node].depth + 1;
        int seen = 0;
        size_t found = values.size();
        for (size_t i = node + 1; i < values.size() && values[i].depth >= depth; ++i) {
            if (values[i].depth == depth && seen++ == index) {
                found = i;
                break;
            }
        }
        if (found == values.size()) return false;
        node = found;
    }
    const int depth = values[node].depth + 1;
    for (size_t i = node + 1; i < values.size() && values[i].depth >= depth; ++i) {
        if (values[i].depth == depth) children.push_back(values[i]);
    }
    return true;
}

Variable ToVariable(const ValueLine& value) {
    Variable variable;
    variable.name = value.name;
    variable.type = value.type;
    variable.value = value.value.empty() && value.hasChildren ? "{...}" : value.value;
    variable.hasChildren = value.hasChildren;
    variable.isPointer = EndsWith(value.type, "*");
    variable.isReference = EndsWith(value.type, "&");
    variable.category = variable.isPointer ? VariableCategory::Pointer
                      : variable.isReference ? VariableCategory::Reference
                      : value.hasChildren ? VariableCategory::Struct
                      : VariableCategory::Primitive;
    return variable;
}

// "ns::f(int, char)" -> "ns::f": lldb's name without arguments has them
// still for a function in an anonymous namespace (lldb 18). Not
// "operator()", which ends in parentheses of its own
std::string WithoutArguments(const std::string& function) {
    if (function.empty() || function.back() != ')') return function;
    int depth = 0;
    for (size_t i = function.size(); i-- > 0;) {
        if (function[i] == ')') {
            ++depth;
        } else if (function[i] == '(' && --depth == 0) {
            const std::string before = function.substr(0, i);
            if (before.empty() || EndsWith(before, "operator")) return function;
            return before;
        }
    }
    return function;
}

bool ParseFrameLine(const std::string& line, StackFrame& frame) {
    const size_t at = line.find("@@F\t");
    if (at != std::string::npos) {
        // index, pc, function, file, line, module (Configure's frame-format)
        const auto fields = SplitTabs(line.substr(at + 4));
        if (fields.size() < 6) return false;
        frame = StackFrame{};
        frame.level = ToInt(fields[0], -1);
        frame.address = ToAddress(fields[1]);
        frame.functionName = WithoutArguments(fields[2]);
        frame.fullName = fields[2];
        frame.location.filePath = fields[3];
        frame.location.line = ToInt(fields[4]);
        frame.moduleName = Trimmed(fields[5]);
        frame.hasDebugInfo = !frame.location.filePath.empty() && frame.location.line > 0;
        return frame.level >= 0;
    }
    // lldb's own: "frame #0: 0x0000000100003f40 prog`main at main.c:5:3"
    static const std::regex own(R"(frame #(\d+): (0x[0-9a-fA-F]+)(?: ([^`\s]+)`(.+?))?(?: at (.+?):(\d+)(?::\d+)?)?\s*$)");
    std::smatch match;
    if (!std::regex_search(line, match, own)) return false;
    frame = StackFrame{};
    frame.level = ToInt(match[1].str(), -1);
    frame.address = ToAddress(match[2].str());
    frame.moduleName = match[3].str();
    const std::string function = match[4].str();
    frame.functionName = WithoutArguments(function);
    frame.fullName = function;
    frame.location.filePath = match[5].str();
    frame.location.line = ToInt(match[6].str());
    frame.hasDebugInfo = !frame.location.filePath.empty() && frame.location.line > 0;
    return frame.level >= 0;
}

bool ParseThreadLine(const std::string& line, ThreadInfo& thread, std::string& stopReason) {
    const size_t at = line.find("@@T\t");
    const bool current = Trimmed(line).rfind("*", 0) == 0;
    if (at != std::string::npos) {
        // index, id, stop reason[, name] (thread-stop-format; thread-format)
        const auto fields = SplitTabs(line.substr(at + 4));
        if (fields.size() < 3) return false;
        thread = ThreadInfo{};
        thread.id = ToInt(fields[0], -1);
        thread.systemId = static_cast<int>(ToAddress(fields[1]));
        stopReason = Trimmed(fields[2]);
        if (fields.size() > 3) thread.name = Trimmed(fields[3]);
        thread.isCurrent = current;
        thread.state = DebugSessionState::Paused;
        thread.stopReason = StopReasonOf(stopReason, false);
        return thread.id >= 0;
    }
    // lldb's own: "* thread #1, name = 'prog', stop reason = breakpoint 1.1"
    static const std::regex own(R"(thread #(\d+)(?:, tid = (0x[0-9a-fA-F]+))?(?:.*?, name = '([^']*)')?(?:.*?stop reason = (.*))?$)");
    std::smatch match;
    if (!std::regex_search(line, match, own)) return false;
    thread = ThreadInfo{};
    thread.id = ToInt(match[1].str(), -1);
    thread.systemId = static_cast<int>(ToAddress(match[2].str()));
    thread.name = match[3].str();
    stopReason = Trimmed(match[4].str());
    thread.isCurrent = current;
    thread.state = DebugSessionState::Paused;
    thread.stopReason = StopReasonOf(stopReason, false);
    return thread.id >= 0;
}

StopReason StopReasonOf(const std::string& stopReason, bool pauseRequested) {
    auto starts = [&](const char* text) { return stopReason.rfind(text, 0) == 0; };
    if (starts("breakpoint")) return StopReason::Breakpoint;
    if (starts("watchpoint")) return StopReason::Watchpoint;
    if (starts("step out")) return StopReason::FunctionFinished;
    if (starts("step") || starts("instruction step") || starts("trace") || starts("plan complete")) {
        return StopReason::Step;
    }
    // What a Pause stops the program with: SIGSTOP on POSIX, a break-in
    // (an exception, 0x80000003) on Windows
    if (pauseRequested && (starts("signal SIGSTOP") || starts("signal SIGINT") || starts("Exception") ||
                           starts("exception"))) {
        return StopReason::UserRequest;
    }
    if (starts("signal")) return StopReason::Signal;
    if (starts("exception") || starts("Exception") || starts("EXC_")) return StopReason::Exception;
    if (starts("exec")) return StopReason::Exec;
    if (starts("fork") || starts("vfork")) return StopReason::Fork;
    return StopReason::UnknownStop;
}

int BreakpointNumber(const std::string& text) {
    static const std::regex number(R"((?:^|\n)Breakpoint (\d+):)");
    std::smatch match;
    if (!std::regex_search(text, match, number)) return -1;
    return ToInt(match[1].str(), -1);
}

std::string ErrorOf(const std::string& text) {
    const size_t at = text.find("error: ");
    if (at == std::string::npos) return "";
    std::string message = text.substr(at + 7);
    message = message.substr(0, message.find('\n'));
    static const std::regex where(R"(^<user expression \d+>:\d+:\d+: )");
    return std::regex_replace(message, where, "");
}

} // namespace LLDBOutput

// ============================================================================
// CONFIGURATION
// ============================================================================

LLDBPluginConfig LLDBPluginConfig::Default() {
    LLDBPluginConfig config;
    config.commandTimeout = 10000;
    return config;
}

// ============================================================================
// CONSTRUCTOR / DESTRUCTOR
// ============================================================================

UCLLDBPlugin::UCLLDBPlugin() : UCLLDBPlugin(LLDBPluginConfig::Default()) {}

UCLLDBPlugin::UCLLDBPlugin(const LLDBPluginConfig& config) : config_(config) {
    if (config_.commandTimeout <= 0) config_.commandTimeout = 10000;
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
    onStateChange = nullptr;
    onTargetStop = nullptr;
    onBreakpointHit = nullptr;
    onOutput = nullptr;
    onProgramOutput = nullptr;
    onError = nullptr;
    Terminate();
    Cleanup();
}

// ============================================================================
// PLUGIN IDENTIFICATION
// ============================================================================

std::string UCLLDBPlugin::GetPluginName() const { return "LLDB Debugger Plugin"; }
std::string UCLLDBPlugin::GetPluginVersion() const { return "2.0.0"; }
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

bool UCLLDBPlugin::CanStartSession() const {
    const DebugSessionState state = GetSessionState();
    return state != DebugSessionState::Starting && state != DebugSessionState::Stopping && !IsSessionActive();
}

bool UCLLDBPlugin::Configure() {
    // No source lines with a stop, which CoderBox shows itself; the frame
    // and thread lines in fields, a tab apart; no question before kill or quit
    static const char* const settings[] = {
        "settings set auto-confirm true",
        "settings set stop-line-count-before 0",
        "settings set stop-line-count-after 0",
        "settings set stop-disassembly-display never",
        "settings set frame-format \"@@F\\t${frame.index}\\t${frame.pc}\\t${function.name-without-args}\\t"
        "${line.file.fullpath}\\t${line.number}\\t${module.file.basename}\\n\"",
        "settings set thread-format \"@@T\\t${thread.index}\\t${thread.id}\\t${thread.stop-reason}\\t${thread.name}\\n\"",
        "settings set thread-stop-format \"@@T\\t${thread.index}\\t${thread.id}\\t${thread.stop-reason}\\n\"",
        "settings set target.max-children-count 200",
    };
    for (const char* setting : settings) {
        bool ok = false;
        SendCommand(setting, config_.commandTimeout, &ok);
        if (!ok) return false;   // lldb does not answer
    }
    return true;
}

bool UCLLDBPlugin::Launch(const DebugLaunchConfig& config) {
    if (!CanStartSession()) return false;
    if (!available_) {
        if (onError) onError("LLDB not available");
        return false;
    }
    Cleanup();   // a session before this one's
    SetState(DebugSessionState::Starting);

    auto fail = [this](const std::string& why) {
        if (onError) onError(why);
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    };
    if (!StartLLDB({})) return fail("Failed to start LLDB");
    if (!Configure()) return fail("LLDB does not answer");

    // The program, loaded (a large one takes its time)
    const std::string loaded = SendCommand("file " + LLDBQuoted(config.executablePath), 60000);
    if (config.executablePath.empty() || loaded.find("error:") != std::string::npos) {
        const std::string why = LLDBOutput::ErrorOf(loaded);
        return fail("Failed to load executable" + (why.empty() ? std::string() : ": " + why));
    }

    // Its arguments, after "--": an argument such as "--verbose" is the
    // program's, not an option of settings set (which refused it)
    if (!config.arguments.empty()) {
        std::string args = "settings set -- target.run-args";
        for (const auto& arg : config.arguments) args += " " + LLDBQuoted(arg);
        SendCommand(args);
    }
    // Its environment: lldb's own (CoderBox's), with the configuration's
    if (!config.environment.empty()) {
        std::string variables = "settings set -- target.env-vars";
        for (const auto& [name, value] : config.environment) variables += " " + LLDBQuoted(name + "=" + value);
        SendCommand(variables);
    }

    // Stop on entry: at main, once
    entryBreakpoint_ = -1;
    if (config.stopOnEntry) {
        entryBreakpoint_ = LLDBOutput::BreakpointNumber(SendCommand("breakpoint set --one-shot true --name main"));
    }

    // The breakpoints, now the program is loaded but not yet running
    if (onBeforeRun) onBeforeRun();

    // Started in its folder: lldb has no setting for it, process launch has
    // --working-dir (the arguments and the environment reach the program
    // as they are, with no shell)
    std::string launch = "process launch";
    if (!config.workingDirectory.empty()) launch += " --working-dir " + LLDBQuoted(config.workingDirectory);
    if (!RunCommand(launch, DebugSessionState::Running, 30000)) {
        std::string why;
        {
            std::lock_guard<std::mutex> lock(replyMutex_);
            why = startError_;
        }
        return fail("Failed to run program" + (why.empty() ? std::string() : ": " + why));
    }
    return true;
}

bool UCLLDBPlugin::Attach(int pid) {
    if (!CanStartSession() || !available_) return false;
    Cleanup();
    SetState(DebugSessionState::Starting);
    if (!StartLLDB({}) || !Configure()) {
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start LLDB");
        return false;
    }
    // Attached, the program stops: its report is part of the answer
    const std::string result = SendCommand("process attach --pid " + std::to_string(pid), 30000);
    if (result.find("error:") != std::string::npos) {
        if (onError) onError("Failed to attach: " + LLDBOutput::ErrorOf(result));
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    targetPid_ = pid;
    SetState(DebugSessionState::Paused);
    return true;
}

bool UCLLDBPlugin::AttachByName(const std::string& processName) {
    if (!CanStartSession() || !available_) return false;
    Cleanup();
    SetState(DebugSessionState::Starting);
    if (!StartLLDB({}) || !Configure()) {
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start LLDB");
        return false;
    }
    const std::string result = SendCommand("process attach --name " + LLDBQuoted(processName), 30000);
    if (result.find("error:") != std::string::npos) {
        if (onError) onError("Failed to attach: " + LLDBOutput::ErrorOf(result));
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    NoteTargetPid(result);   // "Process 1234 stopped"
    SetState(DebugSessionState::Paused);
    return true;
}

bool UCLLDBPlugin::ConnectRemote(const std::string& host, int port) {
    if (!CanStartSession() || !available_) return false;
    Cleanup();
    SetState(DebugSessionState::Starting);
    if (!StartLLDB({}) || !Configure()) {
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    const std::string result = SendCommand("gdb-remote " + host + ":" + std::to_string(port), 30000);
    if (result.find("error:") != std::string::npos) {
        if (onError) onError("Failed to connect: " + LLDBOutput::ErrorOf(result));
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    SetState(DebugSessionState::Paused);
    return true;
}

bool UCLLDBPlugin::LoadCoreDump(const std::string& corePath, const std::string& executablePath) {
    if (!CanStartSession() || !available_) return false;
    Cleanup();
    SetState(DebugSessionState::Starting);
    if (!StartLLDB({}) || !Configure()) {
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        if (onError) onError("Failed to start LLDB");
        return false;
    }
    std::string command = "target create --core " + LLDBQuoted(corePath);
    if (!executablePath.empty()) command += " " + LLDBQuoted(executablePath);
    const std::string result = SendCommand(command, 60000);
    if (result.find("error:") != std::string::npos) {
        if (onError) onError("Failed to load the core dump: " + LLDBOutput::ErrorOf(result));
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    SetState(DebugSessionState::Paused);
    return true;
}

bool UCLLDBPlugin::Detach() {
    if (GetSessionState() == DebugSessionState::Running && Pause()) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (GetSessionState() == DebugSessionState::Running && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    SendCommand("process detach");
    WriteLine("quit");
    Cleanup();
    SetState(DebugSessionState::Inactive);
    return true;
}

bool UCLLDBPlugin::Terminate() {
    const DebugSessionState state = GetSessionState();
    if (state == DebugSessionState::Inactive) return true;

    // While the program runs, lldb hands what it reads to the program, as
    // its input: "process kill" would reach the program, not lldb. Stopped first.
    if ((state == DebugSessionState::Running || state == DebugSessionState::Stepping) && Pause()) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (GetSessionState() != DebugSessionState::Paused && GetSessionState() != DebugSessionState::Terminated &&
               std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    if (state != DebugSessionState::Terminated) SetState(DebugSessionState::Stopping);
    if (process_.IsRunning()) {
        SendCommand("process kill", 5000);
        WriteLine("quit");
    }
    Cleanup();
    SetState(DebugSessionState::Terminated);
    return true;
}

DebugSessionState UCLLDBPlugin::GetSessionState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

bool UCLLDBPlugin::IsSessionActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessionActive;
}

// ============================================================================
// EXECUTION CONTROL
// ============================================================================

bool UCLLDBPlugin::Continue() {
    return RunCommand("process continue", DebugSessionState::Running);
}

bool UCLLDBPlugin::Pause() {
    const DebugSessionState state = GetSessionState();
    if (state != DebugSessionState::Running && state != DebugSessionState::Stepping) return false;
    pauseRequested_ = true;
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
    return RunCommand("thread step-over", DebugSessionState::Stepping);
}

bool UCLLDBPlugin::StepInto() {
    return RunCommand("thread step-in", DebugSessionState::Stepping);
}

bool UCLLDBPlugin::StepOut() {
    return RunCommand("thread step-out", DebugSessionState::Stepping);
}

bool UCLLDBPlugin::StepTo(const std::string& file, int line) {
    return RunToCursor(file, line);
}

bool UCLLDBPlugin::RunToCursor(const std::string& file, int line) {
    if (GetSessionState() != DebugSessionState::Paused) return false;
    const std::string result = SendCommand("breakpoint set --one-shot true --file " + LLDBQuoted(file) +
                                           " --line " + std::to_string(line));
    if (LLDBOutput::BreakpointNumber(result) < 0) return false;
    return Continue();
}

bool UCLLDBPlugin::SetNextStatement(const std::string& file, int line) {
    if (GetSessionState() != DebugSessionState::Paused) return false;
    const std::string result = SendCommand("thread jump --file " + LLDBQuoted(file) + " --line " + std::to_string(line));
    return result.find("error:") == std::string::npos;
}

bool UCLLDBPlugin::StepInstruction() {
    return RunCommand("thread step-inst-over", DebugSessionState::Stepping);
}

bool UCLLDBPlugin::StepIntoInstruction() {
    return RunCommand("thread step-inst", DebugSessionState::Stepping);
}

// ============================================================================
// BREAKPOINTS
// ============================================================================

Breakpoint UCLLDBPlugin::SetBreakpoint(Breakpoint bp, const std::string& command) {
    bp.id = nextBreakpointId_++;
    const std::string result = SendCommand(command);
    bp.debuggerId = LLDBOutput::BreakpointNumber(result);
    if (bp.debuggerId < 0) {
        bp.state = BreakpointState::Invalid;
        bp.errorMessage = LLDBOutput::ErrorOf(result);
        return bp;
    }
    // "no locations (pending)": set, but nowhere yet - a library not loaded
    bp.verified = result.find("no locations") == std::string::npos;
    bp.state = bp.verified ? BreakpointState::Active : BreakpointState::Pending;
    breakpoints_[bp.debuggerId] = bp;   // by lldb's number, which the manager passes back
    return bp;
}

Breakpoint UCLLDBPlugin::AddBreakpoint(const std::string& file, int line) {
    Breakpoint bp;
    bp.location.filePath = file;
    bp.location.line = line;
    bp.type = BreakpointType::LineBreakpoint;
    return SetBreakpoint(bp, "breakpoint set --file " + LLDBQuoted(file) + " --line " + std::to_string(line));
}

Breakpoint UCLLDBPlugin::AddFunctionBreakpoint(const std::string& functionName) {
    Breakpoint bp;
    bp.functionName = functionName;
    bp.type = BreakpointType::FunctionBreakpoint;
    return SetBreakpoint(bp, "breakpoint set --name " + LLDBQuoted(functionName));
}

Breakpoint UCLLDBPlugin::AddConditionalBreakpoint(const std::string& file, int line,
                                                   const std::string& condition) {
    Breakpoint bp;
    bp.location.filePath = file;
    bp.location.line = line;
    bp.type = BreakpointType::ConditionalBreakpoint;
    bp.condition = condition;
    return SetBreakpoint(bp, "breakpoint set --file " + LLDBQuoted(file) + " --line " + std::to_string(line) +
                                 " --condition " + LLDBQuoted(condition));
}

Breakpoint UCLLDBPlugin::AddAddressBreakpoint(uint64_t address) {
    Breakpoint bp;
    bp.address = address;
    bp.type = BreakpointType::AddressBreakpoint;
    std::ostringstream cmd;
    cmd << "breakpoint set --address 0x" << std::hex << address;
    return SetBreakpoint(bp, cmd.str());
}

Breakpoint UCLLDBPlugin::AddLogpoint(const std::string& file, int line,
                                      const std::string& logMessage) {
    // A breakpoint that goes on by itself. lldb prints no text of its own
    // there without Python, which an lldb may lack: the message is kept
    // with the breakpoint, not printed by lldb
    Breakpoint bp;
    bp.location.filePath = file;
    bp.location.line = line;
    bp.type = BreakpointType::Logpoint;
    bp.logMessage = logMessage;
    return SetBreakpoint(bp, "breakpoint set --file " + LLDBQuoted(file) + " --line " + std::to_string(line) +
                                 " --auto-continue true");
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
    SendCommand((enabled ? "breakpoint enable " : "breakpoint disable ") + std::to_string(it->second.debuggerId));
    it->second.enabled = enabled;
    return true;
}

bool UCLLDBPlugin::SetBreakpointCondition(int breakpointId, const std::string& condition) {
    auto it = breakpoints_.find(breakpointId);
    if (it == breakpoints_.end()) return false;
    SendCommand("breakpoint modify --condition " + LLDBQuoted(condition) + " " + std::to_string(it->second.debuggerId));
    it->second.condition = condition;
    return true;
}

bool UCLLDBPlugin::SetBreakpointIgnoreCount(int breakpointId, int count) {
    auto it = breakpoints_.find(breakpointId);
    if (it == breakpoints_.end()) return false;
    SendCommand("breakpoint modify --ignore-count " + std::to_string(count) + " " +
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
    const char* kind = access == WatchpointAccess::Read        ? "read"
                     : access == WatchpointAccess::ReadWrite   ? "read_write"
                                                               : "write";
    const std::string result = SendCommand(std::string("watchpoint set expression --watch ") + kind + " -- " + expression);
    static const std::regex number(R"(Watchpoint created: Watchpoint (\d+))");
    std::smatch match;
    if (std::regex_search(result, match, number)) wp.debuggerId = ToInt(match[1].str(), -1);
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
    if (GetSessionState() != DebugSessionState::Paused) return threads;
    std::istringstream in(SendCommand("thread list"));
    std::string line;
    while (std::getline(in, line)) {
        ThreadInfo thread;
        std::string reason;
        if (LLDBOutput::ParseThreadLine(line, thread, reason)) threads.push_back(thread);
    }
    return threads;
}

ThreadInfo UCLLDBPlugin::GetCurrentThread() {
    auto threads = GetThreads();
    for (const auto& t : threads) if (t.isCurrent) return t;
    return threads.empty() ? ThreadInfo() : threads[0];
}

bool UCLLDBPlugin::SwitchThread(int threadId) {
    const std::string result = SendCommand("thread select " + std::to_string(threadId));
    if (result.find("error:") != std::string::npos) return false;
    currentThreadId_ = threadId;
    currentFrameLevel_ = 0;
    return true;
}

std::vector<StackFrame> UCLLDBPlugin::GetCallStack(int maxFrames) {
    return GetCallStack(currentThreadId_, maxFrames);
}

std::vector<StackFrame> UCLLDBPlugin::GetCallStack(int threadId, int maxFrames) {
    std::vector<StackFrame> frames;
    if (GetSessionState() != DebugSessionState::Paused) return frames;
    std::istringstream in(SendCommand("thread backtrace --count " + std::to_string(std::max(1, maxFrames)) + " " +
                                      std::to_string(threadId)));
    std::string line;
    while (std::getline(in, line)) {
        StackFrame frame;
        if (LLDBOutput::ParseFrameLine(line, frame)) {
            frame.threadId = threadId;
            frames.push_back(frame);
        }
    }
    return frames;
}

bool UCLLDBPlugin::SwitchFrame(int frameLevel) {
    const std::string result = SendCommand("frame select " + std::to_string(frameLevel));
    if (result.find("error:") != std::string::npos) return false;
    currentFrameLevel_ = frameLevel;
    return true;
}

StackFrame UCLLDBPlugin::GetCurrentFrame() {
    const auto frames = GetCallStack(currentFrameLevel_ + 1);
    for (const auto& frame : frames) {
        if (frame.level == currentFrameLevel_) return frame;
    }
    return frames.empty() ? StackFrame() : frames.back();
}

// ============================================================================
// VARIABLES
// ============================================================================

int UCLLDBPlugin::NewVariableReference(bool expression, const std::string& root, std::vector<int> path) {
    std::lock_guard<std::mutex> lock(variablesMutex_);
    const int reference = nextVariableReference_++;
    variableReferences_[reference] = VariableReference{expression, root, std::move(path)};
    return reference;
}

void UCLLDBPlugin::ResetVariableObjects() {
    std::lock_guard<std::mutex> lock(variablesMutex_);
    variableReferences_.clear();
}

std::vector<Variable> UCLLDBPlugin::FrameVariables(const std::string& options) {
    std::vector<Variable> variables;
    if (GetSessionState() != DebugSessionState::Paused) return variables;
    // One level: an aggregate's children are shown as "{...}", opened on
    // request (ExpandVariable)
    for (const auto& value : LLDBOutput::ParseValues(SendCommand("frame variable --show-types --depth 0 " + options))) {
        if (value.depth != 0) continue;
        Variable variable = LLDBOutput::ToVariable(value);
        variable.evaluateName = value.name;
        variable.frameLevel = currentFrameLevel_;
        variable.threadId = currentThreadId_;
        if (value.hasChildren) variable.variablesReference = NewVariableReference(false, value.name, {});
        variables.push_back(variable);
    }
    return variables;
}

std::vector<Variable> UCLLDBPlugin::GetLocals() {
    return FrameVariables("--no-args");
}

std::vector<Variable> UCLLDBPlugin::GetArguments() {
    return FrameVariables("--no-locals");
}

std::vector<Variable> UCLLDBPlugin::GetGlobals() {
    return FrameVariables("--no-args --no-locals --show-globals");
}

EvaluationResult UCLLDBPlugin::Evaluate(const std::string& expression) {
    return Evaluate(expression, EvaluationContext::Watch);
}

EvaluationResult UCLLDBPlugin::Evaluate(const std::string& expression, EvaluationContext context) {
    (void)context;
    EvaluationResult result;
    if (GetSessionState() != DebugSessionState::Paused) {
        result.errorMessage = "The program is not stopped";
        return result;
    }
    // "(int) $0 = 4": the result is kept as $0, which opens as a frame
    // variable does
    const std::string output = SendCommand("expression --show-types --depth 0 -- " + expression);
    const auto values = LLDBOutput::ParseValues(output);
    if (values.empty() || values.front().depth != 0) {
        result.success = false;
        result.errorMessage = LLDBOutput::ErrorOf(output);
        if (result.errorMessage.empty()) result.errorMessage = Trimmed(output);
        return result;
    }
    result.success = true;
    result.variable = LLDBOutput::ToVariable(values.front());
    result.variable.name = expression;
    result.variable.evaluateName = expression;
    if (values.front().hasChildren) {
        result.variable.variablesReference = NewVariableReference(true, values.front().name, {});
    }
    return result;
}

bool UCLLDBPlugin::SetVariable(const std::string& name, const std::string& value) {
    if (GetSessionState() != DebugSessionState::Paused) return false;
    const std::string result = SendCommand("expression -- " + name + " = " + value);
    return result.find("error:") == std::string::npos;
}

std::vector<Variable> UCLLDBPlugin::ExpandVariable(int variablesReference) {
    VariableReference reference;
    {
        std::lock_guard<std::mutex> lock(variablesMutex_);
        auto it = variableReferences_.find(variablesReference);
        if (it == variableReferences_.end()) return {};
        reference = it->second;
    }
    if (GetSessionState() != DebugSessionState::Paused) return {};
    // The value from its root, as deep as the path, pointers followed as
    // deep: lldb names a child as it shows it ("Base" for a base class,
    // "[0]" for an element of a std::vector), not always as it reads it
    // back - so the children are found by where they are, not by name
    const std::string depth = std::to_string(reference.path.size() + 1);
    const std::string command = (reference.expression ? "expression" : "frame variable") +
                                std::string(" --show-types --depth ") + depth + " --ptr-depth " + depth +
                                (reference.expression ? " -- " : " ") + reference.root;
    std::vector<LLDBOutput::ValueLine> children;
    if (!LLDBOutput::ChildrenAt(LLDBOutput::ParseValues(SendCommand(command)), reference.path, children)) return {};
    std::vector<Variable> variables;
    for (size_t i = 0; i < children.size(); ++i) {
        Variable variable = LLDBOutput::ToVariable(children[i]);
        variable.frameLevel = currentFrameLevel_;
        variable.threadId = currentThreadId_;
        if (children[i].hasChildren) {
            std::vector<int> path = reference.path;
            path.push_back(static_cast<int>(i));
            variable.variablesReference = NewVariableReference(reference.expression, reference.root, path);
        }
        variables.push_back(variable);
    }
    return variables;
}

// ============================================================================
// REGISTERS & MEMORY
// ============================================================================

std::vector<Register> UCLLDBPlugin::GetRegisters() {
    std::vector<Register> registers;
    if (GetSessionState() != DebugSessionState::Paused) return registers;
    // "       rax = 0x00007fffffffb150", maybe with what is there after it
    static const std::regex line(R"(^\s*([A-Za-z_][A-Za-z0-9_]*) = (\S+))");
    std::istringstream in(SendCommand("register read"));
    std::string text;
    int number = 0;
    while (std::getline(in, text)) {
        std::smatch match;
        if (!std::regex_search(text, match, line)) continue;
        Register reg;
        reg.name = match[1].str();
        reg.value = match[2].str();
        reg.number = number++;
        reg.category = RegisterCategory::General;
        registers.push_back(reg);
    }
    return registers;
}

std::vector<Register> UCLLDBPlugin::GetRegisters(RegisterCategory category) {
    (void)category;
    return GetRegisters();
}

bool UCLLDBPlugin::SetRegister(const std::string& name, const std::string& value) {
    if (GetSessionState() != DebugSessionState::Paused) return false;
    const std::string result = SendCommand("register write " + name + " " + value);
    return result.find("error:") == std::string::npos;
}

MemoryRegion UCLLDBPlugin::ReadMemory(uint64_t address, size_t size) {
    MemoryRegion region;
    region.address = address;
    region.size = size;
    if (GetSessionState() != DebugSessionState::Paused || size == 0) return region;
    // "0x7ffe...: 0x01 0x02 ...": the bytes after the colon
    std::ostringstream cmd;
    cmd << "memory read --format x --size 1 --count " << std::dec << size << " --force 0x" << std::hex << address;
    const std::string result = SendCommand(cmd.str());
    if (result.find("error:") != std::string::npos) {
        region.isReadable = false;
        region.errorMessage = LLDBOutput::ErrorOf(result);
        return region;
    }
    std::istringstream in(result);
    std::string text;
    while (std::getline(in, text)) {
        const size_t colon = text.find(": ");
        if (colon == std::string::npos) continue;
        std::istringstream bytes(text.substr(colon + 2));
        std::string byte;
        while (bytes >> byte && byte.rfind("0x", 0) == 0) {
            region.data.push_back(static_cast<uint8_t>(ToAddress(byte)));
        }
        region.formatted += text + "\n";
    }
    return region;
}

bool UCLLDBPlugin::WriteMemory(uint64_t address, const std::vector<uint8_t>& data) {
    if (GetSessionState() != DebugSessionState::Paused || data.empty()) return false;
    std::ostringstream cmd;
    cmd << "memory write --size 1 0x" << std::hex << address;
    for (uint8_t byte : data) cmd << " 0x" << static_cast<int>(byte);
    return SendCommand(cmd.str()).find("error:") == std::string::npos;
}

// ============================================================================
// DISASSEMBLY & MODULES
// ============================================================================

// Not read yet: the debug view does not ask for them
std::vector<DisassemblyLine> UCLLDBPlugin::GetDisassembly(uint64_t, int) { return {}; }
std::vector<DisassemblyLine> UCLLDBPlugin::GetFunctionDisassembly(const std::string&) { return {}; }
std::vector<ModuleInfo> UCLLDBPlugin::GetModules() { return {}; }
std::vector<DebugCompletionItem> UCLLDBPlugin::GetCompletions(const std::string&, int) { return {}; }

// ============================================================================
// LLDB, AND WHAT IT SAYS
// ============================================================================

bool UCLLDBPlugin::StartLLDB(const std::vector<std::string>& args) {
    process_.ClosePipes();   // a session before this one's
    // No .lldbinit (one that prints more at each stop would be read as the
    // stop), no colours
    std::vector<std::string> commandLine = {lldbPath_, "--no-lldbinit", "--no-use-colors"};
    commandLine.insert(commandLine.end(), config_.lldbArgs.begin(), config_.lldbArgs.end());
    commandLine.insert(commandLine.end(), args.begin(), args.end());
    {
        std::lock_guard<std::mutex> lock(replyMutex_);
        awaitedMarker_.clear();
        reply_.clear();
        collectingStop_ = false;
        stopReport_.clear();
        pendingEcho_.clear();
        awaitingStart_ = false;
        startError_.clear();
        lldbGone_ = false;
    }
    // Started as every program CoderBox talks to (PipedProcess): UTF-8 paths
    // on Windows too, and no console window there
    if (!process_.Start(commandLine, {}, PipedProcess::ErrorOutput::WithOutput)) return false;
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        stopEvents_ = false;
        events_.clear();
    }
    stopReading_ = false;
    readerThread_ = std::thread([this] { ReaderLoop(); });
    eventThread_ = std::thread([this] { EventLoop(); });
    return true;
}

bool UCLLDBPlugin::WriteLine(const std::string& line) {
    std::lock_guard<std::mutex> lock(writeMutex_);
    return process_.Write(line + "\n");
}

std::string UCLLDBPlugin::SendCommand(const std::string& command, int timeoutMs, bool* ok) {
    if (ok) *ok = false;
    std::lock_guard<std::mutex> commandLock(commandMutex_);
    const std::string marker = kMarker + std::to_string(++markers_) + "-end";
    {
        std::lock_guard<std::mutex> lock(replyMutex_);
        if (lldbGone_) return "";
        awaitedMarker_ = marker;
        pendingCommand_ = command;
        firstReplyLine_ = !command.empty();
        reply_.clear();
    }
    {
        // Both at once: lldb reads the marker once the command is done
        std::lock_guard<std::mutex> lock(writeMutex_);
        if ((!command.empty() && !process_.Write(command + "\n")) || !process_.Write(marker + "\n")) {
            std::lock_guard<std::mutex> replyLock(replyMutex_);
            awaitedMarker_.clear();
            return "";
        }
    }
    std::unique_lock<std::mutex> lock(replyMutex_);
    const bool came = replied_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                        [&] { return awaitedMarker_.empty() || lldbGone_; });
    if (ok) *ok = came && awaitedMarker_.empty() && !lldbGone_;
    awaitedMarker_.clear();   // late: its lines go as lldb's output
    std::string answer;
    for (const auto& line : reply_) answer += line + "\n";
    reply_.clear();
    return answer;
}

bool UCLLDBPlugin::RunCommand(const std::string& command, DebugSessionState whileRunning, int waitMs) {
    const DebugSessionState state = GetSessionState();
    const bool launching = command.rfind("process launch", 0) == 0;
    if (launching ? state != DebugSessionState::Starting : state != DebugSessionState::Paused) return false;
    std::lock_guard<std::mutex> commandLock(commandMutex_);
    {
        std::lock_guard<std::mutex> lock(replyMutex_);
        if (lldbGone_) return false;
        pendingEcho_ = command;
        awaitingStart_ = true;
        startError_.clear();
    }
    {
        std::lock_guard<std::mutex> variablesLock(variablesMutex_);
        variableReferences_.clear();
    }
    SetState(whileRunning);
    if (!WriteLine(command)) {
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    if (waitMs <= 0) return true;
    // A launch: what lldb says first - started, or why not
    std::unique_lock<std::mutex> lock(replyMutex_);
    replied_.wait_for(lock, std::chrono::milliseconds(waitMs), [&] { return !awaitingStart_ || lldbGone_; });
    return startError_.empty() && !lldbGone_ && !awaitingStart_;
}

void UCLLDBPlugin::ReaderLoop() {
    std::string partial;
    char buffer[4096];
    while (!stopReading_) {
        const int count = process_.ReadOutput(buffer, static_cast<int>(sizeof(buffer)), 200);
        if (count < 0) break;   // lldb has gone
        if (count == 0) {
            // A line the program has not ended yet ("Name: " and waiting):
            // shown while it runs
            if (!partial.empty() && GetSessionState() == DebugSessionState::Running && onProgramOutput &&
                partial.find("Process ") == std::string::npos) {
                bool ours;
                {
                    std::lock_guard<std::mutex> lock(replyMutex_);
                    ours = !awaitedMarker_.empty() || collectingStop_ || !pendingEcho_.empty();
                }
                if (!ours) {
                    onProgramOutput(partial);
                    partial.clear();
                }
            }
            continue;
        }
        partial.append(buffer, static_cast<size_t>(count));
        size_t newline;
        while ((newline = partial.find('\n')) != std::string::npos) {
            std::string line = partial.substr(0, newline);
            partial.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            HandleLine(line);
        }
    }
    if (!partial.empty()) HandleLine(partial);
    bool unexpected;
    {
        std::lock_guard<std::mutex> lock(replyMutex_);
        lldbGone_ = true;
        awaitingStart_ = false;
        const DebugSessionState state = GetSessionState();
        unexpected = !stopReading_ && state != DebugSessionState::Stopping && state != DebugSessionState::Terminated &&
                     state != DebugSessionState::Inactive && state != DebugSessionState::ErrorState;
    }
    replied_.notify_all();
    if (unexpected) {
        PostEvent([this] {
            if (onError) onError("LLDB has ended");
            SetState(DebugSessionState::Terminated);
        });
    }
}

void UCLLDBPlugin::HandleLine(const std::string& line) {
    // Lines with a marker: its echo (with lldb's prompt before it, maybe)
    // and its "error: '...' is not a valid command."
    if (line.find(kMarker) != std::string::npos) {
        bool done = false;
        {
            std::lock_guard<std::mutex> lock(replyMutex_);
            if (!awaitedMarker_.empty() && line.find(awaitedMarker_) != std::string::npos) {
                awaitedMarker_.clear();
                done = true;
            }
        }
        if (done) replied_.notify_all();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(replyMutex_);
        if (collectingStop_) {
            // A stop's report, which the marker the event thread sent ends
            stopReport_.push_back(line);
            return;
        }
        if (!awaitedMarker_.empty()) {
            // A command's answer, without its echo
            if (firstReplyLine_) {
                firstReplyLine_ = false;
                if (!pendingCommand_.empty() && EndsWith(line, pendingCommand_)) return;
            }
            reply_.push_back(line);
            return;
        }
        if (!pendingEcho_.empty() && EndsWith(line, pendingEcho_)) {
            pendingEcho_.clear();
            return;
        }
    }
    // What lldb says of the program, or the program itself
    std::smatch match;
    if (std::regex_search(line, match, ProcessLine())) {
        if (match.position(0) > 0 && onProgramOutput) {
            onProgramOutput(line.substr(0, static_cast<size_t>(match.position(0))) + "\n");   // its last line, unended
        }
        const std::string what = match[2].str();
        NoteTargetPid(line);
        {
            std::lock_guard<std::mutex> lock(replyMutex_);
            awaitingStart_ = false;
            pendingEcho_.clear();
            if (what == "stopped") {
                collectingStop_ = true;
                stopReport_.assign(1, line);
            }
        }
        replied_.notify_all();
        if (what == "stopped") {
            PostEvent([this] { FinishStopReport(); });
        } else if (what.rfind("exited", 0) == 0) {
            const int status = ToInt(match[3].str());
            PostEvent([this, status] {
                pauseRequested_ = false;
                SetState(DebugSessionState::Terminated);
                if (onTargetStop) onTargetStop(status == 0 ? StopReason::ExitNormal : StopReason::ExitError, {});
                WriteLine("quit");   // nothing left to look at
            });
        }
        if (onOutput) onOutput(line + "\n");
        return;
    }
    {
        // An error instead of a start: the command did nothing
        std::unique_lock<std::mutex> lock(replyMutex_);
        if (awaitingStart_ && line.rfind("error:", 0) == 0) {
            awaitingStart_ = false;
            pendingEcho_.clear();
            startError_ = LLDBOutput::ErrorOf(line);
            lock.unlock();
            replied_.notify_all();
            // A step that could not be: still stopped (a launch's own failure
            // is Launch's to report)
            if (GetSessionState() == DebugSessionState::Stepping || targetPid_ != 0) {
                SetState(DebugSessionState::Paused);
            }
            if (onOutput) onOutput(line + "\n");
            return;
        }
    }
    const DebugSessionState state = GetSessionState();
    if ((state == DebugSessionState::Running || state == DebugSessionState::Stepping) && onProgramOutput) {
        onProgramOutput(line + "\n");
    } else if (onOutput) {
        onOutput(line + "\n");
    }
}

void UCLLDBPlugin::FinishStopReport() {
    // The marker, sent now the program has stopped: once it comes, the
    // report before it is whole
    bool ok = false;
    SendCommand("", config_.commandTimeout, &ok);
    std::vector<std::string> report;
    {
        std::lock_guard<std::mutex> lock(replyMutex_);
        collectingStop_ = false;
        report.swap(stopReport_);
    }
    // The thread that stopped (lldb marks it "*"), its reason, and its frame
    ThreadInfo stopped;
    std::string reason;
    StackFrame frame;
    bool haveThread = false, haveFrame = false, frameOfCurrent = false;
    for (const auto& line : report) {
        ThreadInfo thread;
        std::string why;
        if (LLDBOutput::ParseThreadLine(line, thread, why)) {
            frameOfCurrent = !haveThread || thread.isCurrent;
            if (frameOfCurrent) {
                stopped = thread;
                reason = why;
                haveThread = true;
                haveFrame = false;
            }
            continue;
        }
        StackFrame f;
        if (frameOfCurrent && !haveFrame && LLDBOutput::ParseFrameLine(line, f)) {
            frame = f;
            haveFrame = true;
        }
    }
    if (haveThread) currentThreadId_ = stopped.id;
    currentFrameLevel_ = 0;
    {
        std::lock_guard<std::mutex> lock(variablesMutex_);
        variableReferences_.clear();
    }
    StopReason stopReason = LLDBOutput::StopReasonOf(reason, pauseRequested_.exchange(false));
    // Stop on entry's breakpoint, at main: the start, not one of the person's
    const int number = stopReason == StopReason::Breakpoint ? ToInt(reason.substr(reason.find(' ') + 1), -1) : -1;
    if (number >= 0 && number == entryBreakpoint_) {
        stopReason = StopReason::LocationReached;
        entryBreakpoint_ = -1;
    }
    SetState(DebugSessionState::Paused);
    if (number >= 0) {
        auto it = breakpoints_.find(number);
        if (it != breakpoints_.end()) {
            it->second.hitCount++;
            if (onBreakpointHit) onBreakpointHit(it->second);
        }
    }
    if (onTargetStop) onTargetStop(stopReason, frame.location);
}

void UCLLDBPlugin::PostEvent(std::function<void()> event) {
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        if (stopEvents_) return;
        events_.push_back(std::move(event));
    }
    eventReady_.notify_all();
}

void UCLLDBPlugin::EventLoop() {
    for (;;) {
        std::function<void()> event;
        {
            std::unique_lock<std::mutex> lock(eventMutex_);
            eventReady_.wait(lock, [this] { return stopEvents_ || !events_.empty(); });
            if (events_.empty()) return;   // ended, and nothing left
            event = std::move(events_.front());
            events_.pop_front();
        }
        event();
    }
}

void UCLLDBPlugin::NoteTargetPid(const std::string& output) {
    static const std::regex processLine(R"(Process (\d+) (launched|stopped|resuming|attached))");
    std::smatch match;
    if (std::regex_search(output, match, processLine)) {
        targetPid_ = std::stoll(match[1].str());
    }
}

void UCLLDBPlugin::SetState(DebugSessionState newState) {
    DebugSessionState oldState;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        oldState = state_;
        state_ = newState;
        sessionActive = (newState == DebugSessionState::Running ||
                         newState == DebugSessionState::Paused ||
                         newState == DebugSessionState::Stepping);
    }
    if (oldState != newState && onStateChange) {
        onStateChange(oldState, newState);
    }
}

void UCLLDBPlugin::Cleanup() {
    // lldb ends on "quit", or is ended; then its reader, then the events
    // left (run here, unless this is the event thread)
    if (process_.IsRunning()) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (process_.IsRunning() && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    // Ended on purpose, not "LLDB has ended" - and the reader stops even
    // when a program lldb started holds its output open
    stopReading_ = true;
    process_.Stop(500);
    if (readerThread_.joinable()) readerThread_.join();
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        stopEvents_ = true;
    }
    eventReady_.notify_all();
    if (eventThread_.joinable()) {
        if (eventThread_.get_id() == std::this_thread::get_id()) eventThread_.detach();
        else eventThread_.join();
    }
    process_.ClosePipes();

    targetPid_ = 0;
    breakpoints_.clear();
    nextBreakpointId_ = 1;  // fresh session restarts the debugger's breakpoint numbering
    watchpoints_.clear();
    entryBreakpoint_ = -1;
    pauseRequested_ = false;
    {
        std::lock_guard<std::mutex> lock(variablesMutex_);
        variableReferences_.clear();
    }
    std::lock_guard<std::mutex> lock(mutex_);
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
