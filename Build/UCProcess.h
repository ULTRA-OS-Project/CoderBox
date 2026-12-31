// Build/UCProcess.h
// Starting the programs CoderBox runs - compilers, build tools, the program
// built - and reading what they print. One implementation for all of them
// (in UCBuildManager.cpp): the build manager's, and every compiler plugin's
// through RunProgram / RunCommand and PluginRuns, so a fix to starting a
// program (UTF-8 paths on Windows, the environment, stopping it) reaches
// every language at once.
// Version: 1.0.0
// Last Modified: 2026-12-29
// Author: UltraCanvas Framework / CoderBox
#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace UltraCanvas {
namespace CoderBox {

/**
 * @brief Execute a process and capture output
 * @param command Command to execute
 * @param args Command arguments
 * @param workDir Working directory
 * @param outputCallback Callback for each line of output
 * @param errorCallback Callback for each line of error output (nullptr:
 *        outputCallback gets those too)
 * @return Process exit code; -1 when it could not be started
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
// Every program CoderBox starts goes through here - the build manager's, and
// each compiler plugin's through RunProgram:
//   - on Windows by CreateProcessW: the program, its arguments and the folder
//     are UTF-8 ("C:\Users\José\..."), and a line it prints that is not UTF-8
//     is read in the ANSI code page, which Windows programs write paths in;
//   - its output and error output read together, a line at a time (CR LF as
//     LF), each handed over whole however the pipe splits it;
//   - -1 when it could not be started (no such program or folder), told
//     apart from a program's own exit code on POSIX as well (not 127).
int ExecuteProcess(
    const std::string& command,
    const std::vector<std::string>& args,
    const std::string& workDir,
    std::function<void(const std::string&)> outputCallback,
    std::function<void(const std::string&)> errorCallback,
    ProcessStopper* stopper,
    const ProcessEnvironment& environment);

// How RunProgram runs a program; each part may be left out.
struct RunOptions {
    std::string workDir;                       // empty: CoderBox's
    ProcessEnvironment environment;            // on top of CoderBox's own
    ProcessStopper* stopper = nullptr;         // ends it from another thread
    std::chrono::milliseconds timeLimit{0};    // 0: none. Past it the program is
                                               // stopped (by the stopper, if given)
};

// A program run to its end: what it printed, and how it ended.
struct ProgramRun {
    std::string output;      // its output, each line ended by "\n"
    std::string error;       // its error output, the same
    int exitCode = -1;
    bool started = false;    // false: it could not be started (exitCode -1)
    bool timedOut = false;   // stopped by the time limit
};

// @p commandLine[0] with the rest as its arguments, to its end (ExecuteProcess)
ProgramRun RunProgram(const std::vector<std::string>& commandLine, const RunOptions& options = {});

// RunProgram for a plugin's ExecuteCommand: the output and error output are
// added to @p output and @p error, the exit code (-1: not started) set;
// false when the program could not be started
bool RunCommand(const std::vector<std::string>& commandLine, std::string& output, std::string& error,
                int& exitCode, const RunOptions& options = {});

// A program CoderBox talks to while it runs - gdb, lldb, a debug adapter -
// through pipes to its input and from its output (in UCPipedProcess.cpp).
// ExecuteProcess and RunProgram are for programs that run to their end.
// Started as they are: the command line as UTF-8 (CreateProcessW on
// Windows), and on Windows with no console window of its own.
class PipedProcess {
public:
    // Where the program's error output goes
    enum class ErrorOutput {
        Separate,    // a pipe of its own, read with ReadError - read it, or the
                     // program waits once it has filled the pipe (a few KB)
        WithOutput,  // the output pipe, in the order the program wrote both
    };

    PipedProcess() = default;
    ~PipedProcess();   // Stop, then ClosePipes
    PipedProcess(const PipedProcess&) = delete;
    PipedProcess& operator=(const PipedProcess&) = delete;

    // @p commandLine[0] (looked for on the PATH) with the rest as its
    // arguments, in options.workDir with options.environment added
    // (options.stopper and timeLimit are not used). False when it could not
    // be started - or one is still running, or its pipes are still open.
    bool Start(const std::vector<std::string>& commandLine, const RunOptions& options = {},
               ErrorOutput errors = ErrorOutput::Separate);

    // All of @p data to the program's input: false once it has gone (no
    // SIGPIPE on POSIX). Not from two threads at once.
    bool Write(const std::string& data);
    // Closes the program's input: it reads its end
    void CloseInput();

    // What has come of its output (error output), up to @p size bytes: waits
    // up to @p timeoutMs (-1: until something comes) and returns the count;
    // 0 when nothing came in time, -1 once the pipe is closed and empty. One
    // thread for each pipe.
    int ReadOutput(char* buffer, int size, int timeoutMs);
    int ReadError(char* buffer, int size, int timeoutMs);

    bool IsRunning() const;
    int ProcessId() const;   // -1 when none was started

    // SIGINT, what Ctrl+C sends (POSIX). Windows has no Ctrl+C for a program
    // with no console window: false there.
    bool Interrupt();

    // Ends the program - on POSIX SIGTERM, then SIGKILL when it is still
    // there after @p graceMs; on Windows TerminateProcess - and waits for it.
    // Its exit code (-1 when none was started). The pipes stay open: a thread
    // reading them sees them closed once what the program started has gone
    // too, and ClosePipes ends them after that thread has finished.
    int Stop(int graceMs = 1000);
    // Waits for it to end by itself: its exit code (-1 when none was started)
    int Wait();
    // Closes the pipes - once no thread reads or writes them any more
    void ClosePipes();

private:
    int Read(int which, char* buffer, int size, int timeoutMs);
    int Reap(bool wait);

    mutable std::mutex mutex;
    int processId = -1;
    int exitCode = -1;
    bool running = false;
#ifdef _WIN32
    void* process = nullptr;      // HANDLE
    void* pipes[3] = {nullptr, nullptr, nullptr};   // input (write end), output, error (read ends)
#else
    int pipes[3] = {-1, -1, -1};
#endif
};

// A compiler plugin's Cancel: it ends the programs of the operation in
// progress - a build: the one running, and any it would start next - and
// nothing after it. CompileSync holds a Scope while it runs; the plugin runs
// its programs with Stopper(), which is the scope's on the thread that opened
// it and nullptr anywhere else (the compiler looked for in the background, a
// version asked for). So a Cancel never reaches past the build it was meant
// for, and one with no build in progress does nothing.
class PluginRuns {
public:
    class Scope {
    public:
        explicit Scope(PluginRuns& runs);
        ~Scope();
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    private:
        PluginRuns& runs;
        ProcessStopper stopper;
        bool inCharge = false;   // false: inside another one, which stays in charge
    };

    void Cancel();               // ends the operation in progress, if there is one
    ProcessStopper* Stopper();   // for a program this thread starts now (or nullptr)

private:
    std::mutex mutex;
    ProcessStopper* current = nullptr;
    std::thread::id owner;
};

// The arguments CoderBox was started with, argv[0] first, as UTF-8. On
// Windows main()'s argv is in the ANSI code page, where a folder
// "C:\Users\Jiří" arrives as "C:\Users\Jiri" or with '?': there they come
// from the UTF-16 command line instead (GetCommandLineW).
std::vector<std::string> CommandLineArgumentsUtf8(int argc, char* argv[]);

#ifdef _WIN32
// UTF-8 as UTF-16, for a W function (CreateProcessW, SetEnvironmentVariableW)
std::wstring WideFromUtf8(const std::string& text);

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

} // namespace CoderBox
} // namespace UltraCanvas
