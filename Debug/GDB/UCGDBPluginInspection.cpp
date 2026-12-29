// Apps/IDE/Debug/GDB/UCGDBPluginInspection.cpp
// GDB Plugin Inspection Functions for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-28
// Author: UltraCanvas Framework / ULTRA IDE

#include "UCGDBPlugin.h"
#include "../../Build/UCPathUtf8.h"
#include <sstream>
#include <iomanip>
#include <fstream>
#include <filesystem>
#include <cstdlib>

namespace UltraCanvas {
namespace CoderBox {

// ============================================================================
// THREADS
// ============================================================================

std::vector<ThreadInfo> UCGDBPlugin::GetThreads() {
    std::vector<ThreadInfo> threads;
    
    GDBMIRecord result = SendCommand("-thread-info");
    if (!result.IsSuccess()) return threads;
    
    auto threadsIt = result.results.find("threads");
    if (threadsIt == result.results.end() || !threadsIt->second.IsList()) {
        return threads;
    }
    
    for (const auto& threadVal : threadsIt->second.listValue) {
        if (threadVal.IsTuple()) {
            threads.push_back(ParseThreadResult(threadVal.tupleValue));
        }
    }
    
    auto currentIt = result.results.find("current-thread-id");
    if (currentIt != result.results.end()) {
        int currentId = std::stoi(currentIt->second.stringValue);
        for (auto& thread : threads) {
            thread.isCurrent = (thread.id == currentId);
        }
    }
    
    return threads;
}

ThreadInfo UCGDBPlugin::GetCurrentThread() {
    auto threads = GetThreads();
    for (const auto& thread : threads) {
        if (thread.isCurrent) return thread;
    }
    return threads.empty() ? ThreadInfo() : threads[0];
}

bool UCGDBPlugin::SwitchThread(int threadId) {
    GDBMIRecord result = SendCommand(GDBMICommandBuilder::ThreadSelect(threadId));
    if (result.IsSuccess()) {
        currentThreadId_ = threadId;
        return true;
    }
    return false;
}

ThreadInfo UCGDBPlugin::ParseThreadResult(const std::map<std::string, GDBMIValue>& thread) {
    ThreadInfo info;
    
    auto idIt = thread.find("id");
    if (idIt != thread.end()) info.id = std::stoi(idIt->second.stringValue);
    
    auto targetIdIt = thread.find("target-id");
    if (targetIdIt != thread.end()) info.name = targetIdIt->second.stringValue;
    
    auto stateIt = thread.find("state");
    if (stateIt != thread.end()) {
        info.state = (stateIt->second.stringValue == "stopped") ? 
            DebugSessionState::Paused : DebugSessionState::Running;
    }
    
    auto frameIt = thread.find("frame");
    if (frameIt != thread.end() && frameIt->second.IsTuple()) {
        const auto& frame = frameIt->second.tupleValue;
        auto funcIt = frame.find("func");
        if (funcIt != frame.end()) info.currentFunction = funcIt->second.stringValue;
        
        auto fileIt = frame.find("fullname");
        if (fileIt == frame.end()) fileIt = frame.find("file");
        if (fileIt != frame.end()) info.currentLocation.filePath = fileIt->second.stringValue;
        
        auto lineIt = frame.find("line");
        if (lineIt != frame.end()) info.currentLocation.line = std::stoi(lineIt->second.stringValue);
    }
    
    return info;
}

// ============================================================================
// STACK
// ============================================================================

std::vector<StackFrame> UCGDBPlugin::GetCallStack(int maxFrames) {
    return GetCallStack(currentThreadId_, maxFrames);
}

std::vector<StackFrame> UCGDBPlugin::GetCallStack(int threadId, int maxFrames) {
    std::vector<StackFrame> frames;
    
    if (threadId != currentThreadId_) SwitchThread(threadId);
    
    GDBMIRecord result = SendCommand(GDBMICommandBuilder::StackListFrames(maxFrames));
    if (!result.IsSuccess()) return frames;
    
    auto stackIt = result.results.find("stack");
    if (stackIt == result.results.end() || !stackIt->second.IsList()) return frames;
    
    for (const auto& frameVal : stackIt->second.listValue) {
        if (frameVal.IsTuple()) {
            auto frameIt = frameVal.tupleValue.find("frame");
            if (frameIt != frameVal.tupleValue.end() && frameIt->second.IsTuple()) {
                frames.push_back(ParseFrameResult(frameIt->second.tupleValue));
            } else {
                frames.push_back(ParseFrameResult(frameVal.tupleValue));
            }
        }
    }

    // -stack-list-frames carries no arguments: fetch them for the same frames in
    // one call (a single-frame query, GetCurrentFrame, does without).
    if (frames.size() > 1) {
        GDBMIRecord argsResult = SendCommand(
            "-stack-list-arguments --simple-values 0 " + std::to_string(frames.back().level));
        auto stackArgsIt = argsResult.results.find("stack-args");
        if (argsResult.IsSuccess() && stackArgsIt != argsResult.results.end() &&
            stackArgsIt->second.IsList()) {
            std::map<int, std::string> byLevel;
            for (const auto& frameVal : stackArgsIt->second.listValue) {
                if (!frameVal.IsTuple()) continue;
                const GDBMITuple* t = &frameVal.tupleValue;
                auto inner = t->find("frame");
                if (inner != t->end() && inner->second.IsTuple()) t = &inner->second.tupleValue;
                auto levelIt = t->find("level");
                auto argsIt = t->find("args");
                if (levelIt == t->end() || argsIt == t->end()) continue;
                byLevel[std::atoi(levelIt->second.stringValue.c_str())] =
                    SummarizeFrameArgs(argsIt->second);
            }
            for (auto& f : frames) {
                auto it = byLevel.find(f.level);
                if (it != byLevel.end()) f.args = it->second;
            }
        }
    }

    return frames;
}

// One-line summary of a frame's arguments for the call stack: "a, b, count=3".
// A value is shown only when it is short and plain (numbers, enums, chars,
// bools); pointers, references, strings and structs show just the name. The
// closure argument GDB passes to a lambda is left out.
std::string UCGDBPlugin::SummarizeFrameArgs(const GDBMIValue& argsList) {
    if (!argsList.IsList()) return "";
    std::string out;
    for (const auto& arg : argsList.listValue) {
        std::string name, value;
        if (arg.IsTuple()) {
            auto nameIt = arg.tupleValue.find("name");
            auto valueIt = arg.tupleValue.find("value");
            if (nameIt != arg.tupleValue.end()) name = nameIt->second.stringValue;
            if (valueIt != arg.tupleValue.end()) value = valueIt->second.stringValue;
        } else {
            name = arg.stringValue;   // print-values 0: a bare name
        }
        if (name.empty() || name == "__closure") continue;
        const bool plain = !value.empty() && value.size() <= 16 &&
                           value.rfind("0x", 0) != 0 && value.find('"') == std::string::npos &&
                           value[0] != '@' && value[0] != '{' && value[0] != '<';
        if (!out.empty()) out += ", ";
        out += plain ? (name + "=" + value) : name;
    }
    return out;
}

bool UCGDBPlugin::SwitchFrame(int frameLevel) {
    GDBMIRecord result = SendCommand("-stack-select-frame " + std::to_string(frameLevel));
    if (result.IsSuccess()) {
        currentFrameLevel_ = frameLevel;
        return true;
    }
    return false;
}

StackFrame UCGDBPlugin::GetCurrentFrame() {
    auto frames = GetCallStack(1);
    return frames.empty() ? StackFrame() : frames[0];
}

StackFrame UCGDBPlugin::ParseFrameResult(const std::map<std::string, GDBMIValue>& frame) {
    StackFrame sf;
    
    auto levelIt = frame.find("level");
    if (levelIt != frame.end()) sf.level = std::stoi(levelIt->second.stringValue);
    
    auto funcIt = frame.find("func");
    if (funcIt != frame.end()) sf.functionName = funcIt->second.stringValue;
    
    auto fileIt = frame.find("fullname");
    if (fileIt == frame.end()) fileIt = frame.find("file");
    if (fileIt != frame.end()) {
        sf.location.filePath = fileIt->second.stringValue;
        const size_t slash = sf.location.filePath.find_last_of("/\\");
        sf.location.fileName = (slash == std::string::npos)
            ? sf.location.filePath : sf.location.filePath.substr(slash + 1);
    }
    
    auto lineIt = frame.find("line");
    if (lineIt != frame.end()) sf.location.line = std::stoi(lineIt->second.stringValue);
    
    auto addrIt = frame.find("addr");
    if (addrIt != frame.end()) {
        sf.address = std::stoull(addrIt->second.stringValue, nullptr, 16);
    }
    
    auto argsIt = frame.find("args");
    if (argsIt != frame.end() && argsIt->second.IsList()) {
        sf.args = SummarizeFrameArgs(argsIt->second);
    }

    // Frames without debug info carry the library they are in ("from").
    auto fromIt = frame.find("from");
    if (fromIt != frame.end()) sf.moduleName = fromIt->second.stringValue;

    sf.hasDebugInfo = !sf.location.filePath.empty();
    sf.threadId = currentThreadId_;
    
    return sf;
}

// ============================================================================
// VARIABLES
// ============================================================================

std::vector<Variable> UCGDBPlugin::GetLocals() {
    std::vector<Variable> vars;

    // NOTE: varobjs are NOT reset here. They must survive across every fetch
    // within a single stop (each frame's args + locals), so expansion state can
    // be preserved when switching stack frames. The app resets them once per
    // stop via ResetVariableObjects() (on a thread where -var-delete is safe).
    GDBMIRecord result = SendCommand(GDBMICommandBuilder::StackListLocals(2));
    if (!result.IsSuccess()) return vars;
    
    auto localsIt = result.results.find("locals");
    if (localsIt == result.results.end() || !localsIt->second.IsList()) return vars;
    
    for (const auto& varVal : localsIt->second.listValue) {
        if (varVal.IsTuple()) {
            vars.push_back(ParseVariableResult(varVal.tupleValue));
        }
    }
    
    return vars;
}

std::vector<Variable> UCGDBPlugin::GetArguments() {
    std::vector<Variable> vars;
    
    // Only the selected frame: without a range GDB lists every frame from 0, so
    // a frame picked in the call stack would show frame 0's arguments.
    const std::string level = std::to_string(currentFrameLevel_);
    GDBMIRecord result = SendCommand("-stack-list-arguments 2 " + level + " " + level);
    if (!result.IsSuccess()) return vars;
    
    auto stackArgsIt = result.results.find("stack-args");
    if (stackArgsIt == result.results.end() || !stackArgsIt->second.IsList()) return vars;
    
    for (const auto& frameVal : stackArgsIt->second.listValue) {
        if (!frameVal.IsTuple()) continue;

        // Each entry is `frame={level="0",args=[...]}` — parsed as a tuple whose
        // key is "frame"; descend into it before looking for "args".
        const GDBMITuple* frameTuple = &frameVal.tupleValue;
        auto frameInner = frameTuple->find("frame");
        if (frameInner != frameTuple->end() && frameInner->second.IsTuple()) {
            frameTuple = &frameInner->second.tupleValue;
        }

        auto argsIt = frameTuple->find("args");
        if (argsIt == frameTuple->end() || !argsIt->second.IsList()) continue;

        for (const auto& argVal : argsIt->second.listValue) {
            if (argVal.IsTuple()) {
                vars.push_back(ParseVariableResult(argVal.tupleValue));
            }
        }
        break; // the range above holds just the selected frame
    }

    return vars;
}

std::vector<Variable> UCGDBPlugin::GetGlobals() {
    // GDB doesn't have a direct command for globals
    // Would need to parse symbol table
    return {};
}

EvaluationResult UCGDBPlugin::Evaluate(const std::string& expression) {
    // A plain value (hover, console, memory panel). The Watches tab asks for
    // EvaluationContext::Watch explicitly, which also gives type and children.
    return Evaluate(expression, EvaluationContext::Repl);
}

EvaluationResult UCGDBPlugin::Evaluate(const std::string& expression, EvaluationContext context) {
    EvaluationResult result;

    // A watch is a variable object in the selected frame: value, type and
    // (through variablesReference) expandable children, like a local.
    if (context == EvaluationContext::Watch) {
        result.variable.name = expression;
        std::string error;
        result.success = CreateVarObj(result.variable, expression, &error);
        if (!result.success) {
            // -var-create only says "unable to create variable object"; a plain
            // evaluation gives the reason ("No symbol \"orders\" in current
            // context.") - or a value, when only the varobj failed.
            GDBMIRecord plain = SendCommand(GDBMICommandBuilder::DataEvaluateExpression(expression));
            auto valueIt = plain.results.find("value");
            if (plain.IsSuccess() && valueIt != plain.results.end()) {
                result.success = true;
                result.variable.value = valueIt->second.stringValue;
            } else {
                const std::string why = plain.GetError();
                result.errorMessage = !why.empty() ? why : !error.empty() ? error : "cannot evaluate";
            }
        }
        AssignCategory(result.variable);
        return result;
    }
    
    GDBMIRecord response = SendCommand(
        GDBMICommandBuilder::DataEvaluateExpression(expression));
    
    if (response.IsError()) {
        result.success = false;
        result.errorMessage = response.GetError();
        return result;
    }
    
    result.success = true;
    auto valueIt = response.results.find("value");
    if (valueIt != response.results.end()) {
        result.variable.name = expression;
        result.variable.value = valueIt->second.stringValue;
    }
    
    return result;
}

bool UCGDBPlugin::SetVariable(const std::string& name, const std::string& value) {
    std::string cmd = "-gdb-set var " + name + "=" + value;
    GDBMIRecord result = SendCommand(cmd);
    return result.IsSuccess();
}

std::vector<Variable> UCGDBPlugin::ExpandVariable(int variablesReference) {
    auto it = variableObjects_.find(variablesReference);
    if (it == variableObjects_.end()) return {};
    return ListVarObjChildren(it->second);
}

std::vector<Variable> UCGDBPlugin::ListVarObjChildren(const std::string& varObjName) {
    std::vector<Variable> children;

    GDBMIRecord result = SendCommand(GDBMICommandBuilder::VarListChildren(varObjName));
    if (!result.IsSuccess()) return children;

    auto childrenIt = result.results.find("children");
    if (childrenIt == result.results.end() || !childrenIt->second.IsList()) return children;

    for (const auto& childVal : childrenIt->second.listValue) {
        if (!childVal.IsTuple()) continue;

        auto childIt = childVal.tupleValue.find("child");
        if (childIt == childVal.tupleValue.end() || !childIt->second.IsTuple()) continue;
        const std::map<std::string, GDBMIValue>& c = childIt->second.tupleValue;

        // GDB groups class members under synthetic "public"/"protected"/"private"
        // pseudo-children (reserved words -> never a real member/base name).
        // Splice their members in directly so the access grouping disappears.
        std::string exp, handle;
        auto e = c.find("exp");  if (e != c.end()) exp = e->second.stringValue;
        auto h = c.find("name"); if (h != c.end()) handle = h->second.stringValue;
        if ((exp == "public" || exp == "protected" || exp == "private") && !handle.empty()) {
            std::vector<Variable> members = ListVarObjChildren(handle);
            children.insert(children.end(), members.begin(), members.end());
            continue;
        }

        children.push_back(ParseVarObjChild(c));
    }

    return children;
}

void UCGDBPlugin::AssignCategory(Variable& v) {
    if (v.type.empty()) return;
    if (v.type.find('*') != std::string::npos) {
        v.category = VariableCategory::Pointer;
        v.isPointer = true;
    } else if (v.type.find('&') != std::string::npos) {
        v.category = VariableCategory::Reference;
        v.isReference = true;
    } else if (v.type.find('[') != std::string::npos) {
        v.category = VariableCategory::Array;
    } else if (v.type.find("struct") != std::string::npos) {
        v.category = VariableCategory::Struct;
    } else if (v.type.find("class") != std::string::npos) {
        v.category = VariableCategory::Class;
    } else if (v.type == "int" || v.type == "float" || v.type == "double" ||
               v.type == "char" || v.type == "bool" || v.type == "long") {
        v.category = VariableCategory::Primitive;
    }
}

void UCGDBPlugin::ResetVariableObjects() {
    for (const auto& kv : variableObjects_) {
        SendCommand(GDBMICommandBuilder::VarDelete(kv.second));
    }
    variableObjects_.clear();
    nextVariableRef_ = 1;
}

// ============================================================================
// VARIABLE SCOPES (for the "Variable Groups" view)
// ============================================================================

// GDB Python helper. Walks the selected frame's lexical blocks from innermost
// out to (and including) the function block, emitting one "name|declLine|nested"
// triple per in-scope variable/argument. nested=1 => declared in an inner block
// (current visibility context); nested=0 => function-level local/argument. The
// whole line is prefixed with CBSCOPES: so the C++ side can find it in the
// console stream. Any failure (no frame, no debug info) yields an empty payload.
static const char* kScopeHelperPy = R"PY(import gdb

def cb_scopes():
    try:
        block = gdb.selected_frame().block()
    except Exception:
        gdb.write("CBSCOPES:\n")
        return
    out = []
    seen = set()
    while block is not None:
        is_func = block.function is not None
        try:
            syms = list(block)
        except Exception:
            syms = []
        for sym in syms:
            if (sym.is_variable or sym.is_argument) and sym.name not in seen:
                seen.add(sym.name)
                line = sym.line if sym.line is not None else 0
                out.append("%s|%d|%d" % (sym.name, line, 0 if is_func else 1))
        if is_func:
            break
        block = block.superblock
    gdb.write("CBSCOPES:" + ";".join(out) + "\n")
)PY";

bool UCGDBPlugin::EnsureScopeHelper() {
    if (scopeHelperState_ == 1) return true;   // already sourced
    if (scopeHelperState_ == 2) return false;  // known-unavailable (no Python etc.)

    // Write the helper next to the OS temp dir (once). A write failure or a GDB
    // without Python is a hard "unavailable" — probed only this once.
    std::string path;
    try {
        namespace fs = std::filesystem;
        path = PathToUtf8(fs::temp_directory_path() / "coderbox_cb_scopes.py");
        std::ofstream f(PathFromUtf8(path), std::ios::trunc | std::ios::binary);
        if (!f) { scopeHelperState_ = 2; return false; }
        f << kScopeHelperPy;
        f.close();
        if (!f) { scopeHelperState_ = 2; return false; }
    } catch (...) {
        scopeHelperState_ = 2;
        return false;
    }

    // `source X.py` runs X as Python; it errors on a GDB built without Python
    // support, which is exactly the signal we want.
    GDBMIRecord r = SendCommand(
        "-interpreter-exec console \"source " + UCGDBMIParser::Escape(path) + "\"");
    if (r.IsError()) { scopeHelperState_ = 2; return false; }

    scopeHelperState_ = 1;
    return true;
}

std::vector<VariableScopeInfo> UCGDBPlugin::GetVariableScopes() {
    std::vector<VariableScopeInfo> scopes;

    // Only meaningful while stopped; and skip entirely if this GDB can't run the
    // Python helper (caller then falls back to a flat variable list).
    if (state_ != DebugSessionState::Paused) return scopes;
    if (!EnsureScopeHelper()) return scopes;

    // Reflects gdb.selected_frame(), which the app has already positioned via
    // SwitchFrame() for the frame being displayed.
    std::string out = SendCommandCaptureConsole(
        "-interpreter-exec console \"python cb_scopes()\"");

    const std::string tag = "CBSCOPES:";
    size_t pos = out.find(tag);
    if (pos == std::string::npos) return scopes;
    pos += tag.size();
    size_t end = out.find('\n', pos);
    std::string payload = out.substr(
        pos, end == std::string::npos ? std::string::npos : end - pos);

    // payload = "name|line|nested;name|line|nested;..."
    size_t i = 0;
    while (i < payload.size()) {
        size_t semi = payload.find(';', i);
        std::string tok = payload.substr(
            i, semi == std::string::npos ? std::string::npos : semi - i);
        i = (semi == std::string::npos) ? payload.size() : semi + 1;
        if (tok.empty()) continue;

        size_t b1 = tok.find('|');
        size_t b2 = (b1 == std::string::npos) ? std::string::npos
                                              : tok.find('|', b1 + 1);
        if (b1 == std::string::npos || b2 == std::string::npos) continue;

        VariableScopeInfo info;
        info.name = tok.substr(0, b1);
        try { info.declLine = std::stoi(tok.substr(b1 + 1, b2 - b1 - 1)); }
        catch (...) { info.declLine = 0; }
        info.nestedBlock = (tok.substr(b2 + 1) == "1");
        scopes.push_back(std::move(info));
    }
    return scopes;
}

// Top-level local/argument. -stack-list-locals/-arguments don't report a child
// count, so we create a GDB variable object (varobj) to discover whether the
// value is expandable (struct/class/pointer/array/container) and to get an
// authoritative type/value. Varobjs with children are kept for lazy expansion;
// leaf varobjs are deleted immediately so they don't accumulate.
Variable UCGDBPlugin::ParseVariableResult(const std::map<std::string, GDBMIValue>& var) {
    Variable v;

    auto nameIt = var.find("name");
    if (nameIt != var.end()) v.name = nameIt->second.stringValue;

    auto valueIt = var.find("value");
    if (valueIt != var.end()) v.value = valueIt->second.stringValue;

    auto typeIt = var.find("type");
    if (typeIt != var.end()) v.type = typeIt->second.stringValue;

    if (!v.name.empty()) CreateVarObj(v, v.name, nullptr);

    AssignCategory(v);
    return v;
}

// Create a variable object for an expression in the selected frame and fill v
// from it: type, value (kept if already set), and - when it has children - a
// variablesReference for ExpandVariable. A leaf's varobj is deleted at once.
// False (with GDB's message in *error) when the expression can't be evaluated.
bool UCGDBPlugin::CreateVarObj(Variable& v, const std::string& expr, std::string* error) {
    std::string varObjName = "var" + std::to_string(nextVariableRef_);
    GDBMIRecord created = SendCommand(GDBMICommandBuilder::VarCreate(varObjName, expr));
    if (!created.IsSuccess()) {
        if (error) *error = created.GetError();
        return false;
    }

    // Authoritative type/value from the varobj (fills gaps left by
    // -stack-list-locals, e.g. when it only returned a name).
    auto ct = created.results.find("type");
    if (ct != created.results.end() && !ct->second.stringValue.empty())
        v.type = ct->second.stringValue;
    auto cv = created.results.find("value");
    if (cv != created.results.end() && v.value.empty())
        v.value = cv->second.stringValue;

    int numchild = 0;
    auto nc = created.results.find("numchild");
    if (nc != created.results.end() && !nc->second.stringValue.empty())
        numchild = std::stoi(nc->second.stringValue);
    bool hasMore = false;
    auto hm = created.results.find("has_more");
    if (hm != created.results.end())
        hasMore = (hm->second.stringValue == "1");

    v.numChildren = numchild;
    v.hasChildren = (numchild > 0) || hasMore;

    if (v.hasChildren) {
        v.variablesReference = nextVariableRef_;
        variableObjects_[nextVariableRef_] = varObjName;
        nextVariableRef_++;
    } else {
        // Leaf: the varobj isn't needed for expansion.
        SendCommand(GDBMICommandBuilder::VarDelete(varObjName));
    }
    return true;
}

// A child returned by -var-list-children. The display name is the field's
// expression (`exp`), not the internal varobj handle (`name`). GDB already
// created a varobj for the child, so if it is itself expandable we register that
// existing handle directly — no new -var-create.
Variable UCGDBPlugin::ParseVarObjChild(const std::map<std::string, GDBMIValue>& child) {
    Variable v;

    auto expIt = child.find("exp");
    if (expIt != child.end()) v.name = expIt->second.stringValue;

    auto valueIt = child.find("value");
    if (valueIt != child.end()) v.value = valueIt->second.stringValue;

    auto typeIt = child.find("type");
    if (typeIt != child.end()) v.type = typeIt->second.stringValue;

    int numchild = 0;
    auto nc = child.find("numchild");
    if (nc != child.end() && !nc->second.stringValue.empty())
        numchild = std::stoi(nc->second.stringValue);
    bool hasMore = false;
    auto hm = child.find("has_more");
    if (hm != child.end())
        hasMore = (hm->second.stringValue == "1");

    v.numChildren = numchild;
    v.hasChildren = (numchild > 0) || hasMore;

    if (v.hasChildren) {
        auto handleIt = child.find("name");   // child's own varobj handle
        if (handleIt != child.end() && !handleIt->second.stringValue.empty()) {
            v.variablesReference = nextVariableRef_;
            variableObjects_[nextVariableRef_] = handleIt->second.stringValue;
            nextVariableRef_++;
        }
    }

    AssignCategory(v);
    return v;
}

// ============================================================================
// REGISTERS
// ============================================================================

std::vector<Register> UCGDBPlugin::GetRegisters() {
    std::vector<Register> registers;
    
    // Get register names first
    GDBMIRecord namesResult = SendCommand("-data-list-register-names");
    if (!namesResult.IsSuccess()) return registers;
    
    auto namesIt = namesResult.results.find("register-names");
    if (namesIt == namesResult.results.end() || !namesIt->second.IsList()) return registers;
    
    std::vector<std::string> names;
    for (const auto& nameVal : namesIt->second.listValue) {
        names.push_back(nameVal.stringValue);
    }
    
    // Get register values
    GDBMIRecord valuesResult = SendCommand("-data-list-register-values x");
    if (!valuesResult.IsSuccess()) return registers;
    
    auto valuesIt = valuesResult.results.find("register-values");
    if (valuesIt == valuesResult.results.end() || !valuesIt->second.IsList()) return registers;
    
    for (const auto& regVal : valuesIt->second.listValue) {
        if (!regVal.IsTuple()) continue;
        
        Register reg;
        
        auto numIt = regVal.tupleValue.find("number");
        auto valueIt = regVal.tupleValue.find("value");
        
        if (numIt != regVal.tupleValue.end() && valueIt != regVal.tupleValue.end()) {
            int regNum = std::stoi(numIt->second.stringValue);
            if (regNum >= 0 && regNum < static_cast<int>(names.size()) && 
                !names[regNum].empty()) {
                reg.name = names[regNum];
                reg.value = valueIt->second.stringValue;
                registers.push_back(reg);
            }
        }
    }
    
    return registers;
}

std::vector<Register> UCGDBPlugin::GetRegisters(RegisterCategory category) {
    // GDB doesn't categorize registers; return all
    return GetRegisters();
}

bool UCGDBPlugin::SetRegister(const std::string& name, const std::string& value) {
    std::string cmd = "-gdb-set $" + name + "=" + value;
    GDBMIRecord result = SendCommand(cmd);
    return result.IsSuccess();
}

// ============================================================================
// MEMORY
// ============================================================================

MemoryRegion UCGDBPlugin::ReadMemory(uint64_t address, size_t size) {
    MemoryRegion region;
    region.address = address;
    region.size = size;
    
    GDBMIRecord result = SendCommand(
        GDBMICommandBuilder::DataReadMemory(address, size));
    
    if (!result.IsSuccess()) return region;
    
    auto memoryIt = result.results.find("memory");
    if (memoryIt == result.results.end() || !memoryIt->second.IsList()) return region;
    
    for (const auto& blockVal : memoryIt->second.listValue) {
        if (!blockVal.IsTuple()) continue;
        
        auto contentsIt = blockVal.tupleValue.find("contents");
        if (contentsIt == blockVal.tupleValue.end()) continue;
        
        std::string hexData = contentsIt->second.stringValue;
        for (size_t i = 0; i < hexData.length(); i += 2) {
            if (i + 1 < hexData.length()) {
                uint8_t byte = static_cast<uint8_t>(
                    std::stoul(hexData.substr(i, 2), nullptr, 16));
                region.data.push_back(byte);
            }
        }
    }
    
    return region;
}

bool UCGDBPlugin::WriteMemory(uint64_t address, const std::vector<uint8_t>& data) {
    std::ostringstream hexData;
    for (uint8_t byte : data) {
        hexData << std::hex << std::setw(2) << std::setfill('0') 
                << static_cast<int>(byte);
    }
    
    std::ostringstream cmd;
    cmd << "-data-write-memory-bytes 0x" << std::hex << address 
        << " " << hexData.str();
    
    GDBMIRecord result = SendCommand(cmd.str());
    return result.IsSuccess();
}

// ============================================================================
// DISASSEMBLY
// ============================================================================

std::vector<DisassemblyLine> UCGDBPlugin::GetDisassembly(uint64_t address, int count) {
    std::vector<DisassemblyLine> lines;
    
    uint64_t endAddr = address + (count * 16); // Estimate
    GDBMIRecord result = SendCommand(
        GDBMICommandBuilder::DataDisassemble(address, endAddr));
    
    if (!result.IsSuccess()) return lines;
    
    auto asmIt = result.results.find("asm_insns");
    if (asmIt == result.results.end() || !asmIt->second.IsList()) return lines;
    
    for (const auto& lineVal : asmIt->second.listValue) {
        if (!lineVal.IsTuple()) continue;
        
        DisassemblyLine line;
        
        auto addrIt = lineVal.tupleValue.find("address");
        if (addrIt != lineVal.tupleValue.end()) {
            line.address = std::stoull(addrIt->second.stringValue, nullptr, 16);
        }
        
        auto instIt = lineVal.tupleValue.find("inst");
        if (instIt != lineVal.tupleValue.end()) {
            line.instruction = instIt->second.stringValue;
        }
        
        auto funcIt = lineVal.tupleValue.find("func-name");
        if (funcIt != lineVal.tupleValue.end()) {
            line.functionName = funcIt->second.stringValue;
        }
        
        lines.push_back(line);
        
        if (static_cast<int>(lines.size()) >= count) break;
    }
    
    return lines;
}

std::vector<DisassemblyLine> UCGDBPlugin::GetFunctionDisassembly(const std::string& functionName) {
    std::vector<DisassemblyLine> lines;
    
    std::string cmd = "-data-disassemble -f \"" + 
                      UCGDBMIParser::Escape(functionName) + "\" 0";
    GDBMIRecord result = SendCommand(cmd);
    
    if (!result.IsSuccess()) return lines;
    
    auto asmIt = result.results.find("asm_insns");
    if (asmIt == result.results.end() || !asmIt->second.IsList()) return lines;
    
    for (const auto& lineVal : asmIt->second.listValue) {
        if (!lineVal.IsTuple()) continue;
        
        DisassemblyLine line;
        
        auto addrIt = lineVal.tupleValue.find("address");
        if (addrIt != lineVal.tupleValue.end()) {
            line.address = std::stoull(addrIt->second.stringValue, nullptr, 16);
        }
        
        auto instIt = lineVal.tupleValue.find("inst");
        if (instIt != lineVal.tupleValue.end()) {
            line.instruction = instIt->second.stringValue;
        }
        
        line.functionName = functionName;
        lines.push_back(line);
    }
    
    return lines;
}

// ============================================================================
// MODULES
// ============================================================================

std::vector<ModuleInfo> UCGDBPlugin::GetModules() {
    std::vector<ModuleInfo> modules;
    
    GDBMIRecord result = SendCommand("-file-list-shared-libraries");
    if (!result.IsSuccess()) return modules;
    
    auto libsIt = result.results.find("shared-libraries");
    if (libsIt == result.results.end() || !libsIt->second.IsList()) return modules;
    
    for (const auto& libVal : libsIt->second.listValue) {
        if (!libVal.IsTuple()) continue;
        
        ModuleInfo mod;
        
        auto nameIt = libVal.tupleValue.find("target-name");
        if (nameIt != libVal.tupleValue.end()) {
            mod.path = nameIt->second.stringValue;
            size_t pos = mod.path.find_last_of("/\\");
            mod.name = (pos != std::string::npos) ? mod.path.substr(pos + 1) : mod.path;
        }
        
        auto fromIt = libVal.tupleValue.find("from");
        if (fromIt != libVal.tupleValue.end()) {
            mod.baseAddress = std::stoull(fromIt->second.stringValue, nullptr, 16);
        }
        
        auto toIt = libVal.tupleValue.find("to");
        if (toIt != libVal.tupleValue.end()) {
            uint64_t endAddr = std::stoull(toIt->second.stringValue, nullptr, 16);
            mod.size = endAddr - mod.baseAddress;
        }
        
        auto symbolsIt = libVal.tupleValue.find("symbols-loaded");
        if (symbolsIt != libVal.tupleValue.end()) {
            mod.hasDebugInfo = (symbolsIt->second.stringValue == "1");
        }
        
        modules.push_back(mod);
    }
    
    return modules;
}

// ============================================================================
// COMPLETIONS
// ============================================================================

std::vector<DebugCompletionItem> UCGDBPlugin::GetCompletions(const std::string& text, int column) {
    std::vector<DebugCompletionItem> completions;
    
    std::string cmd = "-complete \"" + UCGDBMIParser::Escape(text) + "\"";
    GDBMIRecord result = SendCommand(cmd);
    
    if (!result.IsSuccess()) return completions;
    
    auto matchesIt = result.results.find("matches");
    if (matchesIt == result.results.end() || !matchesIt->second.IsList()) return completions;
    
    for (const auto& matchVal : matchesIt->second.listValue) {
        if (matchVal.IsString()) {
            DebugCompletionItem item;
            item.label = matchVal.stringValue;
            item.insertText = matchVal.stringValue;
            completions.push_back(item);
        }
    }
    
    return completions;
}

} // namespace CoderBox
} // namespace UltraCanvas
