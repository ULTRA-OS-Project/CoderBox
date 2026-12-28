// Apps/IDE/Build/UCBuildManager.h
// Build orchestration with background execution for ULTRA IDE
// Version: 1.0.0
// Last Modified: 2025-12-27
// Author: UltraCanvas Framework / ULTRA IDE
#pragma once

#include "IUCCompilerPlugin.h"
#include "UCBuildOutput.h"
#include "../Project/UCCoderBoxProject.h"
#include <thread>
#include <mutex>
#include <queue>
#include <condition_variable>
#include <chrono>
#include <memory>
#include <functional>
#include <atomic>
#include <utility>

namespace UltraCanvas {
namespace CoderBox {

// Fork+exec a process and stream stdout/stderr line-by-line through callbacks.
// Implemented in UCBuildManager.cpp (platform-specific). Returns exit code,
// or -1 on spawn failure. Pass nullptr for errorCallback to merge stderr into
// stdout (errorCallback unset -> outputCallback receives both streams).
int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback);

// Lets another thread end a process ExecuteProcess started: Build > Stop for a
// running program or a build. Stop() ends the process (POSIX: its whole
// process group, SIGTERM and SIGKILL two seconds later; Windows:
// TerminateProcess); one asked to stop before it started is ended as it
// starts. One stopper per run.
class ProcessStopper {
public:
    void Stop();
    bool StopRequested() const { return stopRequested.load(); }
    void Reset() { stopRequested = false; }   // before the next run

    // ExecuteProcess's side: the process it started, and when it ended.
#ifdef _WIN32
    // jobHandle: the job the process was put in, which Stop ends as a whole
    // (nullptr: the process alone).
    void Attach(void* processHandle, void* jobHandle);
#else
    void Attach(int processId);
#endif
    void Detach();

private:
    std::mutex mutex;
    std::atomic<bool> stopRequested{false};
#ifdef _WIN32
    void* process = nullptr;
    void* job = nullptr;
#else
    int pid = -1;
#endif
};

// ExecuteProcess that a ProcessStopper can end (nullptr: like the one above).
int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback,
    ProcessStopper* stopper);

// Variables a child process gets on top of CoderBox's own environment, each
// in place of one of the same name: {{"DOTNET_NOLOGO", "1"}}. CoderBox's own
// environment does not change (SetEnvVar's would, for every child and every
// thread).
using ProcessEnvironment = std::vector<std::pair<std::string, std::string>>;

// ExecuteProcess with variables of its own for the program (empty: CoderBox's).
int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback,
    ProcessStopper* stopper,
    const ProcessEnvironment& environment);

#ifdef _WIN32
// The environment block CreateProcess takes with CREATE_UNICODE_ENVIRONMENT:
// CoderBox's own with @p extra on top (names in any case, as Windows has
// them), sorted by name as Windows keeps it. Empty when @p extra is: pass
// NULL then, and the child gets CoderBox's.
std::wstring WindowsEnvironmentBlock(const ProcessEnvironment& extra);
#else
// CoderBox's environment with @p extra on top, as NAME=VALUE strings: made
// before fork(), and set as the child's environ just before it execs.
std::vector<std::string> ChildEnvironment(const ProcessEnvironment& extra);
// Each string's pointer, then nullptr: what environ is
std::vector<char*> EnvironmentPointers(std::vector<std::string>& entries);
// In the child, between fork() and exec: the environment exec passes on
void UseChildEnvironment(char** entries);
#endif

// ============================================================================
// BUILD STATE
// ============================================================================

/**
 * @brief Current state of the build system
 */
enum class BuildState {
    Idle,               // No build in progress
    Preparing,          // Preparing build (gathering files, etc.)
    Compiling,          // Compilation in progress
    Linking,            // Linking in progress
    Cleaning,           // Clean operation in progress
    Cancelling,         // Build is being cancelled
    Finished,           // Build completed (check result for success)
    Failed              // Build failed with error
};

/**
 * @brief Convert BuildState to string
 */
inline std::string BuildStateToString(BuildState state) {
    switch (state) {
        case BuildState::Idle:          return "Idle";
        case BuildState::Preparing:     return "Preparing";
        case BuildState::Compiling:     return "Compiling";
        case BuildState::Linking:       return "Linking";
        case BuildState::Cleaning:      return "Cleaning";
        case BuildState::Cancelling:    return "Cancelling";
        case BuildState::Finished:      return "Finished";
        case BuildState::Failed:        return "Failed";
        default:                        return "Unknown";
    }
}

// ============================================================================
// BUILD EVENT
// ============================================================================

/**
 * @brief Types of build events
 */
enum class BuildEventType {
    BuildStarted,
    BuildProgress,
    BuildOutput,
    CompilerMessage,
    BuildComplete,
    BuildCancelled,
    BuildFailed,
    StateChanged
};

/**
 * @brief Build event data
 */
struct BuildEvent {
    BuildEventType type;
    std::string message;
    float progress = 0.0f;
    CompilerMessage compilerMessage;
    BuildResult result;
    BuildState state = BuildState::Idle;
    std::chrono::steady_clock::time_point timestamp;
    
    BuildEvent(BuildEventType t) : type(t), timestamp(std::chrono::steady_clock::now()) {}
};

// ============================================================================
// BUILD QUEUE ITEM
// ============================================================================

/**
 * @brief Extended build job with additional metadata
 */
struct BuildQueueItem {
    // What the worker does with the project: build it (CMake: the active
    // target), or for a CMake project only configure it, or build every
    // target (Build > CMake Configure / CMake Build).
    enum class Action { Build, CMakeConfigure, CMakeBuildAll };
    Action action = Action::Build;
    BuildJob job;
    std::shared_ptr<UCCoderBoxProject> project;
    int priority = 0;                       // Higher = more priority
    std::chrono::steady_clock::time_point queuedTime;
    
    bool operator<(const BuildQueueItem& other) const {
        return priority < other.priority;
    }
};

// ============================================================================
// BUILD MANAGER
// ============================================================================

/**
 * @brief Singleton class managing all build operations
 * 
 * The UCBuildManager handles:
 * - Build queue management
 * - Background build execution
 * - CMake integration
 * - Compiler plugin coordination
 * - Build output collection and distribution
 */
class UCBuildManager {
public:
    /**
     * @brief Get singleton instance
     */
    static UCBuildManager& Instance();
    
    // ===== BUILD OPERATIONS =====
    
    /**
     * @brief Build entire project
     * @param project Project to build
     */
    void BuildProject(std::shared_ptr<UCCoderBoxProject> project);
    
    /**
     * @brief Build a single file
     * @param project Project containing the file
     * @param filePath Path to file to compile
     */
    void BuildFile(std::shared_ptr<UCCoderBoxProject> project, const std::string& filePath);
    
    /**
     * @brief Rebuild project (clean + build)
     * @param project Project to rebuild
     */
    void RebuildProject(std::shared_ptr<UCCoderBoxProject> project);
    
    /**
     * @brief Clean project (remove build artifacts)
     * @param project Project to clean
     */
    void CleanProject(std::shared_ptr<UCCoderBoxProject> project);
    
    /**
     * @brief Cancel current build
     */
    void CancelBuild();
    
    /**
     * @brief Cancel all queued builds
     */
    void CancelAllBuilds();
    
    // ===== CMAKE OPERATIONS =====
    
    /**
     * @brief Run CMake configure step
     * @param project Project with CMake configuration
     */
    void CMakeConfigure(std::shared_ptr<UCCoderBoxProject> project);
    
    /**
     * @brief Build CMake target
     * @param project Project with CMake configuration
     * @param target Target name (empty = the project's active target)
     * @param allTargets Build every target (cmake --build without --target)
     */
    void CMakeBuild(std::shared_ptr<UCCoderBoxProject> project, const std::string& target = "",
                    bool allTargets = false);

    /**
     * @brief Queue a CMake configure (on the build worker, not the caller's thread)
     */
    void QueueCMakeConfigure(std::shared_ptr<UCCoderBoxProject> project);

    /**
     * @brief Queue a build of every CMake target (configuring first if needed)
     */
    void QueueCMakeBuildAll(std::shared_ptr<UCCoderBoxProject> project);
    
    /**
     * @brief Clean CMake build
     * @param project Project with CMake configuration
     */
    void CMakeClean(std::shared_ptr<UCCoderBoxProject> project);
    
    // ===== STATE QUERIES =====
    
    /**
     * @brief Check if any build is in progress
     */
    bool IsBuildInProgress() const { return buildInProgress.load(); }
    
    /**
     * @brief Get current build state
     */
    BuildState GetBuildState() const { return currentState.load(); }
    
    /**
     * @brief Get current build progress (0.0 to 1.0)
     */
    float GetBuildProgress() const { return buildProgress.load(); }
    
    /**
     * @brief Get last build result
     */
    const BuildResult& GetLastBuildResult() const { return lastResult; }
    
    /**
     * @brief Get number of queued builds
     */
    size_t GetQueuedBuildCount() const;

    /**
     * @brief The sources of a project @p plugin compiles: C and C++ for GCC,
     *        else the files the plugin says it can compile
     */
    static std::vector<std::string> SourcesForPlugin(IUCCompilerPlugin& plugin,
                                                     const std::vector<std::string>& sourceFiles);

    /**
     * @brief Point @p plugin at the compiler @p project names, or back at the
     *        one CoderBox found when it names none. A project that names only
     *        a kind (C#: "mcs") gets the compiler of that kind CoderBox finds.
     *        Plugins are shared, so this runs before each build and run.
     * @return Empty, or why the project's compiler cannot be used (it names a
     *         file that is not there)
     */
    static std::string UseProjectCompiler(IUCCompilerPlugin& plugin, const UCCoderBoxProject& project);

    /**
     * @brief Which kind of compiler the program at @p path is, by its own
     *        answer: for C#, "dotnet", "mcs", "csc" or "mono" (a plugin's
     *        GetCompilerKinds()); empty when it does not say, or when the
     *        language has one kind
     */
    static std::string IdentifyCompilerKind(CompilerType type, const std::string& path);

    /**
     * @brief The compiler @p plugin found on this computer, whatever a project
     *        set since; empty when it found none
     */
    static std::string FoundCompilerPath(IUCCompilerPlugin& plugin);
    
    /**
     * @brief Get current project being built
     */
    std::shared_ptr<UCCoderBoxProject> GetCurrentProject() const { return currentProject; }
    
    // ===== OUTPUT ACCESS =====
    
    /**
     * @brief Get build output manager
     */
    UCBuildOutput& GetBuildOutput() { return buildOutput; }
    const UCBuildOutput& GetBuildOutput() const { return buildOutput; }
    
    // ===== CALLBACKS =====
    
    /**
     * @brief Called when build starts
     */
    std::function<void(const std::string& projectName)> onBuildStart;
    
    /**
     * @brief Called when build completes
     */
    std::function<void(const BuildResult&)> onBuildComplete;
    
    /**
     * @brief Called for each raw output line
     */
    std::function<void(const std::string&)> onOutputLine;
    
    /**
     * @brief Called for each parsed compiler message
     */
    std::function<void(const CompilerMessage&)> onCompilerMessage;
    
    /**
     * @brief Called when build progress changes
     */
    std::function<void(float)> onProgressChange;
    
    /**
     * @brief Called when build state changes
     */
    std::function<void(BuildState)> onStateChange;
    
    /**
     * @brief Called when build is cancelled
     */
    std::function<void()> onBuildCancel;
    
    /**
     * @brief Called for any build event
     */
    std::function<void(const BuildEvent&)> onBuildEvent;
    
    // ===== CONFIGURATION =====
    
    /**
     * @brief Set maximum parallel builds (for future use)
     */
    void SetMaxParallelBuilds(int max) { maxParallelBuilds = max; }
    
    /**
     * @brief Get maximum parallel builds
     */
    int GetMaxParallelBuilds() const { return maxParallelBuilds; }
    
    /**
     * @brief Set working directory for builds
     */
    void SetWorkingDirectory(const std::string& dir) { workingDirectory = dir; }
    
    /**
     * @brief Get working directory
     */
    const std::string& GetWorkingDirectory() const { return workingDirectory; }
    
    // ===== LIFECYCLE =====
    
    /**
     * @brief Initialize build manager
     */
    bool Initialize();
    
    /**
     * @brief Shutdown build manager (waits for current build)
     */
    void Shutdown();

private:
    UCBuildManager();
    ~UCBuildManager();
    
    UCBuildManager(const UCBuildManager&) = delete;
    UCBuildManager& operator=(const UCBuildManager&) = delete;
    
    // ===== INTERNAL METHODS =====
    
    /**
     * @brief Worker thread function
     */
    void WorkerThread();
    
    /**
     * @brief Execute a build job
     */
    void ExecuteBuild(const BuildQueueItem& item);
    
    /**
     * @brief Execute CMake command
     */
    int ExecuteCMakeCommand(const std::vector<std::string>& args);
    
    /**
     * @brief Execute shell command and capture output
     */
    int ExecuteCommand(const std::string& command, 
                       const std::string& workDir,
                       std::function<void(const std::string&)> outputCallback);
    
    /**
     * @brief Change build state and notify
     */
    void SetState(BuildState state);
    
    /**
     * @brief Update progress and notify
     */
    void SetProgress(float progress);
    
    /**
     * @brief Emit build event
     */
    void EmitEvent(const BuildEvent& event);
    
    /**
     * @brief Add job to queue
     */
    void QueueBuild(const BuildQueueItem& item);

    /**
     * @brief Per-line output handler: fans `line` out to onOutputLine,
     * runs the parser via buildOutput.ProcessLine, and emits onCompilerMessage
     * for any newly parsed messages. Called from build worker thread.
     */
    void ProcessAndEmitLine(const std::string& line);

    /**
     * @brief Run `cmake -B <buildDir>` and return the result without
     * touching state/callbacks. Used by both the public CMakeConfigure
     * wrapper and by the auto-configure step inside ExecuteBuild.
     */
    BuildResult CMakeConfigureInternal(std::shared_ptr<UCCoderBoxProject> project);

    // ===== STATE =====
    
    std::atomic<bool> buildInProgress{false};
    std::atomic<bool> cancelRequested{false};
    ProcessStopper buildStopper;   // ends the cmake run Cancel asks to stop
    std::atomic<bool> shutdownRequested{false};
    std::atomic<BuildState> currentState{BuildState::Idle};
    std::atomic<float> buildProgress{0.0f};
    
    BuildResult lastResult;
    std::shared_ptr<UCCoderBoxProject> currentProject;
    
    // ===== THREADING =====
    
    std::thread workerThread;
    mutable std::mutex queueMutex;
    std::condition_variable queueCondition;
    std::priority_queue<BuildQueueItem> buildQueue;
    
    mutable std::mutex resultMutex;
    
    // ===== OUTPUT =====
    
    UCBuildOutput buildOutput;
    
    // ===== CONFIGURATION =====
    
    int maxParallelBuilds = 1;
    std::string workingDirectory;
    bool initialized = false;
};

// ============================================================================
// PROCESS UTILITIES
// ============================================================================

/**
 * @brief Execute a process and capture output
 * @param command Command to execute
 * @param args Command arguments
 * @param workDir Working directory
 * @param outputCallback Callback for each line of output
 * @param errorCallback Callback for each line of error output
 * @return Process exit code
 */
int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback = nullptr
);

#ifdef _WIN32
/**
 * @brief Read a child process's output and error pipes at the same time
 *
 * Reads until both pipes are closed - the error pipe on a thread of its own,
 * the output pipe on the calling thread - and hands each piece over as it
 * arrives. The two callbacks are never called at once, so they may share
 * state without a lock. Reading one pipe to its end before the other stalls
 * a program that fills the other one (a pipe holds a few KB). Each CR LF
 * (the line end of Windows programs) arrives as an LF.
 * @param outputPipe, errorPipe The pipes' read ends (HANDLEs)
 * @param onOutput, onError Each piece read (either may be empty: still read)
 */
void ReadPipesTogether(void* outputPipe, void* errorPipe,
                       const std::function<void(const char* data, size_t size)>& onOutput,
                       const std::function<void(const char* data, size_t size)>& onError);
#else
/**
 * @brief The same on POSIX: reads a child's output and error pipes (file
 * descriptors) with poll() until both are closed, handing each piece over
 * as it arrives, on the calling thread, each CR LF as an LF
 */
void ReadPipesTogether(int outputFd, int errorFd,
                       const std::function<void(const char* data, size_t size)>& onOutput,
                       const std::function<void(const char* data, size_t size)>& onError);
#endif

/**
 * @brief One argument of a Windows command line, quoted so the program gets
 *        it back as it was
 *
 * Windows passes a program one string, which the program splits again
 * (CommandLineToArgvW, the C runtime): an argument with a space, a tab or a
 * quote goes in quotes, a quote inside it as \", and backslashes before a
 * quote doubled. An empty argument is "". Quoting only the ones with spaces
 * lost the quotes inside an argument (Python's -c script) and empty ones.
 */
std::string QuoteWindowsArgument(const std::string& arg);

/**
 * @brief The arguments as one Windows command line (QuoteWindowsArgument each)
 */
std::string WindowsCommandLine(const std::vector<std::string>& args);

/**
 * @brief Check if a command exists in PATH
 */
bool CommandExists(const std::string& command);

/**
 * @brief Find full path to command
 */
std::string FindCommand(const std::string& command);

/**
 * @brief Get environment variable
 */
std::string GetEnvVar(const std::string& name);

/**
 * @brief Set environment variable for child processes
 */
void SetEnvVar(const std::string& name, const std::string& value);

} // namespace CoderBox
} // namespace UltraCanvas
