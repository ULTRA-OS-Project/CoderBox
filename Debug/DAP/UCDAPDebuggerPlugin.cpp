// Debug/DAP/UCDAPDebuggerPlugin.cpp
// A Debug Adapter Protocol program as CoderBox's debugger. Checked with
// lldb-dap 18: the launch, then "initialized", then the breakpoints and
// configurationDone; stops, stack, scopes ("Locals" holds the arguments),
// variables, evaluate; the program's output as "stdout" output events.
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox

#include "UCDAPDebuggerPlugin.h"
#include "../../Build/UCPathUtf8.h"
#include "../../Build/UCProcess.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <sstream>

namespace UltraCanvas {
namespace CoderBox {

using json = nlohmann::json;

namespace {
json Parse(const std::string& text) {
    json value = json::parse(text, nullptr, false);
    return value.is_discarded() ? json::object() : value;
}

std::string Text(const json& object, const char* key) {
    if (!object.is_object() || !object.contains(key)) return "";
    const json& value = object[key];
    if (value.is_string()) return value.get<std::string>();
    if (value.is_null()) return "";
    return value.dump();
}

int Number(const json& object, const char* key, int otherwise = 0) {
    if (!object.is_object() || !object.contains(key) || !object[key].is_number()) return otherwise;
    return object[key].get<int>();
}

std::string FileName(const std::string& path) {
    return PathToUtf8(PathFromUtf8(path).filename());
}

// lldb-dap names a function with its arguments: "ns::f(int, char)"
std::string WithoutArguments(const std::string& name) {
    if (name.empty() || name.back() != ')') return name;
    int depth = 0;
    for (size_t i = name.size(); i-- > 0;) {
        if (name[i] == ')') {
            ++depth;
        } else if (name[i] == '(' && --depth == 0) {
            const std::string before = name.substr(0, i);
            const bool isOperator = before.size() >= 8 && before.compare(before.size() - 8, 8, "operator") == 0;
            return before.empty() || isOperator ? name : before;
        }
    }
    return name;
}

Variable ToVariable(const json& v) {
    Variable variable;
    variable.name = Text(v, "name");
    variable.value = Text(v, "value");
    variable.type = Text(v, "type");
    variable.evaluateName = Text(v, "evaluateName");
    variable.variablesReference = Number(v, "variablesReference");
    variable.hasChildren = variable.variablesReference > 0;
    variable.numChildren = Number(v, "namedVariables") + Number(v, "indexedVariables");
    const auto ends = [&](char c) { return !variable.type.empty() && variable.type.back() == c; };
    variable.isPointer = ends('*');
    variable.isReference = ends('&');
    variable.category = variable.isPointer     ? VariableCategory::Pointer
                      : variable.isReference   ? VariableCategory::Reference
                      : variable.hasChildren   ? VariableCategory::Struct
                                               : VariableCategory::Primitive;
    return variable;
}

StopReason ReasonOf(const std::string& reason, bool pauseRequested) {
    if (reason == "breakpoint" || reason == "function breakpoint" || reason == "instruction breakpoint") {
        return StopReason::Breakpoint;
    }
    if (reason == "data breakpoint") return StopReason::Watchpoint;
    if (reason == "step" || reason == "goto") return StopReason::Step;
    if (reason == "pause") return StopReason::UserRequest;
    if (reason == "entry") return StopReason::LocationReached;
    if (reason == "exception") return pauseRequested ? StopReason::UserRequest : StopReason::Exception;
    if (reason == "signal") return pauseRequested ? StopReason::UserRequest : StopReason::Signal;
    return pauseRequested ? StopReason::UserRequest : StopReason::UnknownStop;
}
} // namespace

std::vector<std::string> SplitCommandLine(const std::string& commandLine) {
    std::vector<std::string> words;
    std::string word;
    bool inWord = false, quoted = false;
    for (size_t i = 0; i < commandLine.size(); ++i) {
        const char c = commandLine[i];
        if (quoted) {
            if (c == '\\' && i + 1 < commandLine.size() && commandLine[i + 1] == '"') {
                word += '"';
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else {
                word += c;
            }
        } else if (c == '"') {
            quoted = inWord = true;
        } else if (c == ' ' || c == '\t') {
            if (inWord) words.push_back(word);
            word.clear();
            inWord = false;
        } else {
            word += c;
            inWord = true;
        }
    }
    if (inWord) words.push_back(word);
    return words;
}

UCDAPDebuggerPlugin::UCDAPDebuggerPlugin() {
    adapterPath_ = "lldb-dap";
}

UCDAPDebuggerPlugin::~UCDAPDebuggerPlugin() {
    onStateChange = nullptr;
    onTargetStop = nullptr;
    onBreakpointHit = nullptr;
    onOutput = nullptr;
    onProgramOutput = nullptr;
    onError = nullptr;
    Terminate();
    Cleanup();
}

bool UCDAPDebuggerPlugin::IsAvailable() {
    if (adapterPath_.empty()) return false;
    std::error_code ec;
    if (std::filesystem::is_regular_file(PathFromUtf8(adapterPath_), ec)) return true;
    return !FindCommand(adapterPath_).empty();
}

// ============================================================================
// SESSION
// ============================================================================

bool UCDAPDebuggerPlugin::Call(const std::string& command, const std::string& argumentsJson, std::string* body,
                               std::string* error, int timeoutMs) {
    if (!client_) {
        if (error) *error = "No debug adapter";
        return false;
    }
    auto answer = client_->SendJson(command, argumentsJson);
    if (answer.wait_for(std::chrono::milliseconds(timeoutMs)) != std::future_status::ready) {
        if (error) *error = "The debug adapter did not answer " + command;
        return false;
    }
    const DAP::Response response = answer.get();
    if (body) {
        const json message = Parse(response.raw);
        *body = message.contains("body") ? message["body"].dump() : "{}";
    }
    if (!response.success && error) {
        *error = response.message.empty() ? command + " failed" : response.message;
        while (!error->empty() && (error->back() == '\n' || error->back() == ' ')) error->pop_back();
        if (error->rfind("error: ", 0) == 0) error->erase(0, 7);
    }
    return response.success;
}

bool UCDAPDebuggerPlugin::StartAdapter(const DebugLaunchConfig& config) {
    Cleanup();
    ended_ = false;
    exitCode_ = 0;
    {
        std::lock_guard<std::mutex> lock(initMutex_);
        adapterInitialized_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        stopEvents_ = false;
        events_.clear();
    }
    adapterName_ = FileName(adapterPath_);
    envAsList_ = adapterName_.find("lldb-dap") != std::string::npos ||
                 adapterName_.find("lldb-vscode") != std::string::npos;
    client_ = std::make_unique<DAP::UCDAPClient>();
    // Everything the adapter says, in order, off its reader thread: a
    // callback may ask the adapter something, and wait for the answer
    client_->onEvent = [this](const std::string& event, const std::string& body) {
        if (event == "initialized") {
            {
                std::lock_guard<std::mutex> lock(initMutex_);
                adapterInitialized_ = true;
            }
            initialized_.notify_all();
            return;
        }
        PostEvent([this, event, body] { HandleEvent(event, body); });
    };
    client_->onDisconnected = [this] {
        PostEvent([this] { HandleEvent("terminated", "{}"); });
    };
    eventThread_ = std::thread([this] { EventLoop(); });
    if (!client_->ConnectStdio(adapterPath_, config.debuggerArgs)) return false;
    std::string error;
    json initialize = {{"clientID", "coderbox"},          {"clientName", "CoderBox"},
                       {"adapterID", adapterName_},       {"linesStartAt1", true},
                       {"columnsStartAt1", true},         {"pathFormat", "path"},
                       {"supportsVariableType", true},    {"supportsRunInTerminalRequest", false},
                       {"locale", "en-US"}};
    if (!Call("initialize", initialize.dump(), nullptr, &error, 30000)) {
        if (onError) onError("The debug adapter did not start: " + error);
        return false;
    }
    return true;
}

bool UCDAPDebuggerPlugin::Configure(const std::string& request, const std::string& argumentsJson,
                                    const DebugLaunchConfig& config) {
    // Sent now, answered once the configuration is done (debugpy), or at
    // once (lldb-dap): the adapter's "initialized" comes between
    auto started = client_->SendJson(request, argumentsJson);
    {
        std::unique_lock<std::mutex> lock(initMutex_);
        initialized_.wait_for(lock, std::chrono::seconds(30), [this] { return adapterInitialized_ || ended_; });
        if (!adapterInitialized_) {
            lock.unlock();
            std::string why = "the debug adapter is not ready";
            if (started.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                const auto response = started.get();
                if (!response.success) why = response.message;
            }
            if (onError) onError("Failed to start the program: " + why);
            return false;
        }
    }
    // The breakpoints, then go
    if (config.stopOnEntry && request == "launch") {
        entryFunction_ = "main";
        SendFunctionBreakpoints();
    }
    if (onBeforeRun) onBeforeRun();
    std::string error;
    if (!Call("configurationDone", "", nullptr, &error)) {
        if (onError) onError("The debug adapter refused to start: " + error);
        return false;
    }
    if (started.wait_for(std::chrono::seconds(30)) != std::future_status::ready) {
        if (onError) onError("The debug adapter did not start the program");
        return false;
    }
    const auto response = started.get();
    if (!response.success) {
        std::string why = response.message;
        while (!why.empty() && why.back() == '\n') why.pop_back();
        if (onError) onError("Failed to start the program: " + why);
        return false;
    }
    return true;
}

bool UCDAPDebuggerPlugin::Launch(const DebugLaunchConfig& config) {
    const DebugSessionState state = GetSessionState();
    if (state == DebugSessionState::Starting || state == DebugSessionState::Stopping || IsSessionActive()) return false;
    SetState(DebugSessionState::Starting);
    auto fail = [this] {
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    };
    if (!StartAdapter(config)) return fail();
    json arguments = {{"name", "CoderBox"}, {"type", adapterName_}, {"request", "launch"},
                      {"program", config.executablePath}, {"args", config.arguments}};
    if (!config.workingDirectory.empty()) arguments["cwd"] = config.workingDirectory;
    if (!config.environment.empty()) {
        if (envAsList_) {
            json list = json::array();
            for (const auto& [name, value] : config.environment) list.push_back(name + "=" + value);
            arguments["env"] = list;
        } else {
            arguments["env"] = config.environment;
        }
    }
    SetState(DebugSessionState::Running);
    if (!Configure("launch", arguments.dump(), config)) return fail();
    return true;
}

bool UCDAPDebuggerPlugin::Attach(int pid) {
    if (IsSessionActive()) return false;
    SetState(DebugSessionState::Starting);
    DebugLaunchConfig config;
    if (!StartAdapter(config)) {
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    json arguments = {{"name", "CoderBox"}, {"request", "attach"}, {"pid", pid}};
    SetState(DebugSessionState::Running);
    if (!Configure("attach", arguments.dump(), config)) {
        Cleanup();
        SetState(DebugSessionState::ErrorState);
        return false;
    }
    return true;
}

bool UCDAPDebuggerPlugin::Detach() {
    if (client_) Call("disconnect", json{{"terminateDebuggee", false}}.dump(), nullptr, nullptr, 5000);
    Cleanup();
    SetState(DebugSessionState::Inactive);
    return true;
}

bool UCDAPDebuggerPlugin::Terminate() {
    const DebugSessionState state = GetSessionState();
    if (state == DebugSessionState::Inactive) return true;
    if (state != DebugSessionState::Terminated) SetState(DebugSessionState::Stopping);
    if (client_ && client_->IsConnected()) {
        Call("disconnect", json{{"terminateDebuggee", true}}.dump(), nullptr, nullptr, 5000);
    }
    Cleanup();
    SetState(DebugSessionState::Terminated);
    return true;
}

DebugSessionState UCDAPDebuggerPlugin::GetSessionState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

bool UCDAPDebuggerPlugin::IsSessionActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessionActive;
}

void UCDAPDebuggerPlugin::SetState(DebugSessionState state) {
    DebugSessionState old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old = state_;
        state_ = state;
        sessionActive = state == DebugSessionState::Running || state == DebugSessionState::Paused ||
                        state == DebugSessionState::Stepping;
    }
    if (old != state && onStateChange) onStateChange(old, state);
}

void UCDAPDebuggerPlugin::Cleanup() {
    if (client_) {
        client_->onEvent = nullptr;
        client_->onDisconnected = nullptr;
        client_->Disconnect();
    }
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        stopEvents_ = true;
    }
    eventReady_.notify_all();
    if (eventThread_.joinable()) {
        if (eventThread_.get_id() == std::this_thread::get_id()) eventThread_.detach();
        else eventThread_.join();
    }
    client_.reset();
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        breakpoints_.clear();
        adapterIds_.clear();
        nextBreakpointNumber_ = 1;
        entryFunction_.clear();
        entryAdapterId_ = -1;
    }
    {
        std::lock_guard<std::mutex> lock(framesMutex_);
        frameIds_.clear();
    }
    pauseRequested_ = false;
    std::lock_guard<std::mutex> lock(mutex_);
    sessionActive = false;
}

// ============================================================================
// EVENTS
// ============================================================================

void UCDAPDebuggerPlugin::PostEvent(std::function<void()> event) {
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        if (stopEvents_) return;
        events_.push_back(std::move(event));
    }
    eventReady_.notify_all();
}

void UCDAPDebuggerPlugin::EventLoop() {
    for (;;) {
        std::function<void()> event;
        {
            std::unique_lock<std::mutex> lock(eventMutex_);
            eventReady_.wait(lock, [this] { return stopEvents_ || !events_.empty(); });
            if (stopEvents_) return;
            event = std::move(events_.front());
            events_.pop_front();
        }
        event();
    }
}

void UCDAPDebuggerPlugin::HandleEvent(const std::string& event, const std::string& bodyJson) {
    const json body = Parse(bodyJson);
    if (event == "stopped") {
        threadId_ = Number(body, "threadId", threadId_);
        frameLevel_ = 0;
        {
            std::lock_guard<std::mutex> lock(framesMutex_);
            frameIds_.clear();
        }
        StopReason reason = ReasonOf(Text(body, "reason"), pauseRequested_.exchange(false));
        // Which breakpoint: the one here with the adapter's number
        Breakpoint hit;
        bool hitOne = false, entry = false;
        if (body.contains("hitBreakpointIds") && body["hitBreakpointIds"].is_array()) {
            std::lock_guard<std::mutex> lock(breakpointsMutex_);
            for (const auto& id : body["hitBreakpointIds"]) {
                if (!id.is_number()) continue;
                const int adapterId = id.get<int>();
                if (adapterId == entryAdapterId_) entry = true;
                const auto it = adapterIds_.find(adapterId);
                if (it != adapterIds_.end() && breakpoints_.count(it->second)) {
                    hit = breakpoints_[it->second];
                    breakpoints_[it->second].hitCount++;
                    hitOne = true;
                }
            }
        }
        const int cursor = cursorBreakpoint_.exchange(-1);
        if (cursor >= 0) {
            if (hitOne && hit.debuggerId == cursor) {
                reason = StopReason::LocationReached;
                hitOne = false;
            }
            RemoveBreakpoint(cursor);
        }
        if (entry) {
            // Stop on entry's: the start, then gone
            reason = StopReason::LocationReached;
            {
                std::lock_guard<std::mutex> lock(breakpointsMutex_);
                entryFunction_.clear();
                entryAdapterId_ = -1;
            }
            SendFunctionBreakpoints();
        }
        SetState(DebugSessionState::Paused);
        if (hitOne && !entry && onBreakpointHit) onBreakpointHit(hit);
        if (onTargetStop) onTargetStop(reason, GetCurrentFrame().location);
    } else if (event == "continued") {
        const DebugSessionState state = GetSessionState();
        if (state == DebugSessionState::Paused) SetState(DebugSessionState::Running);
    } else if (event == "output") {
        const std::string category = Text(body, "category");
        const std::string output = Text(body, "output");
        if (category == "stdout" || category == "stderr") {
            if (onProgramOutput) onProgramOutput(output);
        } else if (category != "telemetry" && onOutput) {
            onOutput(output);
        }
    } else if (event == "exited") {
        exitCode_ = Number(body, "exitCode");
    } else if (event == "terminated") {
        if (ended_.exchange(true)) return;
        initialized_.notify_all();
        const DebugSessionState state = GetSessionState();
        if (state == DebugSessionState::Stopping || state == DebugSessionState::Terminated ||
            state == DebugSessionState::Inactive || state == DebugSessionState::ErrorState) {
            return;
        }
        SetState(DebugSessionState::Terminated);
        if (onTargetStop) onTargetStop(exitCode_ == 0 ? StopReason::ExitNormal : StopReason::ExitError, {});
    } else if (event == "breakpoint" && body.contains("breakpoint")) {
        // Verified later: a library loaded
        const json& b = body["breakpoint"];
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        const auto it = adapterIds_.find(Number(b, "id", -1));
        if (it != adapterIds_.end() && breakpoints_.count(it->second)) {
            Breakpoint& bp = breakpoints_[it->second];
            bp.verified = b.value("verified", bp.verified);
            bp.state = bp.verified ? BreakpointState::Active : BreakpointState::Pending;
        }
    }
}

// ============================================================================
// EXECUTION
// ============================================================================

bool UCDAPDebuggerPlugin::Resume(const std::string& command, DebugSessionState whileRunning,
                                 const std::string& extraJson) {
    if (GetSessionState() != DebugSessionState::Paused) return false;
    json arguments = {{"threadId", threadId_.load()}};
    if (!extraJson.empty()) arguments.update(Parse(extraJson));
    {
        std::lock_guard<std::mutex> lock(framesMutex_);
        frameIds_.clear();
    }
    SetState(whileRunning);
    std::string error;
    if (!Call(command, arguments.dump(), nullptr, &error)) {
        SetState(DebugSessionState::Paused);
        if (onError) onError(error);
        return false;
    }
    return true;
}

bool UCDAPDebuggerPlugin::Continue() { return Resume("continue", DebugSessionState::Running); }
bool UCDAPDebuggerPlugin::StepOver() { return Resume("next", DebugSessionState::Stepping); }
bool UCDAPDebuggerPlugin::StepInto() { return Resume("stepIn", DebugSessionState::Stepping); }
bool UCDAPDebuggerPlugin::StepOut() { return Resume("stepOut", DebugSessionState::Stepping); }

bool UCDAPDebuggerPlugin::StepInstruction() {
    return Resume("next", DebugSessionState::Stepping, R"({"granularity":"instruction"})");
}

bool UCDAPDebuggerPlugin::StepIntoInstruction() {
    return Resume("stepIn", DebugSessionState::Stepping, R"({"granularity":"instruction"})");
}

bool UCDAPDebuggerPlugin::Pause() {
    const DebugSessionState state = GetSessionState();
    if (state != DebugSessionState::Running && state != DebugSessionState::Stepping) return false;
    pauseRequested_ = true;
    return Call("pause", json{{"threadId", threadId_.load()}}.dump());
}

bool UCDAPDebuggerPlugin::RunToCursor(const std::string& file, int line) {
    // A breakpoint there until the next stop: set, run, and taken away at
    // the stop (HandleEvent)
    if (GetSessionState() != DebugSessionState::Paused) return false;
    const Breakpoint bp = AddBreakpoint(file, line);
    if (bp.debuggerId < 0) return false;
    cursorBreakpoint_ = bp.debuggerId;
    if (Continue()) return true;
    cursorBreakpoint_ = -1;
    RemoveBreakpoint(bp.debuggerId);
    return false;
}

// ============================================================================
// BREAKPOINTS
// ============================================================================

void UCDAPDebuggerPlugin::SendSourceBreakpoints(const std::string& file) {
    // A file's breakpoints, all at once: the adapter replaces what it had
    std::vector<int> numbers;
    json list = json::array();
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        for (const auto& [number, bp] : breakpoints_) {
            if (bp.functionName.empty() && bp.location.filePath == file && bp.enabled) {
                json item = {{"line", bp.location.line}};
                if (!bp.condition.empty()) item["condition"] = bp.condition;
                if (bp.ignoreCount > 0) item["hitCondition"] = std::to_string(bp.ignoreCount + 1);
                if (!bp.logMessage.empty()) item["logMessage"] = bp.logMessage;
                list.push_back(item);
                numbers.push_back(number);
            }
        }
    }
    json arguments = {{"source", {{"path", file}, {"name", FileName(file)}}}, {"breakpoints", list}};
    std::string body, error;
    const bool ok = Call("setBreakpoints", arguments.dump(), &body, &error);
    const json answer = Parse(body);
    std::lock_guard<std::mutex> lock(breakpointsMutex_);
    for (size_t i = 0; i < numbers.size(); ++i) {
        Breakpoint& bp = breakpoints_[numbers[i]];
        const json item = ok && answer.contains("breakpoints") && i < answer["breakpoints"].size()
                              ? answer["breakpoints"][i]
                              : json::object();
        bp.verified = item.value("verified", false);
        bp.state = ok ? (bp.verified ? BreakpointState::Active : BreakpointState::Pending) : BreakpointState::Invalid;
        bp.errorMessage = ok ? Text(item, "message") : error;
        const int adapterId = Number(item, "id", -1);
        if (adapterId >= 0) adapterIds_[adapterId] = numbers[i];
    }
}

void UCDAPDebuggerPlugin::SendFunctionBreakpoints() {
    std::vector<int> numbers;
    json list = json::array();
    std::string entry;
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        for (const auto& [number, bp] : breakpoints_) {
            if (!bp.functionName.empty() && bp.enabled) {
                json item = {{"name", bp.functionName}};
                if (!bp.condition.empty()) item["condition"] = bp.condition;
                list.push_back(item);
                numbers.push_back(number);
            }
        }
        entry = entryFunction_;
        if (!entry.empty()) list.push_back(json{{"name", entry}});
    }
    std::string body;
    const bool ok = Call("setFunctionBreakpoints", json{{"breakpoints", list}}.dump(), &body);
    const json answer = Parse(body);
    std::lock_guard<std::mutex> lock(breakpointsMutex_);
    for (size_t i = 0; i < numbers.size(); ++i) {
        Breakpoint& bp = breakpoints_[numbers[i]];
        const json item = ok && answer.contains("breakpoints") && i < answer["breakpoints"].size()
                              ? answer["breakpoints"][i]
                              : json::object();
        bp.verified = item.value("verified", false);
        bp.state = ok ? (bp.verified ? BreakpointState::Active : BreakpointState::Pending) : BreakpointState::Invalid;
        const int adapterId = Number(item, "id", -1);
        if (adapterId >= 0) adapterIds_[adapterId] = numbers[i];
    }
    if (!entry.empty() && ok && answer.contains("breakpoints") && answer["breakpoints"].size() > numbers.size()) {
        entryAdapterId_ = Number(answer["breakpoints"][numbers.size()], "id", -1);
    }
}

Breakpoint UCDAPDebuggerPlugin::AddSourceBreakpoint(Breakpoint bp) {
    int number;
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        number = nextBreakpointNumber_++;
        bp.id = bp.debuggerId = number;
        breakpoints_[number] = bp;
    }
    if (bp.functionName.empty()) SendSourceBreakpoints(bp.location.filePath);
    else SendFunctionBreakpoints();
    std::lock_guard<std::mutex> lock(breakpointsMutex_);
    return breakpoints_[number];
}

Breakpoint UCDAPDebuggerPlugin::AddBreakpoint(const std::string& file, int line) {
    Breakpoint bp;
    bp.type = BreakpointType::LineBreakpoint;
    bp.location.filePath = file;
    bp.location.line = line;
    return AddSourceBreakpoint(bp);
}

Breakpoint UCDAPDebuggerPlugin::AddFunctionBreakpoint(const std::string& functionName) {
    Breakpoint bp;
    bp.type = BreakpointType::FunctionBreakpoint;
    bp.functionName = functionName;
    return AddSourceBreakpoint(bp);
}

Breakpoint UCDAPDebuggerPlugin::AddConditionalBreakpoint(const std::string& file, int line,
                                                         const std::string& condition) {
    Breakpoint bp;
    bp.type = BreakpointType::ConditionalBreakpoint;
    bp.location.filePath = file;
    bp.location.line = line;
    bp.condition = condition;
    return AddSourceBreakpoint(bp);
}

Breakpoint UCDAPDebuggerPlugin::AddAddressBreakpoint(uint64_t) {
    Breakpoint bp;
    bp.type = BreakpointType::AddressBreakpoint;
    bp.state = BreakpointState::Invalid;
    bp.errorMessage = "Not offered by the debug adapter plugin";
    return bp;
}

Breakpoint UCDAPDebuggerPlugin::AddLogpoint(const std::string& file, int line, const std::string& logMessage) {
    Breakpoint bp;
    bp.type = BreakpointType::Logpoint;
    bp.location.filePath = file;
    bp.location.line = line;
    bp.logMessage = logMessage;
    return AddSourceBreakpoint(bp);
}

bool UCDAPDebuggerPlugin::RemoveBreakpoint(int breakpointId) {
    Breakpoint bp;
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        const auto it = breakpoints_.find(breakpointId);
        if (it == breakpoints_.end()) return false;
        bp = it->second;
        breakpoints_.erase(it);
        for (auto a = adapterIds_.begin(); a != adapterIds_.end();) {
            a = a->second == breakpointId ? adapterIds_.erase(a) : std::next(a);
        }
    }
    if (bp.functionName.empty()) SendSourceBreakpoints(bp.location.filePath);
    else SendFunctionBreakpoints();
    return true;
}

bool UCDAPDebuggerPlugin::SetBreakpointEnabled(int breakpointId, bool enabled) {
    Breakpoint bp;
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        const auto it = breakpoints_.find(breakpointId);
        if (it == breakpoints_.end()) return false;
        it->second.enabled = enabled;
        bp = it->second;
    }
    if (bp.functionName.empty()) SendSourceBreakpoints(bp.location.filePath);
    else SendFunctionBreakpoints();
    return true;
}

bool UCDAPDebuggerPlugin::SetBreakpointCondition(int breakpointId, const std::string& condition) {
    Breakpoint bp;
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        const auto it = breakpoints_.find(breakpointId);
        if (it == breakpoints_.end()) return false;
        it->second.condition = condition;
        bp = it->second;
    }
    if (bp.functionName.empty()) SendSourceBreakpoints(bp.location.filePath);
    else SendFunctionBreakpoints();
    return true;
}

bool UCDAPDebuggerPlugin::SetBreakpointIgnoreCount(int breakpointId, int count) {
    Breakpoint bp;
    {
        std::lock_guard<std::mutex> lock(breakpointsMutex_);
        const auto it = breakpoints_.find(breakpointId);
        if (it == breakpoints_.end()) return false;
        it->second.ignoreCount = count;
        bp = it->second;
    }
    if (bp.functionName.empty()) SendSourceBreakpoints(bp.location.filePath);
    return true;
}

std::vector<Breakpoint> UCDAPDebuggerPlugin::GetBreakpoints() const {
    std::lock_guard<std::mutex> lock(breakpointsMutex_);
    std::vector<Breakpoint> all;
    for (const auto& [number, bp] : breakpoints_) all.push_back(bp);
    return all;
}

Breakpoint UCDAPDebuggerPlugin::GetBreakpoint(int breakpointId) const {
    std::lock_guard<std::mutex> lock(breakpointsMutex_);
    const auto it = breakpoints_.find(breakpointId);
    return it == breakpoints_.end() ? Breakpoint() : it->second;
}

// ============================================================================
// THREADS, STACK, VARIABLES
// ============================================================================

std::vector<ThreadInfo> UCDAPDebuggerPlugin::GetThreads() {
    std::vector<ThreadInfo> threads;
    std::string body;
    if (GetSessionState() != DebugSessionState::Paused || !Call("threads", "", &body)) return threads;
    const json answer = Parse(body);
    if (!answer.contains("threads")) return threads;
    for (const auto& t : answer["threads"]) {
        ThreadInfo thread;
        thread.id = Number(t, "id");
        thread.systemId = thread.id;
        thread.name = Text(t, "name");
        thread.isCurrent = thread.id == threadId_;
        thread.state = DebugSessionState::Paused;
        threads.push_back(thread);
    }
    return threads;
}

ThreadInfo UCDAPDebuggerPlugin::GetCurrentThread() {
    for (const auto& thread : GetThreads()) {
        if (thread.isCurrent) return thread;
    }
    return ThreadInfo();
}

bool UCDAPDebuggerPlugin::SwitchThread(int threadId) {
    threadId_ = threadId;
    frameLevel_ = 0;
    std::lock_guard<std::mutex> lock(framesMutex_);
    frameIds_.clear();
    return true;
}

std::vector<StackFrame> UCDAPDebuggerPlugin::GetCallStack(int maxFrames) {
    return GetCallStack(threadId_, maxFrames);
}

std::vector<StackFrame> UCDAPDebuggerPlugin::GetCallStack(int threadId, int maxFrames) {
    std::vector<StackFrame> frames;
    std::string body;
    if (GetSessionState() != DebugSessionState::Paused ||
        !Call("stackTrace", json{{"threadId", threadId}, {"startFrame", 0}, {"levels", std::max(1, maxFrames)}}.dump(),
              &body)) {
        return frames;
    }
    const json answer = Parse(body);
    if (!answer.contains("stackFrames")) return frames;
    std::lock_guard<std::mutex> lock(framesMutex_);
    int level = 0;
    for (const auto& f : answer["stackFrames"]) {
        StackFrame frame;
        frame.level = level;
        frame.threadId = threadId;
        frame.fullName = Text(f, "name");
        frame.functionName = WithoutArguments(frame.fullName);
        if (f.contains("source") && f["source"].is_object()) frame.location.filePath = Text(f["source"], "path");
        frame.location.line = Number(f, "line");
        frame.location.column = Number(f, "column");
        try {
            frame.address = std::stoull(Text(f, "instructionPointerReference"), nullptr, 16);
        } catch (...) {
        }
        frame.hasDebugInfo = !frame.location.filePath.empty() && frame.location.line > 0;
        if (threadId == threadId_) frameIds_[level] = Number(f, "id");
        frames.push_back(frame);
        ++level;
    }
    return frames;
}

int UCDAPDebuggerPlugin::FrameId(int level) {
    {
        std::lock_guard<std::mutex> lock(framesMutex_);
        const auto it = frameIds_.find(level);
        if (it != frameIds_.end()) return it->second;
    }
    GetCallStack(threadId_, level + 1);
    std::lock_guard<std::mutex> lock(framesMutex_);
    const auto it = frameIds_.find(level);
    return it == frameIds_.end() ? -1 : it->second;
}

bool UCDAPDebuggerPlugin::SwitchFrame(int frameLevel) {
    if (FrameId(frameLevel) < 0) return false;
    frameLevel_ = frameLevel;
    return true;
}

StackFrame UCDAPDebuggerPlugin::GetCurrentFrame() {
    const int level = frameLevel_;
    const auto frames = GetCallStack(threadId_, level + 1);
    return static_cast<int>(frames.size()) > level ? frames[level] : StackFrame();
}

std::vector<Variable> UCDAPDebuggerPlugin::Variables(int reference) {
    std::vector<Variable> variables;
    std::string body;
    if (reference <= 0 || GetSessionState() != DebugSessionState::Paused ||
        !Call("variables", json{{"variablesReference", reference}}.dump(), &body)) {
        return variables;
    }
    const json answer = Parse(body);
    if (!answer.contains("variables")) return variables;
    for (const auto& v : answer["variables"]) {
        Variable variable = ToVariable(v);
        variable.frameLevel = frameLevel_;
        variable.threadId = threadId_;
        variables.push_back(variable);
    }
    return variables;
}

std::vector<Variable> UCDAPDebuggerPlugin::ScopeVariables(const std::string& hint, const std::string& name) {
    const int frame = FrameId(frameLevel_);
    std::string body;
    if (frame < 0 || !Call("scopes", json{{"frameId", frame}}.dump(), &body)) return {};
    const json answer = Parse(body);
    if (!answer.contains("scopes")) return {};
    for (const auto& scope : answer["scopes"]) {
        if (Text(scope, "presentationHint") == hint || Text(scope, "name") == name) {
            return Variables(Number(scope, "variablesReference"));
        }
    }
    return {};
}

// lldb-dap's "Locals" holds the arguments too; an adapter with an
// "Arguments" scope gives them on their own
std::vector<Variable> UCDAPDebuggerPlugin::GetLocals() { return ScopeVariables("locals", "Locals"); }
std::vector<Variable> UCDAPDebuggerPlugin::GetArguments() { return ScopeVariables("arguments", "Arguments"); }
std::vector<Variable> UCDAPDebuggerPlugin::GetGlobals() { return ScopeVariables("globals", "Globals"); }
std::vector<Variable> UCDAPDebuggerPlugin::ExpandVariable(int variablesReference) { return Variables(variablesReference); }

EvaluationResult UCDAPDebuggerPlugin::Evaluate(const std::string& expression) {
    return Evaluate(expression, EvaluationContext::Watch);
}

EvaluationResult UCDAPDebuggerPlugin::Evaluate(const std::string& expression, EvaluationContext context) {
    EvaluationResult result;
    if (GetSessionState() != DebugSessionState::Paused) {
        result.errorMessage = "The program is not stopped";
        return result;
    }
    json arguments = {{"expression", expression},
                      {"context", context == EvaluationContext::Hover  ? "hover"
                                  : context == EvaluationContext::Repl ? "repl"
                                                                       : "watch"}};
    const int frame = FrameId(frameLevel_);
    if (frame >= 0) arguments["frameId"] = frame;
    std::string body, error;
    if (!Call("evaluate", arguments.dump(), &body, &error)) {
        result.errorMessage = error.substr(0, error.find('\n'));
        static const std::string where = "<user expression ";
        if (result.errorMessage.rfind(where, 0) == 0) {
            const size_t after = result.errorMessage.find(": ");
            if (after != std::string::npos) result.errorMessage.erase(0, after + 2);
        }
        return result;
    }
    const json answer = Parse(body);
    result.success = true;
    result.variable.name = expression;
    result.variable.evaluateName = expression;
    result.variable.value = Text(answer, "result");
    result.variable.type = Text(answer, "type");
    result.variable.variablesReference = Number(answer, "variablesReference");
    result.variable.hasChildren = result.variable.variablesReference > 0;
    return result;
}

bool UCDAPDebuggerPlugin::SetVariable(const std::string& name, const std::string& value) {
    // Through evaluate: setVariable needs the scope that holds it
    return Evaluate(name + " = " + value, EvaluationContext::Repl).success;
}

std::vector<Register> UCDAPDebuggerPlugin::GetRegisters() {
    // lldb-dap: a "Registers" scope of groups, the first the general ones
    std::vector<Register> registers;
    auto groups = ScopeVariables("registers", "Registers");
    if (groups.empty()) return registers;
    auto values = groups.front().variablesReference > 0 ? Variables(groups.front().variablesReference) : groups;
    int number = 0;
    for (const auto& value : values) {
        Register reg;
        reg.name = value.name;
        reg.value = value.value;
        reg.number = number++;
        reg.category = RegisterCategory::General;
        registers.push_back(reg);
    }
    return registers;
}

MemoryRegion UCDAPDebuggerPlugin::ReadMemory(uint64_t address, size_t size) {
    MemoryRegion region;
    region.address = address;
    region.size = size;
    std::ostringstream reference;
    reference << "0x" << std::hex << address;
    std::string body, error;
    if (GetSessionState() != DebugSessionState::Paused ||
        !Call("readMemory", json{{"memoryReference", reference.str()}, {"count", size}}.dump(), &body, &error)) {
        region.isReadable = false;
        region.errorMessage = error;
        return region;
    }
    // base64
    const std::string data = Text(Parse(body), "data");
    static const std::string letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int bits = 0, value = 0;
    for (char c : data) {
        const size_t at = letters.find(c);
        if (at == std::string::npos) continue;
        value = (value << 6) | static_cast<int>(at);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            region.data.push_back(static_cast<uint8_t>((value >> bits) & 0xff));
        }
    }
    return region;
}

} // namespace CoderBox
} // namespace UltraCanvas
