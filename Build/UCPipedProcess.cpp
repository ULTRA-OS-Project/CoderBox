// Build/UCPipedProcess.cpp
// PipedProcess (UCProcess.h): a program CoderBox talks to while it runs -
// gdb, lldb, a debug adapter. Each of them had its own CreateProcess / fork
// code before: CreateProcessA (a path with "é" did not start), a console
// window for gdb on Windows, and on POSIX a SIGPIPE that ended CoderBox when
// the program had gone before a command was written to it.
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox

#include "UCProcess.h"

#include <algorithm>
#include <cerrno>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace UltraCanvas {
namespace CoderBox {

namespace {
constexpr int kInput = 0;
constexpr int kOutput = 1;
constexpr int kError = 2;
} // namespace

PipedProcess::~PipedProcess() {
    Stop();
    ClosePipes();
}

int PipedProcess::ReadOutput(char* buffer, int size, int timeoutMs) {
    return Read(kOutput, buffer, size, timeoutMs);
}

int PipedProcess::ReadError(char* buffer, int size, int timeoutMs) {
    return Read(kError, buffer, size, timeoutMs);
}

bool PipedProcess::IsRunning() const {
    std::lock_guard<std::mutex> lock(mutex);
    const_cast<PipedProcess*>(this)->Reap(false);
    return running;
}

int PipedProcess::ProcessId() const {
    std::lock_guard<std::mutex> lock(mutex);
    return processId;
}

int PipedProcess::Wait() {
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            Reap(false);
            if (!running) return exitCode;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

#ifdef _WIN32

bool PipedProcess::Start(const std::vector<std::string>& commandLine, const RunOptions& options,
                         ErrorOutput errors) {
    std::lock_guard<std::mutex> lock(mutex);
    if (commandLine.empty() || running || pipes[kInput] || pipes[kOutput] || pipes[kError]) return false;
    const bool separate = errors == ErrorOutput::Separate;

    SECURITY_ATTRIBUTES inherited;
    inherited.nLength = sizeof(inherited);
    inherited.lpSecurityDescriptor = NULL;
    inherited.bInheritHandle = TRUE;
    HANDLE inputRead = NULL, inputWrite = NULL;
    HANDLE outputRead = NULL, outputWrite = NULL;
    HANDLE errorRead = NULL, errorWrite = NULL;
    auto closeAll = [&] {
        for (HANDLE h : {inputRead, inputWrite, outputRead, outputWrite, errorRead, errorWrite}) {
            if (h) CloseHandle(h);
        }
    };
    if (!CreatePipe(&inputRead, &inputWrite, &inherited, 0) ||
        !CreatePipe(&outputRead, &outputWrite, &inherited, 0) ||
        (separate && !CreatePipe(&errorRead, &errorWrite, &inherited, 0))) {
        closeAll();
        return false;
    }
    // CoderBox's ends stay CoderBox's: a program holding one would keep the
    // pipe open after this one has gone
    SetHandleInformation(inputWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outputRead, HANDLE_FLAG_INHERIT, 0);
    if (errorRead) SetHandleInformation(errorRead, HANDLE_FLAG_INHERIT, 0);

    // Each argument quoted as the program splits its command line again, in
    // UTF-16: CreateProcessA read the UTF-8 bytes in the ANSI code page
    std::wstring wideCommandLine = WideFromUtf8(WindowsCommandLine(commandLine));
    const std::wstring wideWorkDir = WideFromUtf8(options.workDir);
    std::wstring environmentBlock = WindowsEnvironmentBlock(options.environment);

    STARTUPINFOW startup;
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = inputRead;
    startup.hStdOutput = outputWrite;
    startup.hStdError = separate ? errorWrite : outputWrite;
    PROCESS_INFORMATION info;
    ZeroMemory(&info, sizeof(info));

    // CREATE_NO_WINDOW: a console program (gdb) started by a GUI program
    // opened a console window of its own, empty, for as long as it ran. It
    // still has a console - with no window - which what it starts (the
    // program gdb debugs) shares.
    const BOOL started = CreateProcessW(
        NULL, wideCommandLine.data(), NULL, NULL, TRUE,
        CREATE_NO_WINDOW | (environmentBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT),
        environmentBlock.empty() ? NULL : environmentBlock.data(),
        wideWorkDir.empty() ? NULL : wideWorkDir.c_str(),
        &startup, &info);

    // The program's ends: its own now (or nobody's)
    CloseHandle(inputRead);
    CloseHandle(outputWrite);
    if (errorWrite) CloseHandle(errorWrite);
    inputRead = outputWrite = errorWrite = NULL;
    if (!started) {
        closeAll();
        return false;
    }
    CloseHandle(info.hThread);
    process = info.hProcess;
    processId = static_cast<int>(info.dwProcessId);
    pipes[kInput] = inputWrite;
    pipes[kOutput] = outputRead;
    pipes[kError] = errorRead;
    running = true;
    exitCode = -1;
    return true;
}

bool PipedProcess::Write(const std::string& data) {
    HANDLE input;
    {
        std::lock_guard<std::mutex> lock(mutex);
        input = static_cast<HANDLE>(pipes[kInput]);
    }
    if (!input) return false;
    size_t done = 0;
    while (done < data.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(data.size() - done, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(input, data.data() + done, chunk, &written, NULL) || written == 0) return false;
        done += written;
    }
    return true;
}

void PipedProcess::CloseInput() {
    std::lock_guard<std::mutex> lock(mutex);
    if (pipes[kInput]) CloseHandle(static_cast<HANDLE>(pipes[kInput]));
    pipes[kInput] = nullptr;
}

int PipedProcess::Read(int which, char* buffer, int size, int timeoutMs) {
    HANDLE pipe;
    {
        std::lock_guard<std::mutex> lock(mutex);
        pipe = static_cast<HANDLE>(pipes[which]);
    }
    if (!pipe || size <= 0) return -1;
    // An anonymous pipe has no wait with a time limit: look, then wait a
    // little, until something has come or the time is up
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, NULL, 0, NULL, &available, NULL)) {
            return -1;   // broken: the program, and all that shared its end, have gone
        }
        if (available > 0) {
            DWORD got = 0;
            if (!ReadFile(pipe, buffer, std::min<DWORD>(available, static_cast<DWORD>(size)), &got, NULL) ||
                got == 0) {
                return -1;
            }
            return static_cast<int>(got);
        }
        if (timeoutMs >= 0 && std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(timeoutMs)) {
            return 0;
        }
        Sleep(5);
    }
}

int PipedProcess::Reap(bool wait) {
    if (!running || !process) return exitCode;
    if (WaitForSingleObject(static_cast<HANDLE>(process), wait ? INFINITE : 0) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(static_cast<HANDLE>(process), &code);
        exitCode = static_cast<int>(code);
        CloseHandle(static_cast<HANDLE>(process));
        process = nullptr;
        running = false;
    }
    return exitCode;
}

bool PipedProcess::Interrupt() {
    return false;   // no Ctrl+C reaches a console with no window
}

int PipedProcess::Stop(int /*graceMs*/) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!running || !process) return exitCode;
    TerminateProcess(static_cast<HANDLE>(process), 1);
    return Reap(true);
}

void PipedProcess::ClosePipes() {
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& pipe : pipes) {
        if (pipe) CloseHandle(static_cast<HANDLE>(pipe));
        pipe = nullptr;
    }
}

#else  // POSIX

namespace {
// A pipe whose ends close when a program is started (close-on-exec), so one
// another thread starts at the same moment does not hold them open
bool OpenCloseOnExecPipe(int fds[2]) {
#ifdef __linux__
    return pipe2(fds, O_CLOEXEC) == 0;
#else
    if (pipe(fds) != 0) return false;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return true;
#endif
}

void CloseBoth(int fds[2]) {
    for (int i = 0; i < 2; ++i) {
        if (fds[i] >= 0) close(fds[i]);
        fds[i] = -1;
    }
}

int ExitCodeOf(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);   // 143 for SIGTERM, as a shell says
    return -1;
}
} // namespace

bool PipedProcess::Start(const std::vector<std::string>& commandLine, const RunOptions& options,
                         ErrorOutput errors) {
    std::lock_guard<std::mutex> lock(mutex);
    if (commandLine.empty() || running || pipes[kInput] >= 0 || pipes[kOutput] >= 0 || pipes[kError] >= 0) {
        return false;
    }
    const bool separate = errors == ErrorOutput::Separate;
    // Input, output, error output, and the start: the child writes why it
    // could not start the program (errno) to the last one, which a started
    // program's exec closes unwritten
    int input[2] = {-1, -1}, output[2] = {-1, -1}, error[2] = {-1, -1}, startStatus[2] = {-1, -1};
    auto closeAll = [&] {
        CloseBoth(input);
        CloseBoth(output);
        CloseBoth(error);
        CloseBoth(startStatus);
    };
    if (!OpenCloseOnExecPipe(input) || !OpenCloseOnExecPipe(output) ||
        (separate && !OpenCloseOnExecPipe(error)) || !OpenCloseOnExecPipe(startStatus)) {
        closeAll();
        return false;
    }

    // Made before fork: between fork and exec the child must not allocate (a
    // thread of CoderBox's may hold the allocator's lock)
    std::vector<std::string> environment;
    std::vector<char*> environmentPointers;
    if (!options.environment.empty()) {
        environment = ChildEnvironment(options.environment);
        environmentPointers = EnvironmentPointers(environment);
    }
    std::vector<char*> argv;
    argv.reserve(commandLine.size() + 1);
    for (const auto& part : commandLine) argv.push_back(const_cast<char*>(part.c_str()));
    argv.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        closeAll();
        return false;
    }
    if (pid == 0) {
        // dup2's copies stay open at exec; the pipes' own descriptors close
        dup2(input[0], STDIN_FILENO);
        dup2(output[1], STDOUT_FILENO);
        dup2(separate ? error[1] : output[1], STDERR_FILENO);
        int failure = 0;
        if (!options.workDir.empty() && chdir(options.workDir.c_str()) != 0) {
            failure = errno;
        } else {
            if (!environmentPointers.empty()) UseChildEnvironment(environmentPointers.data());
            execvp(argv[0], argv.data());
            failure = errno;
        }
        const ssize_t written = write(startStatus[1], &failure, sizeof(failure));
        (void)written;
        _exit(127);
    }

    close(input[0]);
    close(output[1]);
    if (separate) close(error[1]);
    close(startStatus[1]);
    input[0] = output[1] = error[1] = startStatus[1] = -1;
    int failure = 0;
    ssize_t got;
    do {
        got = read(startStatus[0], &failure, sizeof(failure));
    } while (got < 0 && errno == EINTR);
    CloseBoth(startStatus);
    if (got == static_cast<ssize_t>(sizeof(failure))) {
        closeAll();
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return false;
    }
#ifdef F_SETNOSIGPIPE
    // A write to a program that has gone fails with EPIPE instead of raising
    // SIGPIPE, which would end CoderBox (macOS and the BSDs; Linux: Write)
    fcntl(input[1], F_SETNOSIGPIPE, 1);
#endif
    pipes[kInput] = input[1];
    pipes[kOutput] = output[0];
    pipes[kError] = separate ? error[0] : -1;
    processId = pid;
    running = true;
    exitCode = -1;
    return true;
}

bool PipedProcess::Write(const std::string& data) {
    int fd;
    {
        std::lock_guard<std::mutex> lock(mutex);
        fd = pipes[kInput];
    }
    if (fd < 0) return false;
#ifndef F_SETNOSIGPIPE
    // A write to a pipe nobody reads raises SIGPIPE, which ends a program
    // that does not handle it - CoderBox. Held back on this thread for the
    // write, and taken off again when the write raised it.
    sigset_t pipeSignal, previousMask, pending;
    sigemptyset(&pipeSignal);
    sigaddset(&pipeSignal, SIGPIPE);
    sigpending(&pending);
    const bool alreadyPending = sigismember(&pending, SIGPIPE) == 1;
    pthread_sigmask(SIG_BLOCK, &pipeSignal, &previousMask);
#endif
    size_t done = 0;
    int failure = 0;
    while (done < data.size()) {
        const ssize_t n = write(fd, data.data() + done, data.size() - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            failure = errno;
            break;
        }
        done += static_cast<size_t>(n);
    }
#ifndef F_SETNOSIGPIPE
    if (failure == EPIPE && !alreadyPending) {
        const timespec now = {0, 0};
        while (sigtimedwait(&pipeSignal, nullptr, &now) < 0 && errno == EINTR) {}
    }
    pthread_sigmask(SIG_SETMASK, &previousMask, nullptr);
#endif
    return failure == 0;
}

void PipedProcess::CloseInput() {
    std::lock_guard<std::mutex> lock(mutex);
    if (pipes[kInput] >= 0) close(pipes[kInput]);
    pipes[kInput] = -1;
}

int PipedProcess::Read(int which, char* buffer, int size, int timeoutMs) {
    int fd;
    {
        std::lock_guard<std::mutex> lock(mutex);
        fd = pipes[which];
    }
    if (fd < 0 || size <= 0) return -1;
    pollfd wait = {fd, POLLIN, 0};
    int ready;
    do {
        ready = poll(&wait, 1, timeoutMs);
    } while (ready < 0 && errno == EINTR);
    if (ready == 0) return 0;
    if (ready < 0) return -1;
    ssize_t n;
    do {
        n = read(fd, buffer, static_cast<size_t>(size));
    } while (n < 0 && errno == EINTR);
    return n > 0 ? static_cast<int>(n) : -1;   // 0: closed, and nothing left in it
}

int PipedProcess::Reap(bool wait) {
    if (!running) return exitCode;
    int status = 0;
    pid_t done;
    do {
        done = waitpid(processId, &status, wait ? 0 : WNOHANG);
    } while (done < 0 && errno == EINTR);
    if (done == processId) {
        exitCode = ExitCodeOf(status);
        running = false;
    } else if (done < 0) {
        running = false;   // not ours to wait for any more (ECHILD)
    }
    return exitCode;
}

bool PipedProcess::Interrupt() {
    std::lock_guard<std::mutex> lock(mutex);
    Reap(false);
    return running && kill(processId, SIGINT) == 0;
}

int PipedProcess::Stop(int graceMs) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        Reap(false);
        if (!running) return exitCode;
        kill(processId, SIGTERM);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(graceMs);
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            Reap(false);
            if (!running) return exitCode;
            if (std::chrono::steady_clock::now() >= deadline) {
                kill(processId, SIGKILL);
                return Reap(true);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void PipedProcess::ClosePipes() {
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& fd : pipes) {
        if (fd >= 0) close(fd);
        fd = -1;
    }
}

#endif

} // namespace CoderBox
} // namespace UltraCanvas
