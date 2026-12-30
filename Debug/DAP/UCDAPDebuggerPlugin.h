// Debug/DAP/UCDAPDebuggerPlugin.h
// A debugger that is a Debug Adapter Protocol program - lldb-dap, debugpy's
// adapter, or any other - driven through UCDAPClient, as the debug view
// drives gdb and LLDB (File > Configuration > Debugger: Debug adapter).
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox
#pragma once

#include "../Core/IUCDebuggerPlugin.h"
#include "UCDAPClient.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace UltraCanvas {
namespace CoderBox {

class UCDAPDebuggerPlugin : public IUCDebuggerPlugin {
public:
    UCDAPDebuggerPlugin();
    ~UCDAPDebuggerPlugin() override;

    std::string GetPluginName() const override { return "Debug Adapter Protocol Plugin"; }
    std::string GetPluginVersion() const override { return "1.0.0"; }
    DebuggerType GetDebuggerType() const override { return DebuggerType::CustomDebugger; }
    std::string GetDebuggerName() const override { return "Debug adapter"; }

    // The adapter: a program, found on the PATH or by its path. Its
    // arguments come with each launch (DebugLaunchConfig::debuggerArgs)
    bool IsAvailable() override;
    std::string GetDebuggerPath() override { return adapterPath_; }
    void SetDebuggerPath(const std::string& path) override { adapterPath_ = path; }
    std::string GetDebuggerVersion() override { return adapterName_; }
    std::vector<std::string> GetSupportedExtensions() const override { return {}; }

    bool Launch(const DebugLaunchConfig& config) override;
    bool Attach(int pid) override;
    bool AttachByName(const std::string&) override { return false; }
    bool ConnectRemote(const std::string&, int) override { return false; }
    bool LoadCoreDump(const std::string&, const std::string&) override { return false; }
    bool Detach() override;
    bool Terminate() override;
    DebugSessionState GetSessionState() const override;
    bool IsSessionActive() const override;

    bool Continue() override;
    bool Pause() override;
    bool StepOver() override;
    bool StepInto() override;
    bool StepOut() override;
    bool StepTo(const std::string& file, int line) override { return RunToCursor(file, line); }
    bool RunToCursor(const std::string& file, int line) override;
    bool SetNextStatement(const std::string&, int) override { return false; }
    bool StepInstruction() override;
    bool StepIntoInstruction() override;

    Breakpoint AddBreakpoint(const std::string& file, int line) override;
    Breakpoint AddFunctionBreakpoint(const std::string& functionName) override;
    Breakpoint AddConditionalBreakpoint(const std::string& file, int line, const std::string& condition) override;
    Breakpoint AddAddressBreakpoint(uint64_t address) override;
    Breakpoint AddLogpoint(const std::string& file, int line, const std::string& logMessage) override;
    bool RemoveBreakpoint(int breakpointId) override;
    bool SetBreakpointEnabled(int breakpointId, bool enabled) override;
    bool SetBreakpointCondition(int breakpointId, const std::string& condition) override;
    bool SetBreakpointIgnoreCount(int breakpointId, int count) override;
    std::vector<Breakpoint> GetBreakpoints() const override;
    Breakpoint GetBreakpoint(int breakpointId) const override;

    Watchpoint AddWatchpoint(const std::string&, WatchpointAccess) override { return Watchpoint(); }
    bool RemoveWatchpoint(int) override { return false; }
    std::vector<Watchpoint> GetWatchpoints() const override { return {}; }

    std::vector<ThreadInfo> GetThreads() override;
    ThreadInfo GetCurrentThread() override;
    bool SwitchThread(int threadId) override;
    std::vector<StackFrame> GetCallStack(int maxFrames = 100) override;
    std::vector<StackFrame> GetCallStack(int threadId, int maxFrames) override;
    bool SwitchFrame(int frameLevel) override;
    StackFrame GetCurrentFrame() override;

    std::vector<Variable> GetLocals() override;
    std::vector<Variable> GetArguments() override;
    std::vector<Variable> GetGlobals() override;
    EvaluationResult Evaluate(const std::string& expression) override;
    EvaluationResult Evaluate(const std::string& expression, EvaluationContext context) override;
    bool SetVariable(const std::string& name, const std::string& value) override;
    std::vector<Variable> ExpandVariable(int variablesReference) override;

    std::vector<Register> GetRegisters() override;
    std::vector<Register> GetRegisters(RegisterCategory) override { return GetRegisters(); }
    bool SetRegister(const std::string&, const std::string&) override { return false; }
    MemoryRegion ReadMemory(uint64_t address, size_t size) override;
    bool WriteMemory(uint64_t, const std::vector<uint8_t>&) override { return false; }
    std::vector<DisassemblyLine> GetDisassembly(uint64_t, int) override { return {}; }
    std::vector<DisassemblyLine> GetFunctionDisassembly(const std::string&) override { return {}; }
    std::vector<ModuleInfo> GetModules() override { return {}; }
    std::vector<DebugCompletionItem> GetCompletions(const std::string&, int) override { return {}; }

private:
    // A request, its arguments as JSON text; true when the adapter answered
    // success, with the answer's body as JSON text
    bool Call(const std::string& command, const std::string& argumentsJson, std::string* body = nullptr,
              std::string* error = nullptr, int timeoutMs = 10000);
    bool StartAdapter(const DebugLaunchConfig& config);
    bool Configure(const std::string& request, const std::string& argumentsJson, const DebugLaunchConfig& config);
    bool Resume(const std::string& command, DebugSessionState whileRunning, const std::string& extraJson = "");
    void HandleEvent(const std::string& event, const std::string& bodyJson);   // on the event thread
    void PostEvent(std::function<void()> event);
    void EventLoop();
    void SetState(DebugSessionState state);
    void Cleanup();

    Breakpoint AddSourceBreakpoint(Breakpoint bp);
    void SendSourceBreakpoints(const std::string& file);
    void SendFunctionBreakpoints();
    std::vector<Variable> ScopeVariables(const std::string& hint, const std::string& name);
    std::vector<Variable> Variables(int reference);
    int FrameId(int level);

    std::unique_ptr<DAP::UCDAPClient> client_;
    std::string adapterPath_;
    std::string adapterName_;
    bool envAsList_ = false;   // lldb-dap 18 reads "env" as ["NAME=value", ...]

    mutable std::mutex mutex_;
    DebugSessionState state_ = DebugSessionState::Inactive;
    std::atomic<int> threadId_{0};
    std::atomic<int> frameLevel_{0};
    std::mutex framesMutex_;
    std::map<int, int> frameIds_;   // level -> the adapter's frame id, while stopped

    // Breakpoints by their number here (debuggerId), which the debug
    // manager passes back; the adapter's own numbers can change as a file's
    // are sent again
    mutable std::mutex breakpointsMutex_;
    std::map<int, Breakpoint> breakpoints_;
    std::map<int, int> adapterIds_;   // the adapter's id -> the number here
    int nextBreakpointNumber_ = 1;
    std::string entryFunction_;       // stop on entry: a function breakpoint, once
    int entryAdapterId_ = -1;
    std::atomic<int> cursorBreakpoint_{-1};   // Run to Cursor's, until the next stop
    std::atomic<bool> pauseRequested_{false};
    std::atomic<int> exitCode_{0};
    std::atomic<bool> ended_{false};

    std::mutex initMutex_;
    std::condition_variable initialized_;
    bool adapterInitialized_ = false;

    std::thread eventThread_;
    std::mutex eventMutex_;
    std::condition_variable eventReady_;
    std::deque<std::function<void()>> events_;
    bool stopEvents_ = false;
};

// "lldb-dap --port 0", "python -m debugpy.adapter": a command line in words,
// a word in double quotes holding blanks (\" is a quote in it)
std::vector<std::string> SplitCommandLine(const std::string& commandLine);

} // namespace CoderBox
} // namespace UltraCanvas
