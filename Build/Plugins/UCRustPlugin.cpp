// Apps/IDE/Build/Plugins/UCRustPlugin.cpp
// Rust/Cargo Compiler Plugin Implementation for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-27

#include "UCRustPlugin.h"
#include <algorithm>
#include <sstream>
#include <fstream>
#include <regex>
#include <cstdlib>
#include <chrono>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#endif

namespace UltraCanvas {
namespace CoderBox {

namespace {
// The text of the first string value under `key` in a line of rustc's or
// cargo's JSON (or of the first string in an array there), unescaped: a
// Windows path comes as "src\\main.rs", a quote as \", a character as \u00e9
bool JsonString(const std::string& json, const std::string& key, std::string& value) {
    const std::string quotedKey = "\"" + key + "\"";
    auto skipSpace = [&json](size_t i) {
        while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
        return i;
    };
    for (size_t pos = json.find(quotedKey); pos != std::string::npos; pos = json.find(quotedKey, pos + 1)) {
        size_t i = skipSpace(pos + quotedKey.size());
        if (i >= json.size() || json[i] != ':') continue;
        i = skipSpace(i + 1);
        if (i < json.size() && json[i] == '[') i = skipSpace(i + 1);
        if (i >= json.size() || json[i] != '"') continue;
        value.clear();
        for (++i; i < json.size() && json[i] != '"'; ++i) {
            if (json[i] != '\\' || i + 1 >= json.size()) { value.push_back(json[i]); continue; }
            const char e = json[++i];
            switch (e) {
                case 'n': value.push_back('\n'); break;
                case 't': value.push_back('\t'); break;
                case 'r': value.push_back('\r'); break;
                case 'b': value.push_back('\b'); break;
                case 'f': value.push_back('\f'); break;
                case 'u': {
                    auto hex = [&json](size_t at, unsigned& code) {
                        if (at + 4 > json.size()) return false;
                        code = 0;
                        for (size_t k = at; k < at + 4; ++k) {
                            const char c = json[k];
                            code <<= 4;
                            if (c >= '0' && c <= '9') code |= static_cast<unsigned>(c - '0');
                            else if (c >= 'a' && c <= 'f') code |= static_cast<unsigned>(c - 'a' + 10);
                            else if (c >= 'A' && c <= 'F') code |= static_cast<unsigned>(c - 'A' + 10);
                            else return false;
                        }
                        return true;
                    };
                    unsigned code = 0;
                    if (!hex(i + 1, code)) { value.push_back('u'); break; }
                    i += 4;
                    unsigned low = 0;
                    if (code >= 0xD800 && code < 0xDC00 && i + 6 < json.size() && json[i + 1] == '\\' &&
                        json[i + 2] == 'u' && hex(i + 3, low) && low >= 0xDC00 && low < 0xE000) {
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                        i += 6;
                    }
                    if (code < 0x80) value.push_back(static_cast<char>(code));
                    else if (code < 0x800) { value.push_back(static_cast<char>(0xC0 | (code >> 6))); value.push_back(static_cast<char>(0x80 | (code & 0x3F))); }
                    else if (code < 0x10000) { value.push_back(static_cast<char>(0xE0 | (code >> 12))); value.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F))); value.push_back(static_cast<char>(0x80 | (code & 0x3F))); }
                    else { value.push_back(static_cast<char>(0xF0 | (code >> 18))); value.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F))); value.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F))); value.push_back(static_cast<char>(0x80 | (code & 0x3F))); }
                    break;
                }
                default: value.push_back(e); break;   // \" \\ \/
            }
        }
        return true;
    }
    return false;
}

// rustc's and cargo's count of the errors it has just shown ("aborting due
// to 1 previous error", "could not compile `app` ... due to 1 previous
// error"): not one more
bool IsRustSummary(const std::string& message) {
    return message.rfind("aborting due to", 0) == 0 || message.rfind("could not compile", 0) == 0;
}
} // namespace

// ============================================================================
// UTILITY IMPLEMENTATIONS
// ============================================================================

RustTarget RustTarget::Parse(const std::string& triple) {
    RustTarget target;
    target.triple = triple;
    std::vector<std::string> parts;
    std::istringstream iss(triple);
    std::string part;
    while (std::getline(iss, part, '-')) parts.push_back(part);
    if (parts.size() >= 1) target.arch = parts[0];
    if (parts.size() >= 2) target.vendor = parts[1];
    if (parts.size() >= 3) target.os = parts[2];
    if (parts.size() >= 4) target.env = parts[3];
    return target;
}

RustPluginConfig RustPluginConfig::Default() {
    RustPluginConfig config;
#ifdef _WIN32
    std::string home = std::getenv("USERPROFILE") ? std::getenv("USERPROFILE") : "";
    std::string bin = home + "\\.cargo\\bin\\";
    config.rustcPath = bin + "rustc.exe";
    config.cargoPath = bin + "cargo.exe";
    config.rustupPath = bin + "rustup.exe";
    config.rustfmtPath = bin + "rustfmt.exe";
    config.clippyDriverPath = bin + "clippy-driver.exe";
#else
    std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
    std::string bin = home + "/.cargo/bin/";
    config.rustcPath = bin + "rustc";
    config.cargoPath = bin + "cargo";
    config.rustupPath = bin + "rustup";
    config.rustfmtPath = bin + "rustfmt";
    config.clippyDriverPath = bin + "clippy-driver";
#endif
    config.toolchain = RustToolchain::Stable;
    config.defaultEdition = RustEdition::Edition2021;
    config.defaultProfile = CargoBuildProfile::Dev;
    config.colorOutput = false;
    config.enableClippy = true;
    return config;
}

// ============================================================================
// CONSTRUCTOR / DESTRUCTOR
// ============================================================================

UCRustPlugin::UCRustPlugin() : pluginConfig(RustPluginConfig::Default()) { DetectInstallation(); }
UCRustPlugin::UCRustPlugin(const RustPluginConfig& config) : pluginConfig(config) { DetectInstallation(); }
UCRustPlugin::~UCRustPlugin() { Cancel(); if (buildThread.joinable()) buildThread.join(); }

// ============================================================================
// PLUGIN IDENTIFICATION
// ============================================================================

std::string UCRustPlugin::GetPluginName() const { return "Rust/Cargo Compiler Plugin"; }
std::string UCRustPlugin::GetPluginVersion() const { return "1.0.0"; }
CompilerType UCRustPlugin::GetCompilerType() const { return CompilerType::Rust; }
std::string UCRustPlugin::GetCompilerName() const {
    return versionInfo.channel.empty() ? "Rust" : "rustc " + versionInfo.ToString() + " (" + versionInfo.channel + ")";
}

// ============================================================================
// COMPILER DETECTION
// ============================================================================

bool UCRustPlugin::IsAvailable() { return installationDetected ? !cachedVersion.empty() : DetectInstallation(); }
std::string UCRustPlugin::GetCompilerPath() { return GetCargoExecutable(); }
void UCRustPlugin::SetCompilerPath(const std::string& path) { pluginConfig.cargoPath = path; installationDetected = false; DetectInstallation(); }
std::vector<std::string> UCRustPlugin::GetSupportedExtensions() const { return {"rs"}; }

bool UCRustPlugin::CanCompile(const std::string& filePath) const {
    size_t dot = filePath.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = filePath.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return ext == "rs";
}

std::string UCRustPlugin::GetCompilerVersion() {
    if (!cachedVersion.empty()) return cachedVersion;
    std::string output, error; int exitCode;
    if (ExecuteCommand({GetRustcExecutable(), "--version"}, output, error, exitCode)) {
        static const std::regex re(R"(rustc (\d+\.\d+\.\d+))");
        std::smatch m;
        if (std::regex_search(output, m, re)) cachedVersion = m[1].str();
    }
    return cachedVersion;
}

bool UCRustPlugin::DetectInstallation() {
    installationDetected = true;
    std::string output, error; int exitCode;
    std::vector<std::string> paths = {pluginConfig.cargoPath, "cargo",
#ifdef _WIN32
        "C:\\Users\\" + std::string(std::getenv("USERNAME") ? std::getenv("USERNAME") : "") + "\\.cargo\\bin\\cargo.exe"
#else
        "/usr/bin/cargo", "/usr/local/bin/cargo", std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/.cargo/bin/cargo"
#endif
    };
    for (const auto& p : paths) {
        if (p.empty()) continue;
        if (ExecuteCommand({p, "--version"}, output, error, exitCode) && exitCode == 0) {
            pluginConfig.cargoPath = p;
            size_t slash = p.rfind('/');
            if (slash == std::string::npos) slash = p.rfind('\\');
            if (slash != std::string::npos) {
                std::string bin = p.substr(0, slash + 1);
#ifdef _WIN32
                pluginConfig.rustcPath = bin + "rustc.exe";
                pluginConfig.rustupPath = bin + "rustup.exe";
                pluginConfig.rustfmtPath = bin + "rustfmt.exe";
#else
                pluginConfig.rustcPath = bin + "rustc";
                pluginConfig.rustupPath = bin + "rustup";
                pluginConfig.rustfmtPath = bin + "rustfmt";
#endif
            }
            GetCompilerVersion();
            GetVersionInfo();
            return true;
        }
    }
    return false;
}

UCRustPlugin::RustVersionInfo UCRustPlugin::GetVersionInfo() {
    if (versionInfo.major > 0) return versionInfo;
    std::string output, error; int exitCode;
    if (ExecuteCommand({GetRustcExecutable(), "--version", "--verbose"}, output, error, exitCode)) {
        std::istringstream iss(output); std::string line;
        while (std::getline(iss, line)) {
            std::smatch m;
            if (std::regex_search(line, m, std::regex(R"(rustc (\d+)\.(\d+)\.(\d+))"))) {
                versionInfo.major = std::stoi(m[1]); versionInfo.minor = std::stoi(m[2]); versionInfo.patch = std::stoi(m[3]);
            }
            if (line.find("release:") != std::string::npos) {
                versionInfo.channel = line.find("nightly") != std::string::npos ? "nightly" : 
                                      line.find("beta") != std::string::npos ? "beta" : "stable";
            }
            if (std::regex_search(line, m, std::regex(R"(commit-hash: ([a-f0-9]+))"))) versionInfo.commitHash = m[1];
            if (std::regex_search(line, m, std::regex(R"(host: (.+))"))) versionInfo.hostTriple = m[1];
            if (std::regex_search(line, m, std::regex(R"(LLVM version: (.+))"))) versionInfo.llvmVersion = m[1];
        }
    }
    return versionInfo;
}

// ============================================================================
// COMPILATION
// ============================================================================

void UCRustPlugin::CompileAsync(const std::vector<std::string>& files, const BuildConfiguration& cfg,
    std::function<void(const BuildResult&)> onComplete, std::function<void(const std::string&)> onLine, std::function<void(float)> onProg) {
    if (buildInProgress) {
        BuildResult r; r.success = false; r.errorCount = 1;
        r.messages.push_back({CompilerMessageType::Error, "", 0, 0, "", "Build already in progress"});
        if (onComplete) onComplete(r);
        return;
    }
    buildInProgress = true; cancelRequested = false;
    buildThread = std::thread([this, files, cfg, onComplete]() {
        BuildResult r = CompileSync(files, cfg); buildInProgress = false; if (onComplete) onComplete(r);
    });
}

BuildResult UCRustPlugin::CompileSync(const std::vector<std::string>& files, const BuildConfiguration& cfg) {
    BuildResult result; result.success = false;
    if (files.empty()) { result.messages.push_back({CompilerMessageType::Error, "", 0, 0, "", "No files"}); result.errorCount = 1; return result; }
    
    std::string dir; size_t slash = files[0].rfind('/');
    if (slash == std::string::npos) slash = files[0].rfind('\\');
    dir = slash != std::string::npos ? files[0].substr(0, slash) : ".";
    
    std::ifstream test(dir + "/Cargo.toml");
    if (test.good()) { test.close(); return CargoBuild(dir, cfg); }
    test.close();
    
    auto cmd = GenerateCommandLine(files, cfg);
    std::string out, err; int code;
    auto t1 = std::chrono::steady_clock::now();
    bool ok = ExecuteCommand(cmd, out, err, code);
    result.buildTimeSeconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - t1).count();
    
    if (!ok) { result.messages.push_back({CompilerMessageType::FatalError, "", 0, 0, "", "Failed to run rustc"}); result.errorCount = 1; return result; }
    
    std::istringstream iss(out + err); std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        if (line[0] == '{') ParseJsonDiagnostic(line, result.messages);
        else { auto m = ParseOutputLine(line); if (!m.message.empty()) result.messages.push_back(m); }
    }
    for (const auto& m : result.messages) {
        if (m.type == CompilerMessageType::Error || m.type == CompilerMessageType::FatalError) result.errorCount++;
        else if (m.type == CompilerMessageType::Warning) result.warningCount++;
    }
    // rustc speaks JSON here (--error-format=json): the Build tab gets the
    // diagnostics as text instead
    for (const auto& m : result.messages) result.rawOutput += m.Format() + "\n";
    result.exitCode = code;
    result.success = (code == 0);
    if (result.success) result.outputFile = cfg.outputName.empty() ? std::string() : cfg.GetOutputPath();   // the program Run starts
    return result;
}

void UCRustPlugin::Cancel() {
    cancelRequested = true;
    if (currentProcess) {
#ifdef _WIN32
        TerminateProcess(currentProcess, 1);
#else
        kill(static_cast<pid_t>(reinterpret_cast<intptr_t>(currentProcess)), SIGTERM);
#endif
        currentProcess = nullptr;
    }
}

bool UCRustPlugin::IsBuildInProgress() const { return buildInProgress; }

// ============================================================================
// OUTPUT PARSING
// ============================================================================

CompilerMessage UCRustPlugin::ParseOutputLine(const std::string& line) {
    CompilerMessage msg; msg.type = CompilerMessageType::Info; msg.message = line; msg.line = 0; msg.column = 0;
    std::smatch m;
    if (std::regex_search(line, m, std::regex(R"(^(error|warning|note|help)\[([A-Z]\d+)\]: (.+)$)"))) {
        msg.message = "[" + m[2].str() + "] " + m[3].str();
        std::string lvl = m[1]; msg.type = lvl == "error" ? CompilerMessageType::Error : lvl == "warning" ? CompilerMessageType::Warning : CompilerMessageType::Note;
    } else if (std::regex_search(line, m, std::regex(R"(^(error|warning|note|help): (.+)$)"))) {
        msg.message = m[2]; std::string lvl = m[1];
        msg.type = lvl == "error" ? CompilerMessageType::Error : lvl == "warning" ? CompilerMessageType::Warning : CompilerMessageType::Note;
        if (IsRustSummary(msg.message)) msg.type = CompilerMessageType::Info;
    } else if (std::regex_search(line, m, std::regex(R"(^\s*--> (.+):(\d+):(\d+)$)"))) {
        msg.filePath = m[1]; msg.line = std::stoi(m[2]); msg.column = std::stoi(m[3]); msg.message = "";
    }
    return msg;
}

void UCRustPlugin::ParseJsonDiagnostic(const std::string& json, std::vector<CompilerMessage>& msgs) {
    CompilerMessage msg; msg.type = CompilerMessageType::Info; std::smatch m;
    if (std::regex_search(json, m, std::regex(R"re("level"\s*:\s*"(\w+)")re"))) {
        std::string l = m[1]; msg.type = l == "error" ? CompilerMessageType::Error : l == "warning" ? CompilerMessageType::Warning : CompilerMessageType::Note;
    }
    JsonString(json, "message", msg.message);
    if (IsRustSummary(msg.message)) return;
    if (std::regex_search(json, m, std::regex(R"re("code"\s*:\s*\{\s*"code"\s*:\s*"([^"]+)")re"))) msg.message = "[" + m[1].str() + "] " + msg.message;
    JsonString(json, "file_name", msg.filePath);
    if (std::regex_search(json, m, std::regex(R"("line_start"\s*:\s*(\d+))"))) msg.line = std::stoi(m[1]);
    if (std::regex_search(json, m, std::regex(R"("column_start"\s*:\s*(\d+))"))) msg.column = std::stoi(m[1]);
    if (!msg.message.empty()) msgs.push_back(msg);
}

CargoBuildArtifact UCRustPlugin::ParseArtifact(const std::string& json) {
    CargoBuildArtifact a; std::smatch m;
    if (std::regex_search(json, m, std::regex(R"("package_id"\s*:\s*"([^"]+))"))) { a.packageName = m[1]; size_t sp = a.packageName.find(' '); if (sp != std::string::npos) a.packageName = a.packageName.substr(0, sp); }
    if (std::regex_search(json, m, std::regex(R"re("target"\s*:\s*\{[^}]*"name"\s*:\s*"([^"]+)")re"))) a.targetName = m[1];
    if (std::regex_search(json, m, std::regex(R"re("kind"\s*:\s*\[\s*"([^"]+)"\s*\])re"))) a.targetKind = m[1];
    JsonString(json, "filenames", a.filePath);   // the first: the program, or the library
    if (std::regex_search(json, m, std::regex(R"("fresh"\s*:\s*(true|false))"))) a.fresh = m[1] == "true";
    return a;
}

RustTestResult UCRustPlugin::ParseTestResult(const std::string& line) {
    RustTestResult r; std::smatch m;
    if (std::regex_search(line, m, std::regex(R"(test (\S+)\s+\.\.\.\s+(\w+))"))) {
        r.name = m[1]; size_t c = r.name.rfind("::"); if (c != std::string::npos) r.module = r.name.substr(0, c);
        std::string s = m[2]; r.status = s == "ok" ? RustTestResult::RustTestStatus::Passed : s == "FAILED" ? RustTestResult::RustTestStatus::Failed : s == "ignored" ? RustTestResult::RustTestStatus::Ignored : RustTestResult::RustTestStatus::Measured;
    }
    return r;
}

// ============================================================================
// COMMAND LINE
// ============================================================================

std::vector<std::string> UCRustPlugin::GenerateCommandLine(const std::vector<std::string>& files, const BuildConfiguration& cfg) {
    std::vector<std::string> args; args.push_back(GetRustcExecutable());
    args.push_back("--edition"); args.push_back(RustEditionToString(pluginConfig.defaultEdition));
    if (cfg.optimizationLevel > 0 || cfg.name == "Release") args.push_back("-O");
    if (cfg.debugSymbols || cfg.name == "Debug") args.push_back("-g");
    if (!cfg.outputName.empty()) { args.push_back("-o"); args.push_back(cfg.GetOutputPath()); }
    args.push_back("--error-format=json");
    args.push_back(pluginConfig.colorOutput ? "--color=always" : "--color=never");
    if (pluginConfig.warningsAsErrors) { args.push_back("-D"); args.push_back("warnings"); }
    for (const auto& a : cfg.extraArgs) args.push_back(a);
    for (const auto& f : files) args.push_back(f);
    return args;
}

std::string UCRustPlugin::GetRustcExecutable() const { return pluginConfig.rustcPath; }
std::string UCRustPlugin::GetCargoExecutable() const { return pluginConfig.cargoPath; }

std::vector<std::string> UCRustPlugin::GetCargoBaseArgs() const {
    std::vector<std::string> a; a.push_back(GetCargoExecutable());
    a.push_back(pluginConfig.colorOutput ? "--color=always" : "--color=never");
    if (pluginConfig.offline) a.push_back("--offline");
    if (pluginConfig.locked) a.push_back("--locked");
    if (pluginConfig.frozen) a.push_back("--frozen");
    return a;
}

// ============================================================================
// TOOLCHAIN MANAGEMENT
// ============================================================================

std::vector<std::string> UCRustPlugin::ListToolchains() {
    std::vector<std::string> tc; std::string out, err; int code;
    if (ExecuteCommand({pluginConfig.rustupPath, "toolchain", "list"}, out, err, code)) {
        std::istringstream iss(out); std::string line;
        while (std::getline(iss, line)) { if (!line.empty()) { size_t p = line.find(" (default)"); if (p != std::string::npos) line = line.substr(0, p); tc.push_back(line); } }
    }
    cachedToolchains = tc; return tc;
}

std::string UCRustPlugin::GetActiveToolchain() {
    std::string out, err; int code;
    if (ExecuteCommand({pluginConfig.rustupPath, "default"}, out, err, code)) { size_t sp = out.find(' '); return sp != std::string::npos ? out.substr(0, sp) : out; }
    return "";
}

bool UCRustPlugin::SetActiveToolchain(const std::string& tc) {
    std::string out, err; int code;
    if (ExecuteCommand({pluginConfig.rustupPath, "default", tc}, out, err, code) && code == 0) { cachedVersion.clear(); versionInfo = RustVersionInfo(); GetCompilerVersion(); GetVersionInfo(); return true; }
    return false;
}

bool UCRustPlugin::InstallToolchain(const std::string& tc, std::function<void(const std::string&)> cb) {
    std::string out, err; int code;
    bool ok = ExecuteCommand({pluginConfig.rustupPath, "toolchain", "install", tc}, out, err, code);
    if (cb) { cb(out); if (!err.empty()) cb(err); }
    return ok && code == 0;
}

bool UCRustPlugin::UpdateToolchains(std::function<void(const std::string&)> cb) {
    std::string out, err; int code;
    bool ok = ExecuteCommand({pluginConfig.rustupPath, "update"}, out, err, code);
    if (cb) { cb(out); if (!err.empty()) cb(err); }
    if (ok && code == 0) { cachedVersion.clear(); versionInfo = RustVersionInfo(); return true; }
    return false;
}

// ============================================================================
// TARGET MANAGEMENT
// ============================================================================

std::vector<RustTarget> UCRustPlugin::ListInstalledTargets() {
    std::vector<RustTarget> tgts; std::string out, err; int code;
    if (ExecuteCommand({pluginConfig.rustupPath, "target", "list", "--installed"}, out, err, code)) {
        std::istringstream iss(out); std::string line;
        while (std::getline(iss, line)) { if (!line.empty()) { RustTarget t = RustTarget::Parse(line); t.isInstalled = true; tgts.push_back(t); } }
    }
    return tgts;
}

std::vector<RustTarget> UCRustPlugin::ListAvailableTargets() {
    std::vector<RustTarget> tgts; std::string out, err; int code;
    if (ExecuteCommand({pluginConfig.rustupPath, "target", "list"}, out, err, code)) {
        std::istringstream iss(out); std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty()) { bool inst = line.find("(installed)") != std::string::npos; size_t p = line.find(" (installed)"); if (p != std::string::npos) line = line.substr(0, p); RustTarget t = RustTarget::Parse(line); t.isInstalled = inst; tgts.push_back(t); }
        }
    }
    return tgts;
}

bool UCRustPlugin::AddTarget(const std::string& tgt, std::function<void(const std::string&)> cb) {
    std::string out, err; int code;
    bool ok = ExecuteCommand({pluginConfig.rustupPath, "target", "add", tgt}, out, err, code);
    if (cb) { cb(out); if (!err.empty()) cb(err); }
    return ok && code == 0;
}

bool UCRustPlugin::RemoveTarget(const std::string& tgt) {
    std::string out, err; int code;
    return ExecuteCommand({pluginConfig.rustupPath, "target", "remove", tgt}, out, err, code) && code == 0;
}

void UCRustPlugin::SetConfig(const RustPluginConfig& cfg) {
    pluginConfig = cfg; installationDetected = false; cachedVersion.clear(); versionInfo = RustVersionInfo(); cachedToolchains.clear(); cachedTargets.clear(); DetectInstallation();
}

} // namespace CoderBox
} // namespace UltraCanvas
