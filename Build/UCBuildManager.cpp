// Apps/IDE/Build/UCBuildManager.cpp
// Build orchestration implementation for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-27
// Author: UltraCanvas Framework / ULTRA IDE

#include "UCBuildManager.h"
#include "UCPathUtf8.h"
#include <cctype>
#include <condition_variable>
#include <sstream>
#include <cstdlib>
#include <cstring>
#include <array>
#include <chrono>
#include <atomic>
#include <algorithm>
#include <map>
#include <filesystem>
#include <thread>
#include <mutex>
#include <system_error>

// Platform-specific includes
#ifdef _WIN32
    #include <windows.h>
    #include <shellapi.h>   // CommandLineToArgvW
    #include <process.h>
#else
    #include <unistd.h>
    #include <sys/wait.h>
    #include <sys/types.h>
    #include <fcntl.h>
    #include <signal.h>
    #include <poll.h>
    #include <cerrno>
    #ifdef __APPLE__
        #include <crt_externs.h>   // _NSGetEnviron: environ is not linked into every image on macOS
    #else
extern char** environ;
    #endif
#endif

namespace UltraCanvas {
namespace CoderBox {

#ifndef _WIN32
namespace {
// The process's environment (environ), which exec*p passes to a program
char**& CurrentEnvironment() {
#ifdef __APPLE__
    return *_NSGetEnviron();
#else
    return environ;
#endif
}
} // namespace
#endif

// Number of parallel compiler jobs to pass to `cmake --build -j`. Leaves one
// core free so the IDE/desktop stays responsive; floors at 1 on single-core
// machines (and when hardware_concurrency() can't determine the count).
static int ComputeBuildJobs() {
    unsigned hc = std::thread::hardware_concurrency();
    return (hc >= 2) ? static_cast<int>(hc - 1) : 1;
}

namespace {
// Windows programs end their lines with CR LF, and the parsers read lines
// that end with LF alone (a CR left on "SyntaxError: ..." keeps it from being
// read as an error): ReadPipesTogether hands each piece over with its CR LFs
// made LFs. A CR at the end of a piece waits for what the next one starts with
class LineEndFilter {
public:
    explicit LineEndFilter(const std::function<void(const char*, size_t)>& sink) : sink(sink) {}

    void Feed(const char* data, size_t size) {
        if (!sink || size == 0) return;
        piece.clear();
        if (heldReturn) {
            heldReturn = false;
            if (data[0] != '\n') piece.push_back('\r');
        }
        for (size_t i = 0; i < size; ++i) {
            if (data[i] == '\r') {
                if (i + 1 == size) { heldReturn = true; break; }
                if (data[i + 1] == '\n') continue;
            }
            piece.push_back(data[i]);
        }
        if (!piece.empty()) sink(piece.data(), piece.size());
    }

    // The pipe closed: a CR still held was a CR on its own
    void Finish() {
        if (heldReturn && sink) sink("\r", 1);
        heldReturn = false;
    }

private:
    const std::function<void(const char*, size_t)>& sink;
    std::string piece;
    bool heldReturn = false;
};

#ifdef _WIN32
std::string Utf8FromWide(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), NULL, 0, NULL, NULL);
    std::string utf8(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), size, NULL, NULL);
    return utf8;
}
#endif

#ifdef _WIN32
std::wstring WideFromCodePage(const std::string& text, UINT codePage) {
    const int size = MultiByteToWideChar(codePage, 0, text.data(), static_cast<int>(text.size()), NULL, 0);
    if (size <= 0) return {};
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(codePage, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}
#endif

// The lines one program prints, as UTF-8. A line that is UTF-8 stays as it
// is. On Windows one that is not is in one of two code pages, by program:
// the ANSI code page (MinGW's gcc, javac, lua: what their C library writes)
// or the console's, the OEM one (cl, link, MSBuild, Free Pascal). The same
// path reads differently in each - "José" is "Jos\xE9" in 1252, "Jos\x82"
// in 437 - and a compiler prints the paths it was given: the reading that
// has the non-ASCII letters of the program's command line and folder wins,
// and stays for the lines with none of them. With nothing to go by, ANSI.
// Read as ANSI, cl's "src dir é\bad.cpp" was "src dir ‚\bad.cpp", a file
// the Errors tab could not open.
class ProgramText {
public:
    ProgramText() = default;
#ifdef _WIN32
    // what the program was given: its command line and its folder
    explicit ProgramText(const std::wstring& given) {
        for (wchar_t c : given) {
            if (c > 0x7F && knownLetters.find(c) == std::wstring::npos) knownLetters += c;
        }
    }
#endif

    std::string ToUtf8(const std::string& line) {
#ifdef _WIN32
        if (IsUtf8(line)) return line;
        const std::wstring ansi = WideFromCodePage(line, CP_ACP);
        if (knownLetters.empty() || GetACP() == GetOEMCP()) return ansi.empty() ? line : Utf8FromWide(ansi);
        const std::wstring oem = WideFromCodePage(line, CP_OEMCP);
        const size_t inAnsi = Known(ansi);
        const size_t inOem = Known(oem);
        if (inOem > inAnsi) chosen = CP_OEMCP;
        else if (inAnsi > inOem) chosen = CP_ACP;
        const std::wstring& wide = chosen == CP_OEMCP ? oem : ansi;
        return wide.empty() ? line : Utf8FromWide(wide);
#else
        return line;
#endif
    }

private:
#ifdef _WIN32
    size_t Known(const std::wstring& text) const {
        size_t count = 0;
        for (wchar_t c : text) {
            if (c > 0x7F && knownLetters.find(c) != std::wstring::npos) ++count;
        }
        return count;
    }

    std::wstring knownLetters;
    UINT chosen = CP_ACP;
#endif
};

// A stream's lines out of the pieces a pipe gives: each one handed over
// without its line end as soon as it is whole, however the reads split it;
// Finish() the last one, ended by the pipe instead of a newline
class LineSplitter {
public:
    LineSplitter(std::function<void(const std::string&)> emit, ProgramText& text)
        : emit(std::move(emit)), text(text) {}

    void Feed(const char* data, size_t size) {
        pending.append(data, size);
        size_t start = 0;
        size_t end;
        while ((end = pending.find('\n', start)) != std::string::npos) {
            Emit(pending.substr(start, end - start));
            start = end + 1;
        }
        pending.erase(0, start);
    }

    void Finish() {
        if (!pending.empty()) Emit(pending);
        pending.clear();
    }

private:
    void Emit(std::string line) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (emit) emit(text.ToUtf8(line));
    }

    std::function<void(const std::string&)> emit;
    ProgramText& text;   // the program's, for both its streams
    std::string pending;
};
} // namespace

std::string QuoteWindowsArgument(const std::string& arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) return arg;
    std::string quoted = "\"";
    size_t backslashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        if (c == '"') {
            quoted.append(backslashes * 2 + 1, '\\');   // each one doubled, and the quote escaped
        } else {
            quoted.append(backslashes, '\\');
        }
        backslashes = 0;
        quoted.push_back(c);
    }
    quoted.append(backslashes * 2, '\\');   // before the closing quote: doubled
    quoted.push_back('"');
    return quoted;
}

std::string WindowsCommandLine(const std::vector<std::string>& args) {
    std::string line;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) line.push_back(' ');
        line += QuoteWindowsArgument(args[i]);
    }
    return line;
}

// ============================================================================
// UCBUILDMANAGER IMPLEMENTATION
// ============================================================================

UCBuildManager& UCBuildManager::Instance() {
    static UCBuildManager instance;
    return instance;
}

UCBuildManager::UCBuildManager() {
    // Setup output callbacks
    buildOutput.onRawLine = [this](const std::string& line) {
        if (onOutputLine) {
            onOutputLine(line);
        }
    };
    
    buildOutput.onMessage = [this](const CompilerMessage& msg) {
        if (onCompilerMessage) {
            onCompilerMessage(msg);
        }
    };
}

UCBuildManager::~UCBuildManager() {
    Shutdown();
}

bool UCBuildManager::Initialize() {
    if (initialized) {
        return true;
    }
    
    shutdownRequested = false;
    
    // Start worker thread
    workerThread = std::thread(&UCBuildManager::WorkerThread, this);
    
    initialized = true;
    return true;
}

void UCBuildManager::Shutdown() {
    if (!initialized) {
        return;
    }
    
    // Request shutdown
    shutdownRequested = true;
    cancelRequested = true;
    buildStopper.Stop();
    
    // Wake up worker thread
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        queueCondition.notify_all();
    }
    
    // Wait for worker thread
    if (workerThread.joinable()) {
        workerThread.join();
    }
    
    initialized = false;
}

void UCBuildManager::WorkerThread() {
    while (!shutdownRequested) {
        BuildQueueItem item;
        
        // Wait for work
        {
            std::unique_lock<std::mutex> lock(queueMutex);
            queueCondition.wait(lock, [this] {
                return shutdownRequested || !buildQueue.empty();
            });
            
            if (shutdownRequested) {
                break;
            }
            
            if (buildQueue.empty()) {
                continue;
            }
            
            item = buildQueue.top();
            buildQueue.pop();
        }
        
        // Execute build
        ExecuteBuild(item);
    }
}

void UCBuildManager::BuildProject(std::shared_ptr<UCCoderBoxProject> project) {
    if (!project) return;
    
    BuildQueueItem item;
    item.project = project;
    item.job.projectPath = project->projectFilePath;
    item.job.configuration = project->GetActiveConfiguration();
    item.job.cleanBuild = false;
    item.priority = 10;
    item.queuedTime = std::chrono::steady_clock::now();
    
    // Get all source files
    auto sourceFiles = project->GetSourceFiles();
    for (const auto* file : sourceFiles) {
        item.job.sourceFiles.push_back(file->absolutePath);
    }
    
    QueueBuild(item);
}

void UCBuildManager::BuildFile(std::shared_ptr<UCCoderBoxProject> project, const std::string& filePath) {
    if (!project) return;

    BuildQueueItem item;
    item.project = project;
    item.job.projectPath = project->projectFilePath;
    item.job.configuration = project->GetActiveConfiguration();
    item.job.sourceFiles = {filePath};
    item.job.cleanBuild = false;
    item.job.isSingleFileBuild = true;   // explicit intent — see BuildJob doc
    item.priority = 20;  // Higher priority for single file
    item.queuedTime = std::chrono::steady_clock::now();

    QueueBuild(item);
}

void UCBuildManager::RebuildProject(std::shared_ptr<UCCoderBoxProject> project) {
    if (!project) return;
    
    BuildQueueItem item;
    item.project = project;
    item.job.projectPath = project->projectFilePath;
    item.job.configuration = project->GetActiveConfiguration();
    item.job.cleanBuild = true;
    item.priority = 5;
    item.queuedTime = std::chrono::steady_clock::now();
    
    auto sourceFiles = project->GetSourceFiles();
    for (const auto* file : sourceFiles) {
        item.job.sourceFiles.push_back(file->absolutePath);
    }
    
    QueueBuild(item);
}

void UCBuildManager::CleanProject(std::shared_ptr<UCCoderBoxProject> project) {
    if (!project) return;
    
    // For CMake projects, use cmake --build . --target clean
    if (project->cmake.enabled) {
        CMakeClean(project);
        return;
    }
    
    // For non-CMake, delete build directory contents
    SetState(BuildState::Cleaning);
    
    const auto& config = project->GetActiveConfiguration();
    std::string buildDir = project->GetAbsolutePath(config.outputDirectory);
    
    // Remove the build folder, which may not be there. Not through the shell
    // (rmdir /s /q, rm -rf): it read a UTF-8 folder in the ANSI code page on
    // Windows, and a quote in the name ended its argument.
    std::error_code removeError;
    std::filesystem::remove_all(PathFromUtf8(buildDir), removeError);
    
    SetState(BuildState::Finished);
    
    BuildEvent event(BuildEventType::BuildComplete);
    event.message = "Clean completed";
    EmitEvent(event);
}

void UCBuildManager::ProcessAndEmitLine(const std::string& line) {
    buildOutput.ProcessLine(line);
}

void UCBuildManager::CancelBuild() {
    if (buildInProgress) {
        cancelRequested = true;
        buildStopper.Stop();   // the cmake run in progress ends now
        {
            // A plugin's build ends through the plugin, which started its compiler
            std::lock_guard<std::mutex> lock(compilingPluginMutex);
            if (compilingPlugin) compilingPlugin->Cancel();
        }
        SetState(BuildState::Cancelling);
    }
}

void UCBuildManager::CancelAllBuilds() {
    CancelBuild();
    
    std::lock_guard<std::mutex> lock(queueMutex);
    while (!buildQueue.empty()) {
        buildQueue.pop();
    }
}

BuildResult UCBuildManager::CMakeConfigureInternal(std::shared_ptr<UCCoderBoxProject> project) {
    BuildResult result;
    if (!project || !project->cmake.enabled) {
        result.success = false;
        result.exitCode = -1;
        return result;
    }

    if (onBuildStart) {
        onBuildStart(project->name + " (CMake Configure)");
    }

    buildOutput.Clear();

    // Build cmake command
    std::vector<std::string> args;
    args.push_back("-B");
    args.push_back(project->cmake.buildDirectory);

    // Add generator if specified
    if (!project->cmake.generator.empty()) {
        args.push_back("-G");
        args.push_back(project->cmake.generator);
    }

    // Add variables
    for (const auto& var : project->cmake.variables) {
        args.push_back("-D" + var.first + "=" + var.second);
    }

    // Execute cmake
    int exitCode = ExecuteProcess(
        "cmake",
        args,
        project->rootDirectory,
        [this](const std::string& line) {
            ProcessAndEmitLine(line);
        },
        nullptr,
        &buildStopper
    );

    result.exitCode = exitCode;
    result.success = (exitCode == 0);
    result.messages = buildOutput.GetMessages();
    result.errorCount = buildOutput.GetErrorCount();
    result.warningCount = buildOutput.GetWarningCount();
    result.rawOutput = buildOutput.GetRawOutputString();
    return result;
}

void UCBuildManager::CMakeConfigure(std::shared_ptr<UCCoderBoxProject> project) {
    if (!project || !project->cmake.enabled) return;

    SetState(BuildState::Preparing);
    buildInProgress = true;
    currentProject = project;

    BuildResult result = CMakeConfigureInternal(project);

    {
        std::lock_guard<std::mutex> lock(resultMutex);
        lastResult = result;
    }

    SetState(result.success ? BuildState::Finished : BuildState::Failed);
    buildInProgress = false;
    currentProject = nullptr;

    if (onBuildComplete) {
        onBuildComplete(result);
    }
}

void UCBuildManager::QueueCMakeConfigure(std::shared_ptr<UCCoderBoxProject> project) {
    if (!project || !project->cmake.enabled) return;
    BuildQueueItem item;
    item.action = BuildQueueItem::Action::CMakeConfigure;
    item.project = project;
    item.job.projectPath = project->projectFilePath;
    item.priority = 10;
    item.queuedTime = std::chrono::steady_clock::now();
    QueueBuild(item);
}

void UCBuildManager::QueueCMakeBuildAll(std::shared_ptr<UCCoderBoxProject> project) {
    if (!project || !project->cmake.enabled) return;
    BuildQueueItem item;
    item.action = BuildQueueItem::Action::CMakeBuildAll;
    item.project = project;
    item.job.projectPath = project->projectFilePath;
    item.job.configuration = project->GetActiveConfiguration();
    item.priority = 10;
    item.queuedTime = std::chrono::steady_clock::now();
    QueueBuild(item);
}

void UCBuildManager::CMakeBuild(std::shared_ptr<UCCoderBoxProject> project, const std::string& target,
                                bool allTargets) {
    if (!project || !project->cmake.enabled) return;
    
    SetState(BuildState::Compiling);
    buildInProgress = true;
    cancelRequested = false;
    buildStopper.Reset();
    currentProject = project;
    
    std::string targetName = allTargets ? std::string()
                           : target.empty() ? project->cmake.activeTarget : target;
    
    if (onBuildStart) {
        onBuildStart(project->name + (targetName.empty() ? "" : " (" + targetName + ")"));
    }
    
    buildOutput.Clear();
    // GCC parser handles g++ output that comes through cmake/ninja/make
    buildOutput.SetParser(UCBuildOutput::GetParserForCompiler(CompilerType::GPlusPlus));
    auto startTime = std::chrono::steady_clock::now();

    // Build cmake command
    std::vector<std::string> args;
    args.push_back("--build");
    args.push_back(project->cmake.buildDirectory);

    if (!targetName.empty()) {
        args.push_back("--target");
        args.push_back(targetName);
    }

    // Add parallel jobs (capped at CPU cores - 1 so we don't spawn an
    // unbounded number of compiler processes; a bare "-j" means unlimited).
    args.push_back("-j");
    args.push_back(std::to_string(ComputeBuildJobs()));

    // Execute cmake --build
    int exitCode = ExecuteProcess(
        "cmake",
        args,
        project->rootDirectory,
        [this](const std::string& line) {
            if (cancelRequested) return;
            ProcessAndEmitLine(line);
        },
        nullptr,
        &buildStopper
    );
    
    auto endTime = std::chrono::steady_clock::now();
    double buildTime = std::chrono::duration<double>(endTime - startTime).count();

    BuildResult result;
    result.exitCode = exitCode;
    result.success = (exitCode == 0) && !cancelRequested;
    result.messages = buildOutput.GetMessages();
    result.errorCount = buildOutput.GetErrorCount();
    result.warningCount = buildOutput.GetWarningCount();
    result.rawOutput = buildOutput.GetRawOutputString();
    result.buildTimeSeconds = buildTime;

    // Report where the binary landed. ResolveExecutablePath() looks under the
    // active config's CMake build directory (cmake-build-debug/release) and
    // searches subdirectories, so the run/debug launchers can reuse the exact
    // same path instead of guessing.
    if (result.success) {
        std::string binPath = project->ResolveExecutablePath();
        std::error_code existsError;
        if (std::filesystem::exists(PathFromUtf8(binPath), existsError)) {
            result.outputFile = binPath;
            if (onOutputLine) onOutputLine("Output: " + binPath + "\n");
        }
    }
    
    {
        std::lock_guard<std::mutex> lock(resultMutex);
        lastResult = result;
    }
    
    if (cancelRequested) {
        SetState(BuildState::Idle);
        if (onBuildCancel) {
            onBuildCancel();
        }
    } else {
        SetState(result.success ? BuildState::Finished : BuildState::Failed);
        if (onBuildComplete) {
            onBuildComplete(result);
        }
    }
    
    buildInProgress = false;
    currentProject = nullptr;
}

void UCBuildManager::CMakeClean(std::shared_ptr<UCCoderBoxProject> project) {
    if (!project || !project->cmake.enabled) return;
    
    SetState(BuildState::Cleaning);
    
    std::vector<std::string> args;
    args.push_back("--build");
    args.push_back(project->cmake.buildDirectory);
    args.push_back("--target");
    args.push_back("clean");
    
    ExecuteProcess(
        "cmake",
        args,
        project->rootDirectory,
        [this](const std::string& line) {
            ProcessAndEmitLine(line);
        },
        nullptr,
        &buildStopper
    );

    SetState(BuildState::Finished);
}

void UCBuildManager::ExecuteBuild(const BuildQueueItem& item) {
    if (!item.project) return;
    
    buildInProgress = true;
    cancelRequested = false;
    buildStopper.Reset();
    currentProject = item.project;
    
    // CMake Configure on its own: CMakeConfigure reports like a build.
    if (item.action == BuildQueueItem::Action::CMakeConfigure) {
        CMakeConfigure(item.project);
        return;
    }

    // Use CMake build if enabled
    if (item.project->cmake.enabled && !item.job.IsSingleFileBuild()) {
        // Auto-configure if the build directory hasn't been initialized yet.
        std::string cachePath = item.project->rootDirectory + "/" +
                                item.project->cmake.buildDirectory +
                                "/CMakeCache.txt";
        std::error_code cacheError;
        if (!std::filesystem::exists(PathFromUtf8(cachePath), cacheError)) {
            BuildResult cfg = CMakeConfigureInternal(item.project);
            if (!cfg.success) {
                {
                    std::lock_guard<std::mutex> lock(resultMutex);
                    lastResult = cfg;
                }
                SetState(BuildState::Failed);
                buildInProgress = false;
                currentProject = nullptr;
                if (onBuildComplete) onBuildComplete(cfg);
                return;
            }
        }
        CMakeBuild(item.project, item.project->cmake.activeTarget,
                   item.action == BuildQueueItem::Action::CMakeBuildAll);
        return;
    }
    
    SetState(BuildState::Preparing);
    
    if (onBuildStart) {
        onBuildStart(item.project->name);
    }
    
    buildOutput.Clear();

    // Get compiler plugin. Right after startup CoderBox may still be looking
    // for the compilers (in the background): the build says so and waits
    auto& registry = UCCompilerPluginRegistry::Instance();
    if (registry.IsDetecting()) {
        if (onOutputLine) onOutputLine("Waiting for CoderBox to finish looking for compilers...");
        registry.WaitForDetection();
    }
    auto startTime = std::chrono::steady_clock::now();
    auto plugin = registry.GetPlugin(item.project->primaryCompiler);
    
    // A build that cannot start says why in the Build and Errors tabs, not
    // only in the result: no plugin for the project's language, or the
    // plugin did not find its compiler or interpreter
    auto failBeforeStart = [&](const std::string& text) {
        BuildResult result;
        result.success = false;
        result.exitCode = -1;

        CompilerMessage msg;
        msg.type = CompilerMessageType::Error;
        msg.message = text;
        msg.rawLine = text;
        result.messages.push_back(msg);
        result.errorCount = 1;
        result.rawOutput = text + "\n";

        if (onOutputLine) onOutputLine(text);
        if (onCompilerMessage) onCompilerMessage(msg);

        {
            std::lock_guard<std::mutex> lock(resultMutex);
            lastResult = result;
        }

        SetState(BuildState::Failed);
        buildInProgress = false;
        currentProject = nullptr;

        if (onBuildComplete) {
            onBuildComplete(result);
        }
    };

    if (!plugin) {
        failBeforeStart("No compiler plugin found for " +
                        CompilerTypeToString(item.project->primaryCompiler));
        return;
    }

    // The compiler the project names ("path" in its .ucproj), if it names one
    if (const std::string problem = UseProjectCompiler(*plugin, *item.project); !problem.empty()) {
        failBeforeStart(problem);
        return;
    }

    if (!plugin->IsAvailable()) {
        failBeforeStart("Compiler not available: " + plugin->GetCompilerName() +
                        " was not found on this computer. Install it, make sure it is on the PATH, and restart CoderBox");
        return;
    }

    // Set parser for this compiler
    buildOutput.SetParser(UCBuildOutput::GetParserForCompiler(plugin->GetCompilerType()));
    
    SetState(BuildState::Compiling);
    
    // Compile
    int totalFiles = static_cast<int>(item.job.sourceFiles.size());
    int completedFiles = 0;
    
    const std::vector<std::string> pluginSources = SourcesForPlugin(*plugin, item.job.sourceFiles);
    const CompilerType compilerType = plugin->GetCompilerType();
    const bool gccFamily = compilerType == CompilerType::GCC ||
                           compilerType == CompilerType::GPlusPlus ||
                           compilerType == CompilerType::Clang;

    // The output goes into the project ("build/debug" under its root), in a
    // folder that is there before the compiler writes to it
    const BuildConfiguration buildConfig = item.project->ResolveBuildConfiguration(item.job.configuration);
    if (!buildConfig.outputDirectory.empty()) {
        std::error_code dirError;
        const std::string& dir = buildConfig.outputDirectory;
        std::filesystem::create_directories(PathFromUtf8(dir), dirError);
    }

    {
        std::lock_guard<std::mutex> lock(compilingPluginMutex);
        compilingPlugin = plugin;   // what CancelBuild stops
    }
    // Stop pressed before the plugin's build began: it does not begin
    BuildResult result;
    if (!cancelRequested) result = plugin->CompileSync(pluginSources, buildConfig);
    {
        std::lock_guard<std::mutex> lock(compilingPluginMutex);
        compilingPlugin.reset();
    }

    // GCC and FreePascal output goes through the parser this build manager
    // has for it. The other languages' plugins read their compiler's output
    // themselves (rustc's JSON, Python's tracebacks ...): when such a plugin
    // found messages, those fill the Errors and Warnings tabs and its counts
    // stand, and its output is shown as it is, not read a second time
    const bool ownParser = gccFamily || compilerType == CompilerType::FreePascal;
    const bool pluginMessages = !ownParser && !result.messages.empty();

    // Stream the captured raw output line-by-line so the UI sees compiler
    // output (and parsed errors/warnings) just like it does for the CMake
    // path. CompileSync runs synchronously and only hands back the full
    // buffer, so we replay it here.
    auto emitLine = [&](const std::string& line) {
        if (!pluginMessages) {
            ProcessAndEmitLine(line);
        } else if (onOutputLine) {
            onOutputLine(StripTerminalEscapes(line));
        }
    };
    if (!result.rawOutput.empty()) {
        std::string buf;
        for (char c : result.rawOutput) {
            if (c == '\n') {
                emitLine(buf);
                buf.clear();
            } else if (c != '\r') {
                buf.push_back(c);
            }
        }
        if (!buf.empty()) emitLine(buf);
    }
    
    auto endTime = std::chrono::steady_clock::now();
    result.buildTimeSeconds = std::chrono::duration<double>(endTime - startTime).count();

    if (pluginMessages) {
        if (onCompilerMessage) {
            for (const auto& msg : result.messages) {
                if (msg.type != CompilerMessageType::Info) onCompilerMessage(msg);
            }
        }
    } else {
        result.errorCount = buildOutput.GetErrorCount();
        result.warningCount = buildOutput.GetWarningCount();
    }

    // Update messages from parser
    if (result.messages.empty()) {
        result.messages = buildOutput.GetMessages();
    }
    
    {
        std::lock_guard<std::mutex> lock(resultMutex);
        lastResult = result;
    }
    
    if (cancelRequested) {
        SetState(BuildState::Idle);
        if (onBuildCancel) {
            onBuildCancel();
        }
    } else {
        SetState(result.success ? BuildState::Finished : BuildState::Failed);
        if (onBuildComplete) {
            onBuildComplete(result);
        }
    }
    
    buildInProgress = false;
    currentProject = nullptr;
}

// What the program at @p path answers to @p args (its output and error
// output, at most 8 KB), within 10 seconds: a program that waits for input
// instead is stopped
static std::string AskProgram(const std::string& path, const std::vector<std::string>& args) {
    std::vector<std::string> commandLine = {path};
    commandLine.insert(commandLine.end(), args.begin(), args.end());
    RunOptions options;
    options.timeLimit = std::chrono::seconds(10);
    const ProgramRun run = RunProgram(commandLine, options);
    std::string answer = (run.output + run.error).substr(0, 8192);
    std::transform(answer.begin(), answer.end(), answer.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return answer;
}

std::string UCBuildManager::IdentifyCompilerKind(CompilerType type, const std::string& path) {
    if (type != CompilerType::CSharp) return {};
    // mcs, mono and csc name themselves ("Mono C# compiler version 6.8.0",
    // "Mono JIT compiler version ...", "Microsoft (R) Visual C# Compiler
    // version 4.8.0", which csc writes before it turns --version down);
    // dotnet answers with a version alone, and its --info lists its SDK
    const std::string answer = AskProgram(path, {"--version"});
    if (answer.find("mono c# compiler") != std::string::npos) return "mcs";
    if (answer.find("visual c# compiler") != std::string::npos) return "csc";
    if (answer.find("mono jit compiler") != std::string::npos) return "mono";
    const std::string info = AskProgram(path, {"--info"});
    if (info.find(".net sdk") != std::string::npos || info.find(".net core sdk") != std::string::npos) return "dotnet";
    return {};
}

// Whether the program at @p path is a compiler (or interpreter) of the kind
// @p type builds with: it is asked who it is (its version, which names it).
// The plugins would take nearly any program that answers.
static bool IsCompilerOfKind(CompilerType type, const std::string& path) {
    std::vector<std::string> args = {"--version"};
    std::vector<std::string> names;   // one of them in the answer, any case
    switch (type) {
        case CompilerType::GCC: case CompilerType::GPlusPlus: case CompilerType::Clang:
            args = {"-v"}; names = {"gcc version", "clang version"}; break;   // cc and c++ too
        case CompilerType::FreePascal: args = {"-i"}; names = {"free pascal"}; break;
        case CompilerType::Rust: names = {"cargo", "rustc"}; break;
        case CompilerType::Python: names = {"python"}; break;
        case CompilerType::Java: args = {"-version"}; names = {"javac"}; break;
        case CompilerType::Go: args = {"version"}; names = {"go version"}; break;
        case CompilerType::CSharp: return !UCBuildManager::IdentifyCompilerKind(type, path).empty();
        case CompilerType::Fortran: names = {"fortran", "ifort", "ifx", "flang"}; break;
        case CompilerType::Lua: args = {"-v"}; names = {"lua.org", "luajit", "luau", "moonscript"}; break;
        default: return true;   // a plugin from elsewhere: its own detection decides
    }

    const std::string answer = AskProgram(path, args);
    for (const auto& n : names) {
        if (answer.find(n) != std::string::npos) return true;
    }
    return false;
}

// The language a compiler type builds, as people name it
static std::string LanguageName(CompilerType type) {
    switch (type) {
        case CompilerType::GCC:        return "C";
        case CompilerType::GPlusPlus:
        case CompilerType::Clang:      return "C++";
        case CompilerType::FreePascal: return "Pascal";
        case CompilerType::CSharp:     return "C#";
        default:                       return CompilerTypeToString(type);
    }
}

// What each plugin found itself, kept the first time a project sets one of
// its own, and what was set last
static std::mutex compilerPathsMutex;
static std::map<CompilerType, std::string> foundPaths, foundKinds, setPaths;

std::string UCBuildManager::FoundCompilerPath(IUCCompilerPlugin& plugin) {
    std::lock_guard<std::mutex> lock(compilerPathsMutex);
    auto found = foundPaths.find(plugin.GetCompilerType());
    if (found != foundPaths.end()) return found->second;
    return plugin.IsAvailable() ? plugin.GetCompilerPath() : std::string();
}

std::string UCBuildManager::UseProjectCompiler(IUCCompilerPlugin& plugin, const UCCoderBoxProject& project) {
    std::lock_guard<std::mutex> lock(compilerPathsMutex);

    const CompilerType type = plugin.GetCompilerType();
    const std::string wanted = project.ResolveCompilerPath();
    auto set = setPaths.find(type);

    // A language with several kinds of compiler (C#): the kind the project
    // names, or the one the program says it is - not what its file is called
    const auto kinds = plugin.GetCompilerKinds();
    auto label = [&kinds](const std::string& id) {
        for (const auto& k : kinds) {
            if (k.first == id) return k.second;
        }
        return std::string();
    };
    const std::string named = kinds.empty() ? std::string() : project.compilerKind;   // one kind: nothing to name
    if (!named.empty() && label(named).empty()) {
        return "The kind of compiler this project names is not one CoderBox knows: " + named +
               " (the project's compiler, in Project > Properties)";
    }
    // What CoderBox found, kept the first time a project names another
    auto keepFound = [&] {
        if (foundPaths.find(type) == foundPaths.end()) {
            foundPaths[type] = plugin.GetCompilerPath();
            foundKinds[type] = plugin.GetCompilerKind();
        }
    };
    auto restoreFound = [&] {
        plugin.SetCompilerKind(foundKinds[type]);
        plugin.SetCompilerPath(foundPaths[type]);
        setPaths.erase(type);
    };

    if (wanted.empty() && named.empty()) {   // the compiler CoderBox found
        if (set != setPaths.end()) restoreFound();
        return {};
    }

    if (wanted.empty()) {
        // A kind and no compiler: the one of that kind CoderBox finds (Mono's
        // mcs on a computer where it finds the .NET SDK first)
        const std::string setting = std::string(1, '\x1f') + named;
        if (set != setPaths.end() && set->second == setting) return {};
        keepFound();
        plugin.SetCompilerKind(named);
        plugin.SetCompilerPath("");
        setPaths[type] = setting;
        if (!plugin.IsAvailable() || plugin.GetCompilerKind() != named) {
            restoreFound();
            return "CoderBox found no " + LanguageName(type) + " compiler of the kind this project names, " + label(named) +
                   ": name its path, or choose another Kind (the project's compiler, in Project > Properties)";
        }
        return {};
    }

    const std::filesystem::path file(std::u8string(wanted.begin(), wanted.end()));
    std::error_code ec;
    const bool there = file.has_parent_path() ? std::filesystem::is_regular_file(file, ec)
                                              : CommandExists(wanted);
    if (!there) {
        return "The compiler this project names was not found: " + wanted +
               " (Project > Properties sets it; leave it empty for the one CoderBox finds)";
    }
    const std::string setting = wanted + '\x1f' + named;
    if (set != setPaths.end() && set->second == setting) return {};

    std::string kind = named;
    if (!kinds.empty()) {
        if (kind.empty()) kind = IdentifyCompilerKind(type, wanted);
        if (kind.empty()) {
            return wanted + " did not say which " + LanguageName(type) + " compiler it is: choose its Kind "
                   "(the project's compiler, in Project > Properties)";
        }
    } else if (!IsCompilerOfKind(type, wanted)) {
        return wanted + " is not a " + LanguageName(type) + " compiler CoderBox can use (the project's compiler, in Project > Properties)";
    }

    keepFound();
    plugin.SetCompilerKind(kind);
    plugin.SetCompilerPath(wanted);
    setPaths[type] = setting;

    // A plugin that cannot use the file (not its compiler) falls back on one
    // it finds itself: say so rather than build with another compiler
    if (!plugin.IsAvailable() || plugin.GetCompilerPath() != wanted || plugin.GetCompilerKind() != kind) {
        // Another kind than the one named, by its own answer
        const std::string said = plugin.IsAvailable() && plugin.GetCompilerPath() == wanted
                                 ? label(plugin.GetCompilerKind()) : std::string();
        restoreFound();
        if (!said.empty()) {
            return wanted + " says it is " + said + ", not the kind this project names: choose its Kind "
                   "(the project's compiler, in Project > Properties)";
        }
        return wanted + " is not a " + LanguageName(type) + " compiler CoderBox can use (the project's compiler, in Project > Properties)";
    }
    return {};
}

std::vector<std::string> UCBuildManager::SourcesForPlugin(IUCCompilerPlugin& plugin,
                                                         const std::vector<std::string>& sourceFiles) {
    // A project's source list holds every language's sources: the compiler
    // gets only its own. GCC keeps the project's C and C++ files together
    // (a C++ project's .c files go to g++ too); any other plugin takes the
    // files it says it compiles
    const CompilerType compilerType = plugin.GetCompilerType();
    const bool gccFamily = compilerType == CompilerType::GCC ||
                           compilerType == CompilerType::GPlusPlus ||
                           compilerType == CompilerType::Clang;
    std::vector<std::string> sources;
    for (const auto& file : sourceFiles) {
        ProjectFileType fileType = DetectProjectFileType(file);
        bool cOrCpp = fileType == ProjectFileType::SourceC || fileType == ProjectFileType::SourceCpp;
        if ((gccFamily && cOrCpp) || plugin.CanCompile(file)) sources.push_back(file);
    }
    return sources;
}

size_t UCBuildManager::GetQueuedBuildCount() const {
    std::lock_guard<std::mutex> lock(queueMutex);
    return buildQueue.size();
}

void UCBuildManager::SetState(BuildState state) {
    BuildState oldState = currentState.exchange(state);
    
    if (oldState != state) {
        if (onStateChange) {
            onStateChange(state);
        }
        
        BuildEvent event(BuildEventType::StateChanged);
        event.state = state;
        event.message = BuildStateToString(state);
        EmitEvent(event);
    }
}

void UCBuildManager::SetProgress(float progress) {
    buildProgress = progress;
    
    if (onProgressChange) {
        onProgressChange(progress);
    }
    
    BuildEvent event(BuildEventType::BuildProgress);
    event.progress = progress;
    EmitEvent(event);
}

void UCBuildManager::EmitEvent(const BuildEvent& event) {
    if (onBuildEvent) {
        onBuildEvent(event);
    }
}

void UCBuildManager::QueueBuild(const BuildQueueItem& item) {
    if (!initialized) {
        Initialize();
    }
    
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        buildQueue.push(item);
    }
    
    queueCondition.notify_one();
}

// ============================================================================
// PROCESS UTILITIES
// ============================================================================

int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback
) {
    return ExecuteProcess(command, args, workDir, std::move(outputCallback), std::move(errorCallback), nullptr, {});
}

int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback,
    ProcessStopper* stopper
) {
    return ExecuteProcess(command, args, workDir, std::move(outputCallback), std::move(errorCallback), stopper, {});
}

void ProcessStopper::Detach() {
    std::lock_guard<std::mutex> lock(mutex);
#ifdef _WIN32
    process = nullptr;
    job = nullptr;
#else
    pid = -1;
#endif
}

#ifdef _WIN32

namespace {
// The job ends the process and every process it started (a build's make and
// compilers); without one, the process alone.
void TerminateProcessTree(void* process, void* job) {
    if (job) TerminateJobObject(static_cast<HANDLE>(job), 1);
    else if (process) TerminateProcess(static_cast<HANDLE>(process), 1);
}
} // namespace

void ProcessStopper::Attach(void* processHandle, void* jobHandle) {
    std::lock_guard<std::mutex> lock(mutex);
    process = processHandle;
    job = jobHandle;
    if (stopRequested) TerminateProcessTree(process, job);
}

void ProcessStopper::Stop() {
    std::lock_guard<std::mutex> lock(mutex);
    stopRequested = true;
    TerminateProcessTree(process, job);
}

void ReadPipesTogether(void* outputPipe, void* errorPipe,
                       const std::function<void(const char* data, size_t size)>& onOutput,
                       const std::function<void(const char* data, size_t size)>& onError) {
    std::mutex deliver;   // the two callbacks never run at once
    auto pump = [&deliver](HANDLE pipe, const std::function<void(const char*, size_t)>& sink) {
        char buffer[4096];
        DWORD bytesRead = 0;
        LineEndFilter filter(sink);
        while (ReadFile(pipe, buffer, sizeof(buffer), &bytesRead, NULL) && bytesRead > 0) {
            if (!sink) continue;   // still drained, or the program would stall
            std::lock_guard<std::mutex> lock(deliver);
            filter.Feed(buffer, static_cast<size_t>(bytesRead));
        }
        std::lock_guard<std::mutex> lock(deliver);
        filter.Finish();
    };
    // The error pipe on a thread of its own, the output pipe on this one.
    // Without a thread (none to be had), one after the other as before.
    std::thread errorReader;
    try {
        errorReader = std::thread(pump, static_cast<HANDLE>(errorPipe), std::cref(onError));
    } catch (const std::system_error&) {
    }
    pump(static_cast<HANDLE>(outputPipe), onOutput);
    if (errorReader.joinable()) {
        errorReader.join();
    } else {
        pump(static_cast<HANDLE>(errorPipe), onError);
    }
}

std::wstring WideFromUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), NULL, 0);
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

namespace {
// An entry's name: up to its first '=' after the first character (the
// current folder of each drive is kept as "=C:=C:\\...")
std::wstring EntryName(const std::wstring& entry) {
    const size_t equals = entry.find(L'=', 1);
    return equals == std::wstring::npos ? entry : entry.substr(0, equals);
}
bool SameName(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}
} // namespace

std::wstring WindowsEnvironmentBlock(const ProcessEnvironment& extra) {
    if (extra.empty()) return {};
    std::vector<std::wstring> entries;
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (const wchar_t* entry = block; *entry; entry += wcslen(entry) + 1) entries.emplace_back(entry);
        FreeEnvironmentStringsW(block);
    }
    for (const auto& [name, value] : extra) {
        const std::wstring wideName = WideFromUtf8(name);
        const std::wstring entry = wideName + L"=" + WideFromUtf8(value);
        auto same = std::find_if(entries.begin(), entries.end(),
                                 [&wideName](const std::wstring& e) { return SameName(EntryName(e), wideName); });
        if (same != entries.end()) *same = entry;
        else entries.push_back(entry);
    }
    std::stable_sort(entries.begin(), entries.end(), [](const std::wstring& a, const std::wstring& b) {
        const std::wstring na = EntryName(a), nb = EntryName(b);
        return CompareStringOrdinal(na.c_str(), static_cast<int>(na.size()), nb.c_str(), static_cast<int>(nb.size()), TRUE) == CSTR_LESS_THAN;
    });
    std::wstring result;
    for (const auto& entry : entries) {
        result += entry;
        result += L'\0';
    }
    result += L'\0';
    return result;
}

namespace {
// Starts the program and hands over its lines until it has ended: its exit
// code, or -1 with @p started false when it could not be started
int StartAndRead(const std::string& command, const std::vector<std::string>& args, const std::string& workDir,
                 const std::function<void(const std::string&)>& outputCallback,
                 const std::function<void(const std::string&)>& errorCallback,
                 ProcessStopper* stopper, const ProcessEnvironment& environment, bool& started) {
    started = false;
    // The command line - the program too, which may be in a folder with a
    // space ("C:\Program Files\...") - each part quoted as Windows splits it
    // again, then as UTF-16 for CreateProcessW, which keeps every character
    // of a UTF-8 path. CreateProcessA read its bytes in the ANSI code page:
    // "C:\Users\José" arrived as "C:\Users\JosÃ©", a folder that is not there.
    std::string cmdLine = QuoteWindowsArgument(command);
    for (const auto& arg : args) {
        cmdLine += " " + QuoteWindowsArgument(arg);
    }
    std::wstring wideCommandLine = WideFromUtf8(cmdLine);   // CreateProcessW may write to it
    const std::wstring wideWorkDir = WideFromUtf8(workDir);
    // The paths the program can print back: its command line and its folder
    // (this process's, when it is given none)
    std::wstring folder = wideWorkDir;
    if (folder.empty()) {
        const DWORD length = GetCurrentDirectoryW(0, NULL);
        if (length > 0) {
            folder.resize(length);
            folder.resize(GetCurrentDirectoryW(length, folder.data()));
        }
    }
    ProgramText text(wideCommandLine + L"\n" + folder);
    
    SECURITY_ATTRIBUTES saAttr;
    saAttr.nLength = sizeof(SECURITY_ATTRIBUTES);
    saAttr.bInheritHandle = TRUE;
    saAttr.lpSecurityDescriptor = NULL;
    
    HANDLE hStdOutRead, hStdOutWrite;
    HANDLE hStdErrRead, hStdErrWrite;
    if (!CreatePipe(&hStdOutRead, &hStdOutWrite, &saAttr, 0)) {
        return -1;
    }
    if (!CreatePipe(&hStdErrRead, &hStdErrWrite, &saAttr, 0)) {
        CloseHandle(hStdOutRead);
        CloseHandle(hStdOutWrite);
        return -1;
    }
    SetHandleInformation(hStdOutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hStdErrRead, HANDLE_FLAG_INHERIT, 0);
    
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.hStdError = hStdErrWrite;
    si.hStdOutput = hStdOutWrite;
    si.dwFlags |= STARTF_USESTDHANDLES;
    ZeroMemory(&pi, sizeof(pi));
    
    // With a stopper the process starts suspended and is put in a job of its
    // own before it runs, so everything it starts is in the job too and Stop
    // ends them all, as the process group does on POSIX. That also matters
    // for the reads below: a compiler left running would hold the pipes open.
    HANDLE job = stopper ? CreateJobObjectW(NULL, NULL) : NULL;
    std::wstring environmentBlock = WindowsEnvironmentBlock(environment);

    const BOOL success = CreateProcessW(
        NULL,
        wideCommandLine.data(),
        NULL,
        NULL,
        TRUE,
        CREATE_NO_WINDOW | (job ? CREATE_SUSPENDED : 0) | (environmentBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT),
        environmentBlock.empty() ? NULL : environmentBlock.data(),
        wideWorkDir.empty() ? NULL : wideWorkDir.c_str(),
        &si,
        &pi
    );
    
    CloseHandle(hStdOutWrite);
    CloseHandle(hStdErrWrite);
    
    if (!success) {
        if (job) CloseHandle(job);
        CloseHandle(hStdOutRead);
        CloseHandle(hStdErrRead);
        return -1;
    }
    started = true;
    if (job) {
        // A CoderBox started in a job that refuses nesting (before Windows 8)
        // cannot put the process in another: Stop ends the process alone.
        if (!AssignProcessToJobObject(job, pi.hProcess)) {
            CloseHandle(job);
            job = NULL;
        }
        ResumeThread(pi.hThread);
    }
    // Ending the processes closes the pipes' far ends, which ends the reads
    // below.
    if (stopper) stopper->Attach(pi.hProcess, job);
    
    // Both pipes at once (ReadPipesTogether): read one after the other, a
    // program that wrote more error output than its pipe holds (a few KB)
    // waited for room that only came once its normal output had ended - which
    // was never. The error output goes to outputCallback when there is no
    // errorCallback; the two are never called at once.
    LineSplitter outputLines(outputCallback, text);
    LineSplitter errorLines(errorCallback ? errorCallback : outputCallback, text);
    ReadPipesTogether(
        hStdOutRead, hStdErrRead,
        [&](const char* data, size_t size) { outputLines.Feed(data, size); },
        [&](const char* data, size_t size) { errorLines.Feed(data, size); });
    outputLines.Finish();
    errorLines.Finish();
    
    WaitForSingleObject(pi.hProcess, INFINITE);
    
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    if (stopper) stopper->Detach();
    if (job) CloseHandle(job);   // what the program left running runs on
    
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hStdOutRead);
    CloseHandle(hStdErrRead);
    
    return static_cast<int>(exitCode);
}
} // namespace

std::vector<std::string> CommandLineArgumentsUtf8(int argc, char* argv[]) {
    int count = 0;
    if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        std::vector<std::string> arguments;
        for (int i = 0; i < count; ++i) arguments.push_back(Utf8FromWide(wide[i]));
        LocalFree(wide);
        if (!arguments.empty()) return arguments;
    }
    return std::vector<std::string>(argv, argv + argc);
}

bool CommandExists(const std::string& command) {
    std::string fullPath = FindCommand(command);
    return !fullPath.empty();
}

std::string FindCommand(const std::string& command) {
    // A name without an extension is a program: name.exe
    std::string cmd = command;
    if (cmd.find('.') == std::string::npos) {
        cmd += ".exe";
    }
    std::error_code ec;
    const std::filesystem::path name = PathFromUtf8(cmd);
    
    // As given: a path, or a program in the current folder
    if (std::filesystem::is_regular_file(name, ec)) {
        return PathToUtf8(std::filesystem::absolute(name, ec));
    }
    
    // On the PATH, read as UTF-16 like every name here: a folder named in
    // another script than the ANSI code page's is still found
    const std::string path = GetEnvVar("PATH");
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(';', start);
        if (end == std::string::npos) end = path.size();
        std::string dir = path.substr(start, end - start);
        if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') dir = dir.substr(1, dir.size() - 2);
        if (!dir.empty()) {
            const std::filesystem::path candidate = PathFromUtf8(dir) / name;
            if (std::filesystem::is_regular_file(candidate, ec)) {
                return PathToUtf8(candidate);
            }
        }
        start = end + 1;
    }
    
    return "";
}

std::string GetEnvVar(const std::string& name) {
    // UTF-16 from the process's own environment: getenv and the A function
    // answer in the ANSI code page, which has no "é" on a Greek system and
    // no "Ж" on a German one
    const std::wstring wideName = WideFromUtf8(name);
    std::wstring value(260, L'\0');
    for (int attempt = 0; attempt < 4; ++attempt) {   // asked again if it grew meanwhile
        const DWORD n = GetEnvironmentVariableW(wideName.c_str(), value.data(), static_cast<DWORD>(value.size()));
        if (n == 0) return "";
        if (n < value.size()) {
            value.resize(n);
            return Utf8FromWide(value);
        }
        value.assign(n, L'\0');   // n: the size it needs, the terminator included
    }
    return "";
}

void SetEnvVar(const std::string& name, const std::string& value) {
    SetEnvironmentVariableW(WideFromUtf8(name).c_str(), WideFromUtf8(value).c_str());
}

#else  // POSIX

namespace {
// Reads both pipes until each is closed, handing each piece over as it
// arrives (CR LF as LF); @p tick, when given, also runs about every 100 ms
void ReadPipesUntilClosed(int outputFd, int errorFd,
                          const std::function<void(const char* data, size_t size)>& onOutput,
                          const std::function<void(const char* data, size_t size)>& onError,
                          const std::function<void()>& tick) {
    pollfd fds[2] = {{outputFd, POLLIN, 0}, {errorFd, POLLIN, 0}};
    int open = 0;
    for (auto& f : fds) {
        if (f.fd >= 0) ++open; else f.events = 0;
    }
    char buffer[4096];
    LineEndFilter filters[2] = {LineEndFilter(onOutput), LineEndFilter(onError)};
    while (open > 0) {
        const int ready = poll(fds, 2, tick ? 100 : -1);
        if (tick) tick();
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        for (int i = 0; i < 2; ++i) {
            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            const ssize_t n = read(fds[i].fd, buffer, sizeof(buffer));
            if (n > 0) {
                filters[i].Feed(buffer, static_cast<size_t>(n));   // still drained without a sink
            } else if (n == 0 || errno != EINTR) {
                fds[i].fd = -1;   // closed: poll leaves it out from now on
                --open;
            }
        }
    }
    for (auto& filter : filters) filter.Finish();
}

// A pipe whose ends close when a program is started (close-on-exec): one that
// another thread starts at the same moment would inherit them otherwise, hold
// the write end open, and the reads here would wait for that program to end
bool OpenPipe(int fds[2]) {
#ifdef __linux__
    return pipe2(fds, O_CLOEXEC) == 0;
#else
    if (pipe(fds) != 0) return false;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return true;
#endif
}

void ClosePipe(int fds[2]) {
    for (int i = 0; i < 2; ++i) {
        if (fds[i] >= 0) close(fds[i]);
        fds[i] = -1;
    }
}
} // namespace

void ReadPipesTogether(int outputFd, int errorFd,
                       const std::function<void(const char* data, size_t size)>& onOutput,
                       const std::function<void(const char* data, size_t size)>& onError) {
    ReadPipesUntilClosed(outputFd, errorFd, onOutput, onError, nullptr);
}

void ProcessStopper::Attach(int processId) {
    std::lock_guard<std::mutex> lock(mutex);
    pid = processId;
    if (stopRequested && pid > 0) kill(-pid, SIGTERM);
}

void ProcessStopper::Stop() {
    std::lock_guard<std::mutex> lock(mutex);
    stopRequested = true;
    // The child leads its own process group: what it started ends with it.
    if (pid > 0) kill(-pid, SIGTERM);
}

std::vector<std::string> ChildEnvironment(const ProcessEnvironment& extra) {
    std::vector<std::string> entries;
    for (char** entry = CurrentEnvironment(); entry && *entry; ++entry) entries.emplace_back(*entry);
    for (const auto& [name, value] : extra) {
        const std::string prefix = name + "=";
        auto same = std::find_if(entries.begin(), entries.end(),
                                 [&prefix](const std::string& e) { return e.compare(0, prefix.size(), prefix) == 0; });
        if (same != entries.end()) *same = prefix + value;
        else entries.push_back(prefix + value);
    }
    return entries;
}

std::vector<char*> EnvironmentPointers(std::vector<std::string>& entries) {
    std::vector<char*> pointers;
    pointers.reserve(entries.size() + 1);
    for (auto& entry : entries) pointers.push_back(entry.data());
    pointers.push_back(nullptr);
    return pointers;
}

void UseChildEnvironment(char** entries) {
    if (entries) CurrentEnvironment() = entries;   // exec*p passes environ on
}

namespace {
// Starts the program and hands over its lines until it has ended: its exit
// code, or -1 with @p started false when it could not be started
int StartAndRead(const std::string& command, const std::vector<std::string>& args, const std::string& workDir,
                 const std::function<void(const std::string&)>& outputCallback,
                 const std::function<void(const std::string&)>& errorCallback,
                 ProcessStopper* stopper, const ProcessEnvironment& environment, bool& started) {
    started = false;
    // Output, error output, and the start: the child writes why it could not
    // start the program (errno) to the last one, which a started program's
    // exec closes unwritten - so "not found" is not a program's exit code 127
    int pipeOut[2] = {-1, -1};
    int pipeErr[2] = {-1, -1};
    int startStatus[2] = {-1, -1};
    if (!OpenPipe(pipeOut) || !OpenPipe(pipeErr) || !OpenPipe(startStatus)) {
        ClosePipe(pipeOut);
        ClosePipe(pipeErr);
        ClosePipe(startStatus);
        return -1;
    }
    
    // Made before fork - the environment and the arguments: between fork and
    // exec a thread of CoderBox's may hold the allocator's lock, and the
    // child must not allocate
    std::vector<std::string> childEnvironment;
    std::vector<char*> childEnvironmentPointers;
    if (!environment.empty()) {
        childEnvironment = ChildEnvironment(environment);
        childEnvironmentPointers = EnvironmentPointers(childEnvironment);
    }
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(command.c_str()));
    for (const auto& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    
    pid_t pid = fork();
    if (pid == -1) {
        ClosePipe(pipeOut);
        ClosePipe(pipeErr);
        ClosePipe(startStatus);
        return -1;
    }
    
    if (pid == 0) {
        // Child process. With a stopper it leads a process group of its own,
        // so Stop ends what it starts as well (a shell's commands, make's
        // compilers). The pipes' own descriptors close at exec.
        if (stopper) setpgid(0, 0);
        dup2(pipeOut[1], STDOUT_FILENO);
        dup2(pipeErr[1], STDERR_FILENO);
        int failure = 0;
        if (!workDir.empty() && chdir(workDir.c_str()) != 0) {
            failure = errno;
        } else {
            if (!childEnvironmentPointers.empty()) UseChildEnvironment(childEnvironmentPointers.data());
            execvp(command.c_str(), argv.data());
            failure = errno;
        }
        const ssize_t written = write(startStatus[1], &failure, sizeof(failure));
        (void)written;
        _exit(127);
    }
    
    // Parent process
    close(pipeOut[1]);
    close(pipeErr[1]);
    close(startStatus[1]);
    int failure = 0;
    ssize_t got;
    do {
        got = read(startStatus[0], &failure, sizeof(failure));
    } while (got < 0 && errno == EINTR);
    close(startStatus[0]);
    if (got == static_cast<ssize_t>(sizeof(failure))) {
        close(pipeOut[0]);
        close(pipeErr[0]);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return -1;
    }
    started = true;
    if (stopper) {
        setpgid(pid, pid);   // the child does it too; whichever runs first
        stopper->Attach(pid);
    }
    
    // Stopped and not gone two seconds after SIGTERM: SIGKILL.
    std::chrono::steady_clock::time_point stopAsked{};
    auto escalate = [&] {
        if (!stopper || !stopper->StopRequested()) return;
        const auto now = std::chrono::steady_clock::now();
        if (stopAsked == std::chrono::steady_clock::time_point{}) {
            stopAsked = now;
        } else if (now - stopAsked > std::chrono::seconds(2)) {
            kill(-pid, SIGKILL);
        }
    };
    
    // Both pipes at once, a line at a time: each one whole however the reads
    // split it, the last one too when no newline ends it. The error output
    // goes to outputCallback when there is no errorCallback.
    ProgramText text;   // UTF-8 as it comes
    LineSplitter outputLines(outputCallback, text);
    LineSplitter errorLines(errorCallback ? errorCallback : outputCallback, text);
    ReadPipesUntilClosed(
        pipeOut[0], pipeErr[0],
        [&](const char* data, size_t size) { outputLines.Feed(data, size); },
        [&](const char* data, size_t size) { errorLines.Feed(data, size); },
        stopper ? std::function<void()>(escalate) : std::function<void()>());
    outputLines.Finish();
    errorLines.Finish();
    close(pipeOut[0]);
    close(pipeErr[0]);
    
    int status = 0;
    if (stopper) {
        // A program can close its output and run on: keep the stop working
        // until it has gone.
        while (waitpid(pid, &status, WNOHANG) == 0) {
            escalate();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        stopper->Detach();
    } else {
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);   // as a shell reports it: 143 for SIGTERM
    }
    return -1;
}
} // namespace

bool CommandExists(const std::string& command) {
    std::string fullPath = FindCommand(command);
    return !fullPath.empty();
}

std::vector<std::string> CommandLineArgumentsUtf8(int argc, char* argv[]) {
    return std::vector<std::string>(argv, argv + argc);   // bytes, UTF-8 by convention
}

std::string FindCommand(const std::string& command) {
    // If command contains path separator, check directly
    if (command.find('/') != std::string::npos) {
        if (access(command.c_str(), X_OK) == 0) {
            return command;
        }
        return "";
    }
    
    // Search PATH
    const char* pathEnv = getenv("PATH");
    if (!pathEnv) {
        pathEnv = "/usr/bin:/bin";
    }
    
    std::string path = pathEnv;
    size_t start = 0;
    size_t end;
    
    while ((end = path.find(':', start)) != std::string::npos) {
        std::string dir = path.substr(start, end - start);
        std::string fullPath = dir + "/" + command;
        if (access(fullPath.c_str(), X_OK) == 0) {
            return fullPath;
        }
        start = end + 1;
    }
    
    // Check last path component
    std::string dir = path.substr(start);
    std::string fullPath = dir + "/" + command;
    if (access(fullPath.c_str(), X_OK) == 0) {
        return fullPath;
    }
    
    return "";
}

std::string GetEnvVar(const std::string& name) {
    const char* value = getenv(name.c_str());
    return value ? value : "";
}

void SetEnvVar(const std::string& name, const std::string& value) {
    setenv(name.c_str(), value.c_str(), 1);
}

#endif

int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback,
    ProcessStopper* stopper,
    const ProcessEnvironment& environment
) {
    bool started = false;
    const int exitCode = StartAndRead(command, args, workDir, outputCallback, errorCallback, stopper, environment, started);
    return started ? exitCode : -1;
}

ProgramRun RunProgram(const std::vector<std::string>& commandLine, const RunOptions& options) {
    ProgramRun run;
    if (commandLine.empty()) return run;

    // A program with a time limit runs with a stopper of its own, which a
    // watchdog stops at the limit - or when the caller's is stopped: stopping
    // the caller's at the limit would also end what the caller runs next (the
    // rest of a build).
    ProcessStopper limitStopper;
    ProcessStopper* const callerStopper = options.stopper;
    const bool limited = options.timeLimit.count() > 0;
    ProcessStopper* stopper = limited ? &limitStopper : callerStopper;
    std::mutex endMutex;
    std::condition_variable ended;
    bool finished = false;
    std::atomic<bool> timedOut{false};
    std::thread watchdog;
    if (limited) {
        if (callerStopper && callerStopper->StopRequested()) limitStopper.Stop();
        try {
            watchdog = std::thread([&] {
                const auto deadline = std::chrono::steady_clock::now() + options.timeLimit;
                std::unique_lock<std::mutex> lock(endMutex);
                while (!finished) {
                    const auto now = std::chrono::steady_clock::now();
                    if (now >= deadline) {
                        timedOut = true;
                        limitStopper.Stop();
                        return;
                    }
                    if (callerStopper && callerStopper->StopRequested()) {
                        limitStopper.Stop();
                        return;
                    }
                    const auto step = callerStopper ? std::chrono::steady_clock::duration(std::chrono::milliseconds(100))
                                                    : deadline - now;
                    ended.wait_for(lock, (std::min)(step, deadline - now));
                }
            });
        } catch (const std::system_error&) {
            // No thread to be had: the program runs without its limit
            stopper = callerStopper;
        }
    }

    auto into = [](std::string& text) {
        return [&text](const std::string& line) {
            text += line;
            text += '\n';
        };
    };
    bool started = false;
    run.exitCode = StartAndRead(commandLine.front(), std::vector<std::string>(commandLine.begin() + 1, commandLine.end()),
                                options.workDir, into(run.output), into(run.error), stopper, options.environment, started);
    {
        std::lock_guard<std::mutex> lock(endMutex);
        finished = true;
    }
    ended.notify_all();
    if (watchdog.joinable()) watchdog.join();
    run.started = started;
    if (!started) run.exitCode = -1;
    run.timedOut = timedOut;
    return run;
}

bool RunCommand(const std::vector<std::string>& commandLine, std::string& output, std::string& error,
                int& exitCode, const RunOptions& options) {
    ProgramRun run = RunProgram(commandLine, options);
    output += run.output;
    error += run.error;
    exitCode = run.exitCode;
    return run.started;
}

PluginRuns::Scope::Scope(PluginRuns& runs) : runs(runs) {
    std::lock_guard<std::mutex> lock(runs.mutex);
    if (!runs.current) {
        runs.current = &stopper;
        runs.owner = std::this_thread::get_id();
        inCharge = true;
    }
}

PluginRuns::Scope::~Scope() {
    if (!inCharge) return;
    std::lock_guard<std::mutex> lock(runs.mutex);   // a Cancel stopping it has finished
    runs.current = nullptr;
}

void PluginRuns::Cancel() {
    std::lock_guard<std::mutex> lock(mutex);
    if (current) current->Stop();
}

ProcessStopper* PluginRuns::Stopper() {
    std::lock_guard<std::mutex> lock(mutex);
    return current && owner == std::this_thread::get_id() ? current : nullptr;
}

} // namespace CoderBox
} // namespace UltraCanvas
