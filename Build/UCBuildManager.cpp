// Apps/IDE/Build/UCBuildManager.cpp
// Build orchestration implementation for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-27
// Author: UltraCanvas Framework / ULTRA IDE

#include "UCBuildManager.h"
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
    
    // Remove build directory (platform-specific)
#ifdef _WIN32
    std::string cmd = "rmdir /s /q \"" + buildDir + "\" 2>nul";
#else
    std::string cmd = "rm -rf \"" + buildDir + "\" 2>/dev/null";
#endif
    
    int result = system(cmd.c_str());
    (void)result;  // Ignore result - directory might not exist
    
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
        if (std::filesystem::exists(binPath)) {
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
        if (!std::filesystem::exists(cachePath)) {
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
        std::filesystem::create_directories(std::filesystem::path(std::u8string(dir.begin(), dir.end())), dirError);
    }

    BuildResult result = plugin->CompileSync(pluginSources, buildConfig);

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
    std::string answer;
    auto collect = [&answer](const std::string& line) { if (answer.size() < 8192) answer += line + "\n"; };
    ProcessStopper stopper;
    std::atomic<bool> done{false};
    std::thread watchdog([&] {
        for (int i = 0; i < 100 && !done; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!done) stopper.Stop();
    });
    ExecuteProcess(path, args, "", collect, collect, &stopper);
    done = true;
    watchdog.join();
    std::transform(answer.begin(), answer.end(), answer.begin(), ::tolower);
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

namespace {
std::wstring WideFromUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), NULL, 0);
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}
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

int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback,
    ProcessStopper* stopper,
    const ProcessEnvironment& environment
) {
    // Build command line: the program too, which may be in a folder with a
    // space ("C:\Program Files\...")
    std::string cmdLine = QuoteWindowsArgument(command);
    for (const auto& arg : args) {
        cmdLine += " " + QuoteWindowsArgument(arg);
    }
    
    SECURITY_ATTRIBUTES saAttr;
    saAttr.nLength = sizeof(SECURITY_ATTRIBUTES);
    saAttr.bInheritHandle = TRUE;
    saAttr.lpSecurityDescriptor = NULL;
    
    HANDLE hStdOutRead, hStdOutWrite;
    HANDLE hStdErrRead, hStdErrWrite;
    
    CreatePipe(&hStdOutRead, &hStdOutWrite, &saAttr, 0);
    SetHandleInformation(hStdOutRead, HANDLE_FLAG_INHERIT, 0);
    
    CreatePipe(&hStdErrRead, &hStdErrWrite, &saAttr, 0);
    SetHandleInformation(hStdErrRead, HANDLE_FLAG_INHERIT, 0);
    
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.hStdError = hStdErrWrite;
    si.hStdOutput = hStdOutWrite;
    si.dwFlags |= STARTF_USESTDHANDLES;
    ZeroMemory(&pi, sizeof(pi));
    
    std::vector<char> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back('\0');
    
    // With a stopper the process starts suspended and is put in a job of its
    // own before it runs, so everything it starts is in the job too and Stop
    // ends them all, as the process group does on POSIX. That also matters
    // for the reads below: a compiler left running would hold the pipes open.
    HANDLE job = stopper ? CreateJobObjectA(NULL, NULL) : NULL;
    std::wstring environmentBlock = WindowsEnvironmentBlock(environment);

    BOOL success = CreateProcessA(
        NULL,
        cmdBuf.data(),
        NULL,
        NULL,
        TRUE,
        CREATE_NO_WINDOW | (job ? CREATE_SUSPENDED : 0) | (environmentBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT),
        environmentBlock.empty() ? NULL : environmentBlock.data(),
        workDir.empty() ? NULL : workDir.c_str(),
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
    
    // Read output: both pipes at once, as the POSIX version does with
    // select(). Read one after the other, a program that wrote more error
    // output than its pipe holds (a few KB) waited for room that only came
    // once its normal output had ended - which was never - and stalled
    // until it was stopped.
    // A line without its newline is held until the rest of it arrives; the
    // error output goes to outputCallback when there is no errorCallback.
    const std::function<void(const std::string&)>& errorSink = errorCallback ? errorCallback : outputCallback;
    std::string outputPending;
    std::string errorPending;
    auto split = [](std::string& pending, const char* data, size_t size,
                    const std::function<void(const std::string&)>& emit) {
        pending.append(data, size);
        size_t start = 0;
        size_t pos;
        while ((pos = pending.find('\n', start)) != std::string::npos) {
            std::string line = pending.substr(start, pos - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (emit) emit(line);
            start = pos + 1;
        }
        pending.erase(0, start);
    };
    ReadPipesTogether(
        hStdOutRead, hStdErrRead,
        [&](const char* data, size_t size) { split(outputPending, data, size, outputCallback); },
        [&](const char* data, size_t size) { split(errorPending, data, size, errorSink); });
    // The last lines, ended by the pipe rather than a newline. The error
    // output's was dropped before.
    auto flush = [](std::string& pending, const std::function<void(const std::string&)>& emit) {
        if (!pending.empty() && pending.back() == '\r') pending.pop_back();
        if (!pending.empty() && emit) emit(pending);
    };
    flush(outputPending, outputCallback);
    flush(errorPending, errorSink);
    
    WaitForSingleObject(pi.hProcess, INFINITE);
    
    DWORD exitCode;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    if (stopper) stopper->Detach();
    if (job) CloseHandle(job);   // what the program left running runs on
    
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hStdOutRead);
    CloseHandle(hStdErrRead);
    
    return static_cast<int>(exitCode);
}

bool CommandExists(const std::string& command) {
    std::string fullPath = FindCommand(command);
    return !fullPath.empty();
}

std::string FindCommand(const std::string& command) {
    // Check if command has extension
    std::string cmd = command;
    if (cmd.find('.') == std::string::npos) {
        cmd += ".exe";
    }
    
    // Check current directory
    if (GetFileAttributesA(cmd.c_str()) != INVALID_FILE_ATTRIBUTES) {
        char fullPath[MAX_PATH];
        GetFullPathNameA(cmd.c_str(), MAX_PATH, fullPath, NULL);
        return fullPath;
    }
    
    // Search PATH
    char pathEnv[32768];
    if (GetEnvironmentVariableA("PATH", pathEnv, sizeof(pathEnv)) > 0) {
        std::string path = pathEnv;
        size_t start = 0;
        size_t end;
        
        while ((end = path.find(';', start)) != std::string::npos) {
            std::string dir = path.substr(start, end - start);
            std::string fullPath = dir + "\\" + cmd;
            if (GetFileAttributesA(fullPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                return fullPath;
            }
            start = end + 1;
        }
        
        // Check last path component
        std::string dir = path.substr(start);
        std::string fullPath = dir + "\\" + cmd;
        if (GetFileAttributesA(fullPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return fullPath;
        }
    }
    
    return "";
}

std::string GetEnvVar(const std::string& name) {
    char buffer[32768];
    DWORD len = GetEnvironmentVariableA(name.c_str(), buffer, sizeof(buffer));
    if (len > 0 && len < sizeof(buffer)) {
        return std::string(buffer, len);
    }
    return "";
}

void SetEnvVar(const std::string& name, const std::string& value) {
    SetEnvironmentVariableA(name.c_str(), value.c_str());
}

#else  // POSIX

void ReadPipesTogether(int outputFd, int errorFd,
                       const std::function<void(const char* data, size_t size)>& onOutput,
                       const std::function<void(const char* data, size_t size)>& onError) {
    pollfd fds[2] = {{outputFd, POLLIN, 0}, {errorFd, POLLIN, 0}};
    int open = 0;
    for (auto& f : fds) {
        if (f.fd >= 0) ++open; else f.events = 0;
    }
    char buffer[4096];
    LineEndFilter filters[2] = {LineEndFilter(onOutput), LineEndFilter(onError)};
    while (open > 0) {
        if (poll(fds, 2, -1) < 0) {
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

int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback,
    ProcessStopper* stopper,
    const ProcessEnvironment& environment
) {
    int pipeOut[2];
    int pipeErr[2];
    
    if (pipe(pipeOut) == -1 || pipe(pipeErr) == -1) {
        return -1;
    }
    
    // Made before fork: the child only points environ at it
    std::vector<std::string> childEnvironment;
    std::vector<char*> childEnvironmentPointers;
    if (!environment.empty()) {
        childEnvironment = ChildEnvironment(environment);
        childEnvironmentPointers = EnvironmentPointers(childEnvironment);
    }
    
    pid_t pid = fork();
    
    if (pid == -1) {
        close(pipeOut[0]);
        close(pipeOut[1]);
        close(pipeErr[0]);
        close(pipeErr[1]);
        return -1;
    }
    
    if (pid == 0) {
        // Child process. With a stopper it leads a process group of its own,
        // so Stop ends what it starts as well (a shell's commands, make's
        // compilers).
        if (stopper) setpgid(0, 0);
        close(pipeOut[0]);
        close(pipeErr[0]);
        
        dup2(pipeOut[1], STDOUT_FILENO);
        dup2(pipeErr[1], STDERR_FILENO);
        
        close(pipeOut[1]);
        close(pipeErr[1]);
        
        if (!workDir.empty()) {
            if (chdir(workDir.c_str()) != 0) {
                _exit(127);
            }
        }
        
        // Build argument array
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(command.c_str()));
        for (const auto& arg : args) {
            argv.push_back(const_cast<char*>(arg.c_str()));
        }
        argv.push_back(nullptr);
        
        if (!childEnvironmentPointers.empty()) UseChildEnvironment(childEnvironmentPointers.data());
        execvp(command.c_str(), argv.data());
        _exit(127);
    }
    
    // Parent process
    close(pipeOut[1]);
    close(pipeErr[1]);
    if (stopper) {
        setpgid(pid, pid);   // the child does it too; whichever runs first
        stopper->Attach(pid);
    }
    std::chrono::steady_clock::time_point stopAsked{};
    
    // Read output
    char buffer[4096];
    std::string lineBuffer;
    ssize_t bytesRead;
    
    // Set non-blocking
    fcntl(pipeOut[0], F_SETFL, O_NONBLOCK);
    fcntl(pipeErr[0], F_SETFL, O_NONBLOCK);
    
    fd_set readfds;
    int maxfd = std::max(pipeOut[0], pipeErr[0]) + 1;
    
    bool outOpen = true;
    bool errOpen = true;
    
    while (outOpen || errOpen) {
        FD_ZERO(&readfds);
        if (outOpen) FD_SET(pipeOut[0], &readfds);
        if (errOpen) FD_SET(pipeErr[0], &readfds);
        
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 100000;  // 100ms timeout
        
        int ret = select(maxfd, &readfds, NULL, NULL, &tv);

        // Stopped and not gone two seconds after SIGTERM: SIGKILL.
        if (stopper && stopper->StopRequested()) {
            const auto now = std::chrono::steady_clock::now();
            if (stopAsked == std::chrono::steady_clock::time_point{}) {
                stopAsked = now;
            } else if (now - stopAsked > std::chrono::seconds(2)) {
                kill(-pid, SIGKILL);
            }
        }
        
        if (ret > 0) {
            if (outOpen && FD_ISSET(pipeOut[0], &readfds)) {
                bytesRead = read(pipeOut[0], buffer, sizeof(buffer) - 1);
                if (bytesRead > 0) {
                    buffer[bytesRead] = '\0';
                    lineBuffer += buffer;
                    
                    size_t pos;
                    while ((pos = lineBuffer.find('\n')) != std::string::npos) {
                        std::string line = lineBuffer.substr(0, pos);
                        if (outputCallback) {
                            outputCallback(line);
                        }
                        lineBuffer = lineBuffer.substr(pos + 1);
                    }
                } else if (bytesRead == 0) {
                    outOpen = false;
                }
            }
            
            if (errOpen && FD_ISSET(pipeErr[0], &readfds)) {
                bytesRead = read(pipeErr[0], buffer, sizeof(buffer) - 1);
                if (bytesRead > 0) {
                    buffer[bytesRead] = '\0';
                    std::string errBuffer = buffer;
                    
                    size_t pos;
                    while ((pos = errBuffer.find('\n')) != std::string::npos) {
                        std::string line = errBuffer.substr(0, pos);
                        if (errorCallback) {
                            errorCallback(line);
                        } else if (outputCallback) {
                            outputCallback(line);
                        }
                        errBuffer = errBuffer.substr(pos + 1);
                    }
                } else if (bytesRead == 0) {
                    errOpen = false;
                }
            }
        }
    }
    
    // Output remaining buffer
    if (!lineBuffer.empty() && outputCallback) {
        outputCallback(lineBuffer);
    }
    
    close(pipeOut[0]);
    close(pipeErr[0]);
    
    int status = 0;
    if (stopper) {
        // A program can close its output and run on: keep the stop working
        // until it has gone.
        while (waitpid(pid, &status, WNOHANG) == 0) {
            if (stopper->StopRequested()) {
                const auto now = std::chrono::steady_clock::now();
                if (stopAsked == std::chrono::steady_clock::time_point{}) stopAsked = now;
                else if (now - stopAsked > std::chrono::seconds(2)) kill(-pid, SIGKILL);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        stopper->Detach();
    } else {
        waitpid(pid, &status, 0);
    }
    
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);   // as a shell reports it: 143 for SIGTERM
    }
    
    return -1;
}

bool CommandExists(const std::string& command) {
    std::string fullPath = FindCommand(command);
    return !fullPath.empty();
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

} // namespace CoderBox
} // namespace UltraCanvas
