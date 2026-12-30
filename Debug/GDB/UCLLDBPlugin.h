// Apps/IDE/Debug/LLDB/UCLLDBPlugin.h
// LLDB Debugger Plugin for ULTRA IDE
// Version: 2.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / ULTRA IDE
#pragma once

#include "../Core/IUCDebuggerPlugin.h"
#include "../../Build/UCProcess.h"
#include <thread>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>

namespace UltraCanvas {
namespace CoderBox {

/**
 * @brief LLDB plugin configuration
 */
struct LLDBPluginConfig {
    std::string lldbPath;                   // Custom LLDB path
    std::vector<std::string> lldbArgs;      // Additional LLDB arguments
    int commandTimeout = 5000;              // Command timeout (ms)
    
    static LLDBPluginConfig Default();
};

/**
 * @brief LLDB debugger plugin implementation
 * 
 * Implements IUCDebuggerPlugin for LLVM Debugger (LLDB).
 * Uses LLDB's command-line interface for debugging operations.
 */
class UCLLDBPlugin : public IUCDebuggerPlugin {
public:
    UCLLDBPlugin();
    explicit UCLLDBPlugin(const LLDBPluginConfig& config);
    ~UCLLDBPlugin() override;
    
    // Plugin identification
    std::string GetPluginName() const override;
    std::string GetPluginVersion() const override;
    DebuggerType GetDebuggerType() const override;
    std::string GetDebuggerName() const override;
    
    // Debugger detection
    bool IsAvailable() override;
    std::string GetDebuggerPath() override;
    void SetDebuggerPath(const std::string& path) override;
    std::string GetDebuggerVersion() override;
    std::vector<std::string> GetSupportedExtensions() const override;
    
    // Session control
    bool Launch(const DebugLaunchConfig& config) override;
    bool Attach(int pid) override;
    bool AttachByName(const std::string& processName) override;
    bool ConnectRemote(const std::string& host, int port) override;
    bool LoadCoreDump(const std::string& corePath, const std::string& executablePath) override;
    bool Detach() override;
    bool Terminate() override;
    DebugSessionState GetSessionState() const override;
    bool IsSessionActive() const override;
    
    // Execution control
    bool Continue() override;
    bool Pause() override;
    bool StepOver() override;
    bool StepInto() override;
    bool StepOut() override;
    bool StepTo(const std::string& file, int line) override;
    bool RunToCursor(const std::string& file, int line) override;
    bool SetNextStatement(const std::string& file, int line) override;
    bool StepInstruction() override;
    bool StepIntoInstruction() override;
    
    // Breakpoints
    Breakpoint AddBreakpoint(const std::string& file, int line) override;
    Breakpoint AddFunctionBreakpoint(const std::string& functionName) override;
    Breakpoint AddConditionalBreakpoint(const std::string& file, int line,
                                         const std::string& condition) override;
    Breakpoint AddAddressBreakpoint(uint64_t address) override;
    Breakpoint AddLogpoint(const std::string& file, int line,
                           const std::string& logMessage) override;
    bool RemoveBreakpoint(int breakpointId) override;
    bool SetBreakpointEnabled(int breakpointId, bool enabled) override;
    bool SetBreakpointCondition(int breakpointId, const std::string& condition) override;
    bool SetBreakpointIgnoreCount(int breakpointId, int count) override;
    std::vector<Breakpoint> GetBreakpoints() const override;
    Breakpoint GetBreakpoint(int breakpointId) const override;
    
    // Watchpoints
    Watchpoint AddWatchpoint(const std::string& expression,
                             WatchpointAccess access = WatchpointAccess::Write) override;
    bool RemoveWatchpoint(int watchpointId) override;
    std::vector<Watchpoint> GetWatchpoints() const override;
    
    // Threads
    std::vector<ThreadInfo> GetThreads() override;
    ThreadInfo GetCurrentThread() override;
    bool SwitchThread(int threadId) override;
    
    // Stack
    std::vector<StackFrame> GetCallStack(int maxFrames = 100) override;
    std::vector<StackFrame> GetCallStack(int threadId, int maxFrames) override;
    bool SwitchFrame(int frameLevel) override;
    StackFrame GetCurrentFrame() override;
    
    // Variables
    std::vector<Variable> GetLocals() override;
    std::vector<Variable> GetArguments() override;
    std::vector<Variable> GetGlobals() override;
    EvaluationResult Evaluate(const std::string& expression) override;
    EvaluationResult Evaluate(const std::string& expression, EvaluationContext context) override;
    bool SetVariable(const std::string& name, const std::string& value) override;
    std::vector<Variable> ExpandVariable(int variablesReference) override;
    
    // Registers
    std::vector<Register> GetRegisters() override;
    std::vector<Register> GetRegisters(RegisterCategory category) override;
    bool SetRegister(const std::string& name, const std::string& value) override;
    
    // Memory
    MemoryRegion ReadMemory(uint64_t address, size_t size) override;
    bool WriteMemory(uint64_t address, const std::vector<uint8_t>& data) override;
    
    // Disassembly
    std::vector<DisassemblyLine> GetDisassembly(uint64_t address, int instructionCount) override;
    std::vector<DisassemblyLine> GetFunctionDisassembly(const std::string& functionName) override;
    
    // Modules
    std::vector<ModuleInfo> GetModules() override;
    
    // Completions
    std::vector<DebugCompletionItem> GetCompletions(const std::string& text, int column) override;
    
    void ResetVariableObjects() override;

private:
    // ----- lldb, and what it says -----
    // lldb's command line on pipes: it echoes each command it reads, and
    // prints its prompt only once the next command comes - so a command's
    // answer is what comes before the echo of a marker sent after it (an
    // unknown command, "coderbox-done-<n>-end"). Not while the program runs:
    // then lldb hands what it reads to the program. "Process <n> stopped"
    // starts the report of a stop, which a marker ends; the stop is
    // announced from the event thread, where a handler may send commands.
    // lldb with lldbArgs and @p args, its error output with its output (a
    // command's "error: ..." is part of its answer): false when it did not start
    bool StartLLDB(const std::vector<std::string>& args);
    bool Configure();                       // the formats CoderBox reads
    // A command whose answer comes before the next prompt: its lines
    // (without the echo); "" for the marker alone. ok: the marker came
    std::string SendCommand(const std::string& command, int timeoutMs = 10000, bool* ok = nullptr);
    // A command that lets the program run (process launch, continue, the
    // steps): its end, a stop or the exit, comes later. False when lldb
    // answered with an error instead
    bool RunCommand(const std::string& command, DebugSessionState whileRunning, int waitMs = 0);
    bool WriteLine(const std::string& line);
    void ReaderLoop();
    void HandleLine(const std::string& line);
    void FinishStopReport();                // on the event thread
    void PostEvent(std::function<void()> event);
    void EventLoop();
    void SetState(DebugSessionState newState);
    void Cleanup();
    bool CanStartSession() const;
    Breakpoint SetBreakpoint(Breakpoint bp, const std::string& command);
    int NewVariableReference(bool expression, const std::string& root, std::vector<int> path);
    std::vector<Variable> FrameVariables(const std::string& options);

    LLDBPluginConfig config_;
    std::string lldbPath_;
    std::string lldbVersion_;
    bool available_ = false;
    
    DebugSessionState state_ = DebugSessionState::Inactive;
    std::atomic<int> currentThreadId_{1};
    std::atomic<int> currentFrameLevel_{0};
    
    std::map<int, Breakpoint> breakpoints_;     // by lldb's number
    std::map<int, Watchpoint> watchpoints_;
    int nextBreakpointId_ = 1;
    int nextWatchpointId_ = 1;
    std::atomic<int> entryBreakpoint_{-1};      // stop on entry's, at main
    
    // lldb, and the pipes to and from it (on every platform)
    PipedProcess process_;
    // The program lldb runs (its process ID, as lldb prints it), for Pause
    // on Windows: 0 when none is known
    std::atomic<long long> targetPid_{0};
    void NoteTargetPid(const std::string& output);
    std::thread readerThread_;
    std::mutex writeMutex_;                 // a line at a time
    std::mutex commandMutex_;               // a command at a time
    // What the reader hands over, under replyMutex_
    std::mutex replyMutex_;
    std::condition_variable replied_;
    std::string awaitedMarker_;             // "" once it has come
    std::string pendingCommand_;            // its echo is left out
    bool firstReplyLine_ = false;
    std::vector<std::string> reply_;
    bool collectingStop_ = false;           // "Process <n> stopped" until the marker
    std::vector<std::string> stopReport_;
    std::string pendingEcho_;               // a RunCommand's, left out
    bool awaitingStart_ = false;            // a RunCommand: nothing back yet
    std::string startError_;                // its "error: ..." instead
    bool lldbGone_ = false;
    std::atomic<bool> stopReading_{false};  // Cleanup: the reader ends
    std::atomic<int> markers_{0};
    std::atomic<bool> pauseRequested_{false};
    // The events, in order, on a thread of their own
    std::thread eventThread_;
    std::mutex eventMutex_;
    std::condition_variable eventReady_;
    std::deque<std::function<void()>> events_;
    bool stopEvents_ = false;
    // Variables that open (variablesReference): the frame variable or the
    // expression result they hang from, and the path of child indices down
    // from it. Gone at the next stop
    struct VariableReference {
        bool expression = false;
        std::string root;
        std::vector<int> path;
    };
    std::mutex variablesMutex_;
    std::map<int, VariableReference> variableReferences_;
    int nextVariableReference_ = 1;
    mutable std::mutex mutex_;              // state_
};

// What lldb prints, read (UCLLDBPlugin.cpp; the tests read it too)
namespace LLDBOutput {
// "(type) name = value", indented two spaces a level; "{...}" after the
// value: it has children, not shown; " {" at the end: they follow, to "}"
struct ValueLine {
    int depth = 0;
    std::string type, name, value;
    bool hasChildren = false;
    bool opens = false;
};
bool ParseValueLine(const std::string& line, ValueLine& out);
// The values in lldb's answer, each child after its parent
std::vector<ValueLine> ParseValues(const std::string& text);
// The children of the value at @p path (child indices, from the first
// value at depth 0); false when there is none there
bool ChildrenAt(const std::vector<ValueLine>& values, const std::vector<int>& path,
                std::vector<ValueLine>& children);
Variable ToVariable(const ValueLine& value);
// The frame and thread lines of the formats CoderBox sets (frame-format,
// thread-format, thread-stop-format) and of lldb's own
bool ParseFrameLine(const std::string& line, StackFrame& frame);
bool ParseThreadLine(const std::string& line, ThreadInfo& thread, std::string& stopReason);
StopReason StopReasonOf(const std::string& stopReason, bool pauseRequested);
// "Breakpoint 3: ..." -> 3; -1 without
int BreakpointNumber(const std::string& text);
// "error: <user expression 0>:1:1: use of ..." -> "use of ..."; "" without
std::string ErrorOf(const std::string& text);
} // namespace LLDBOutput

// Helper functions
std::string FindLLDBExecutable();
std::string GetLLDBVersion(const std::string& lldbPath);

} // namespace CoderBox
} // namespace UltraCanvas
