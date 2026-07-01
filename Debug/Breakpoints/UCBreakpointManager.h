// Apps/IDE/Debug/Breakpoints/UCBreakpointManager.h
// Breakpoint Manager for ULTRA IDE
// Reconstructed to match UCBreakpointManager.cpp's usage.
// Author: UltraCanvas Framework / ULTRA IDE
#pragma once

#include "../Types/UCDebugStructs.h"
#include "../Core/IUCDebuggerPlugin.h"
#include <string>
#include <vector>
#include <map>
#include <set>
#include <mutex>
#include <functional>
#include <cstdint>
#include <chrono>

namespace UltraCanvas {
namespace CoderBox {

// ============================================================================
// UCBreakpoint
// ============================================================================
//
// Thin wrapper around the plain `Breakpoint` data struct (Debug/Types) that
// exposes the getter/setter/factory/predicate surface used by the manager and
// the rest of the IDE. The wrapped struct is retrievable via GetData().
class UCBreakpoint {
public:
    UCBreakpoint() = default;
    explicit UCBreakpoint(const Breakpoint& data) : data_(data) {}

    // ---- Factories ---------------------------------------------------------
    static UCBreakpoint CreateLine(const std::string& file, int line) {
        UCBreakpoint bp;
        bp.data_.type = BreakpointType::LineBreakpoint;
        bp.data_.location = SourceLocation(file, line);
        return bp;
    }
    static UCBreakpoint CreateFunction(const std::string& functionName) {
        UCBreakpoint bp;
        bp.data_.type = BreakpointType::FunctionBreakpoint;
        bp.data_.functionName = functionName;
        return bp;
    }
    static UCBreakpoint CreateConditional(const std::string& file, int line,
                                          const std::string& condition) {
        UCBreakpoint bp;
        bp.data_.type = BreakpointType::ConditionalBreakpoint;
        bp.data_.location = SourceLocation(file, line);
        bp.data_.condition = condition;
        return bp;
    }
    static UCBreakpoint CreateLogpoint(const std::string& file, int line,
                                       const std::string& logMessage) {
        UCBreakpoint bp;
        bp.data_.type = BreakpointType::Logpoint;
        bp.data_.location = SourceLocation(file, line);
        bp.data_.logMessage = logMessage;
        return bp;
    }
    static UCBreakpoint CreateAddress(uint64_t address) {
        UCBreakpoint bp;
        bp.data_.type = BreakpointType::AddressBreakpoint;
        bp.data_.address = address;
        return bp;
    }

    // ---- Getters -----------------------------------------------------------
    int                GetId() const            { return data_.id; }
    int                GetDebuggerId() const     { return data_.debuggerId; }
    BreakpointType     GetType() const           { return data_.type; }
    const std::string& GetFile() const           { return data_.location.filePath; }
    int                GetLine() const           { return data_.location.line; }
    SourceLocation     GetLocation() const       { return data_.location; }
    const std::string& GetFunctionName() const   { return data_.functionName; }
    uint64_t           GetAddress() const        { return data_.address; }
    const std::string& GetCondition() const      { return data_.condition; }
    const std::string& GetLogMessage() const     { return data_.logMessage; }
    int                GetIgnoreCount() const     { return data_.ignoreCount; }
    int                GetHitCount() const        { return data_.hitCount; }
    bool               IsEnabled() const          { return data_.enabled; }
    bool               IsVerified() const         { return data_.verified; }
    const Breakpoint&  GetData() const            { return data_; }

    // ---- Setters -----------------------------------------------------------
    void SetId(int id)                           { data_.id = id; }
    void SetDebuggerId(int id)                    { data_.debuggerId = id; }
    void SetLocation(const SourceLocation& loc)   { data_.location = loc; }
    void SetCondition(const std::string& c)       { data_.condition = c; }
    void SetLogMessage(const std::string& m)      { data_.logMessage = m; }
    void SetIgnoreCount(int n)                    { data_.ignoreCount = n; }
    void SetEnabled(bool e)                       { data_.enabled = e; }
    void SetVerified(bool v)                      { data_.verified = v; }
    void SetState(BreakpointState s)              { data_.state = s; }
    void SetErrorMessage(const std::string& m)    { data_.errorMessage = m; }

    void IncrementHitCount() {
        ++data_.hitCount;
        data_.lastHitAt = std::chrono::system_clock::now();
    }

    // ---- Predicates --------------------------------------------------------
    bool MatchesLocation(const std::string& file, int line) const {
        return data_.location.filePath == file && data_.location.line == line;
    }
    bool MatchesFunction(const std::string& functionName) const {
        return data_.type == BreakpointType::FunctionBreakpoint &&
               data_.functionName == functionName;
    }
    bool MatchesAddress(uint64_t address) const {
        return data_.type == BreakpointType::AddressBreakpoint &&
               data_.address == address;
    }

private:
    Breakpoint data_;
};

// ============================================================================
// UCBreakpointManager
// ============================================================================
//
// Owns the set of user breakpoints, keyed by a local id. Synchronises them with
// the active debugger plugin and tracks the debugger-assigned id mapping so that
// backend events (verification, hits) can be routed back to the local record.
class UCBreakpointManager {
public:
    UCBreakpointManager();
    ~UCBreakpointManager();

    // ---- Creation ----------------------------------------------------------
    int AddBreakpoint(const std::string& file, int line);
    int AddFunctionBreakpoint(const std::string& functionName);
    int AddConditionalBreakpoint(const std::string& file, int line,
                                 const std::string& condition);
    int AddLogpoint(const std::string& file, int line, const std::string& logMessage);
    int AddAddressBreakpoint(uint64_t address);

    // ---- Removal -----------------------------------------------------------
    bool RemoveBreakpoint(int id);
    bool RemoveBreakpoint(const std::string& file, int line);
    void RemoveAllBreakpoints();
    void RemoveBreakpointsInFile(const std::string& file);
    int  ToggleBreakpoint(const std::string& file, int line);  // 0 = removed, else new id

    // ---- Access ------------------------------------------------------------
    UCBreakpoint*       GetBreakpoint(int id);
    const UCBreakpoint* GetBreakpoint(int id) const;
    UCBreakpoint*       GetBreakpointAt(const std::string& file, int line);
    const UCBreakpoint* GetBreakpointAt(const std::string& file, int line) const;

    std::vector<UCBreakpoint> GetAllBreakpoints() const;
    std::vector<Breakpoint>   GetAllBreakpointData() const;
    std::vector<UCBreakpoint> GetBreakpointsInFile(const std::string& file) const;
    std::set<int>             GetBreakpointLines(const std::string& file) const;

    bool   HasBreakpointAt(const std::string& file, int line) const;
    size_t GetBreakpointCount() const;

    // ---- Modification ------------------------------------------------------
    bool SetBreakpointEnabled(int id, bool enabled);
    bool SetBreakpointCondition(int id, const std::string& condition);
    bool SetBreakpointIgnoreCount(int id, int count);
    bool SetBreakpointLogMessage(int id, const std::string& logMessage);

    void UpdateBreakpoint(const Breakpoint& bp);   // from debugger backend
    void RecordBreakpointHit(int id);

    // ---- Debugger synchronisation -----------------------------------------
    void SyncToDebugger(IUCDebuggerPlugin* debugger);
    void OnDebuggerBreakpointUpdate(int debuggerId, bool verified, int actualLine);
    void ClearDebuggerIds();
    UCBreakpoint* FindByDebuggerId(int debuggerId);   // non-locking helper

    // ---- Persistence -------------------------------------------------------
    bool SaveToFile(const std::string& filePath) const;
    bool LoadFromFile(const std::string& filePath);
    std::string ToJson() const;
    bool FromJson(const std::string& json);

    // ---- Notifications -----------------------------------------------------
    std::function<void(const UCBreakpoint&)> onBreakpointAdd;
    std::function<void(int)>                 onBreakpointRemove;
    std::function<void(const UCBreakpoint&)> onBreakpointChange;
    std::function<void(const UCBreakpoint&)> onBreakpointHit;

private:
    int  GenerateId();
    void NotifyAdd(const UCBreakpoint& bp);
    void NotifyRemove(int id);
    void NotifyChange(const UCBreakpoint& bp);

    std::map<int, UCBreakpoint>          breakpoints_;     // localId -> breakpoint
    std::map<std::string, std::set<int>> fileBreakpoints_; // file -> localIds
    std::map<int, int>                   debuggerIdMap_;   // debuggerId -> localId
    int nextId_ = 1;

    mutable std::mutex mutex_;
};

} // namespace CoderBox
} // namespace UltraCanvas
