// Tests/standin_program.cpp
// A stand-in for the programs CoderBox talks to, for test_launchers.cpp. It
// plays the program its file is named after - the test copies it into a
// folder named with "é" as each of these:
//   fake-echo     says how it was started (its console window, folder, an
//                 environment variable, its arguments), then answers each
//                 line: "out:<line>" on its output and "err:<line>" on its
//                 error output; "exit N" ends it with N, "sleep" stops it
//                 answering. With --debug-me: calls DebugTarget(20, 22),
//                 says what it returned. With --program-run: says hello, its SHELL,
//                 CODERBOX_TEST_VAR and folder, and ends (the program a
//                 debugger runs).
//   fake-gdb      a gdb with --interpreter=mi: a prompt, then ^done for
//                 each command; -console-window says whether it has one
//   fake-lldb     an lldb: "lldb version ..." for --version; echoes each
//                 command, as lldb does from a pipe, and answers "file",
//                 "settings set", "process launch", "process continue",
//                 "process kill", "quit" as lldb does, any other with an
//                 error. "process launch"
//                 starts fake-echo --wait-for-break, the program, and names
//                 its process ID. Stopped - SIGINT to lldb on POSIX; on
//                 Windows a break-in to the program (DebugBreakProcess),
//                 which it debugs, as lldb does - it says so, as lldb does
//   fake-echo --wait-for-break: logs its arguments and waits
//   fake-dap      a debug adapter on its input and output: answers
//                 initialize, then sends the initialized event
//   fake-gtest    a Google Test program: --gtest_list_tests, and a run of
//                 the tests --gtest_filter names, one failing
//   fake-catch2   a Catch2 v3 program: --version, --list-tests, and a run
//                 (-s -d yes) of the tests its first argument names, one
//                 failing
// Each one adds what it was given (its arguments, the lines it read) to the
// file CODERBOX_STANDIN_LOG names, when it is set.
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox
#include "Build/UCBuildManager.h"
#include "Build/UCPathUtf8.h"
#include "Build/UCProcess.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace UltraCanvas::CoderBox;
namespace fs = std::filesystem;

namespace {

void Log(const std::string& text) {
    const std::string path = GetEnvVar("CODERBOX_STANDIN_LOG");
    if (path.empty()) return;
    std::ofstream log(PathFromUtf8(path), std::ios::app | std::ios::binary);
    log << text << "\n";
}

bool HasConsoleWindow() {
#ifdef _WIN32
    return GetConsoleWindow() != NULL;
#else
    return false;
#endif
}

// A line from the input without its line end; false at its end
bool ReadLine(std::string& line) {
    if (!std::getline(std::cin, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return true;
}


// What the debuggers' tests stop in (fake-echo --debug-me): arguments, a
// struct holding one, an array and a C string, a std::vector. The lines
// matter: the tests step over the first two
struct DebugPoint { int x; int y; };
struct DebugShape { DebugPoint corner; int sides[3]; const char* name; };
#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__)
__attribute__((noinline))
#endif
int DebugTarget(int a, int b) {
    DebugShape shape{{a, b}, {3, 4, 5}, "triangle"};
    std::vector<int> numbers{1, 2, 3};
    int sum = shape.corner.x + shape.corner.y;
    sum += static_cast<int>(numbers.size());
    return sum;
}

int Echo(const std::vector<std::string>& args) {
    if (args.size() > 1 && args[1] == "--wait-for-break") {
        std::string rest;
        for (size_t i = 2; i < args.size(); ++i) rest += (i > 2 ? "|" : "") + args[i];
        Log("fake-echo: waiting, args=" + rest);
        std::this_thread::sleep_for(std::chrono::seconds(60));
        return 0;
    }
    if (args.size() > 1 && args[1] == "--debug-me") {
        std::cout << "debug-me says " << DebugTarget(20, 22) << std::endl;
        return 0;
    }
    if (args.size() > 1 && args[1] == "--program-run") {
        std::string rest;
        for (size_t i = 2; i < args.size(); ++i) rest += (i > 2 ? "|" : "") + args[i];
        std::cout << "program says hello, args=" << rest << std::endl;
        std::cout << "console-window=" << (HasConsoleWindow() ? 1 : 0) << std::endl;
        std::cout << "shell=" << GetEnvVar("SHELL") << " var=" << GetEnvVar("CODERBOX_TEST_VAR")
                  << " cwd=" << PathToUtf8(std::filesystem::current_path()) << std::endl;
        return 0;
    }
    std::string joined;
    for (size_t i = 1; i < args.size(); ++i) joined += (i > 1 ? "|" : "") + args[i];
    std::cout << "console-window=" << (HasConsoleWindow() ? 1 : 0) << "\n"
              << "cwd=" << PathToUtf8(std::filesystem::current_path()) << "\n"
              << "var=" << GetEnvVar("CODERBOX_TEST_VAR") << "\n"
              << "args=" << joined << std::endl;
    std::string line;
    while (ReadLine(line)) {
        if (line.rfind("exit ", 0) == 0) return std::stoi(line.substr(5));
        if (line == "sleep") {
            for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
        }
        std::cout << "out:" << line << std::endl;
        std::cerr << "err:" << line << std::endl;
    }
    return 0;
}

int Gdb(const std::vector<std::string>& args) {
    std::string joined;
    for (size_t i = 1; i < args.size(); ++i) joined += (i > 1 ? " " : "") + args[i];
    Log("gdb args: " + joined);
    std::cerr << "fake gdb on its error output" << std::endl;
    std::cout << "=thread-group-added,id=\"i1\"\n(gdb)" << std::endl;
    std::string line;
    while (ReadLine(line)) {
        Log("gdb: " + line);
        if (line == "-gdb-exit") {
            std::cout << "^exit" << std::endl;
            return 0;
        }
        if (line == "-console-window") {
            std::cout << "^done,window=\"" << (HasConsoleWindow() ? 1 : 0) << "\"\n(gdb)" << std::endl;
        } else {
            std::cout << "^done\n(gdb)" << std::endl;
        }
    }
    return 0;
}

// What lldb prints when the program has stopped, ready before it is needed:
// a signal handler writes it
char stoppedText[128] = "";
std::mutex outputMutex;   // fake-lldb's output, written from two threads

#ifdef _WIN32
// The program under a debugger, as lldb runs it on Windows: a break-in
// (DebugBreakProcess) stops it - a program no debugger has would not notice
// one - and "continue" lets it go on. The debug events go to the thread
// that started it, so that thread waits for them.
struct DebuggedProgram {
    std::mutex mutex;
    std::condition_variable changed;
    HANDLE process = NULL;
    DWORD pid = 0;
    bool started = false, failed = false, resume = false, killed = false;
    std::thread thread;

    void Run(const std::string& commandLine) {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        std::wstring command = WideFromUtf8(commandLine);
        std::vector<wchar_t> buffer(command.begin(), command.end());
        buffer.push_back(0);
        const BOOL ok = CreateProcessW(NULL, buffer.data(), NULL, NULL, FALSE,
                                       DEBUG_ONLY_THIS_PROCESS | CREATE_NO_WINDOW, NULL, NULL, &startup, &info);
        {
            std::lock_guard<std::mutex> lock(mutex);
            failed = !ok;
            started = ok != FALSE;
            process = info.hProcess;
            pid = info.dwProcessId;
        }
        changed.notify_all();
        if (!ok) return;
        bool loaderBreak = true;   // the first breakpoint: the loader's, as it starts
        DEBUG_EVENT event;
        while (WaitForDebugEvent(&event, INFINITE)) {
            DWORD status = DBG_CONTINUE;
            if (event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
                const DWORD code = event.u.Exception.ExceptionRecord.ExceptionCode;
                if (code == EXCEPTION_BREAKPOINT && loaderBreak) {
                    loaderBreak = false;
                } else if (code == EXCEPTION_BREAKPOINT) {
                    Log("fake-lldb: the program broke in");
                    {
                        std::lock_guard<std::mutex> lock(outputMutex);
                        std::cout << "Process " << pid << " stopped\n* thread #1, stop reason = Exception 0x80000003"
                                  << std::endl;
                    }
                    std::unique_lock<std::mutex> lock(mutex);
                    changed.wait(lock, [this] { return resume || killed; });
                    resume = false;
                } else {
                    status = DBG_EXCEPTION_NOT_HANDLED;
                }
            } else if (event.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT) {
                if (event.u.CreateProcessInfo.hFile) CloseHandle(event.u.CreateProcessInfo.hFile);
            } else if (event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT) {
                if (event.u.LoadDll.hFile) CloseHandle(event.u.LoadDll.hFile);
            }
            ContinueDebugEvent(event.dwProcessId, event.dwThreadId, status);
            if (event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) break;
        }
        CloseHandle(info.hThread);
    }

    bool Start(const std::string& commandLine) {
        thread = std::thread([this, commandLine] { Run(commandLine); });
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [this] { return started || failed; });
        return started;
    }
    long long ProcessId() {
        std::lock_guard<std::mutex> lock(mutex);
        return pid;
    }
    void Continue() {
        std::lock_guard<std::mutex> lock(mutex);
        resume = true;
        changed.notify_all();
    }
    void Kill() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!started || killed) return;
            killed = true;
            TerminateProcess(process, 9);
            changed.notify_all();
        }
        if (thread.joinable()) thread.join();
        CloseHandle(process);
    }
};
#else
void OnInterrupt(int) {
    if (stoppedText[0]) {
        const ssize_t written = write(STDOUT_FILENO, stoppedText, std::strlen(stoppedText));
        (void)written;
    }
}

// The program, as lldb runs it on POSIX: SIGINT to lldb stops it
struct DebuggedProgram {
    PipedProcess process;
    bool Start(const std::string&, const std::string& path) { return process.Start({path, "--wait-for-break"}); }
    long long ProcessId() { return process.ProcessId(); }
    void Continue() {}
    void Kill() { process.Stop(0); }
};
#endif

int Lldb(const std::vector<std::string>& args) {
    if (args.size() > 1 && args[1] == "--version") {
        std::cout << "lldb version 99.0.0 (stand-in)" << std::endl;
        return 0;
    }
#ifndef _WIN32
    std::signal(SIGINT, OnInterrupt);   // Ctrl+C: lldb stops the program
#endif
    DebuggedProgram program;
    bool running = false;
    std::string line;
    while (ReadLine(line)) {
        Log("lldb: " + line);
        std::lock_guard<std::mutex> lock(outputMutex);
        std::cout << "(lldb) " << line << std::endl;   // lldb echoes what it reads from a pipe
        if (line.rfind("file ", 0) == 0) {
            std::cout << "Current executable set to " << line.substr(5) << " (x86_64)." << std::endl;
        } else if (line.rfind("settings set ", 0) == 0) {
            // nothing to say
        } else if (line.rfind("process launch", 0) == 0 && !running) {
            const fs::path self = PathFromUtf8(args[0]);
            const std::string echo = PathToUtf8(self.parent_path() / (std::string("fake-echo") + self.extension().string()));
#ifdef _WIN32
            running = program.Start(WindowsCommandLine({echo, "--wait-for-break"}));
#else
            running = program.Start("", echo);
#endif
            if (!running) {
                std::cout << "error: the program did not start" << std::endl;
                continue;
            }
            const long long pid = program.ProcessId();
            std::snprintf(stoppedText, sizeof(stoppedText),
                          "Process %lld stopped\n* thread #1, stop reason = signal SIGSTOP\n", pid);
            std::cout << "Process " << pid << " launched: '" << echo << "' (x86_64)" << std::endl;
        } else if (line == "process continue") {
            program.Continue();
            std::cout << "Process " << program.ProcessId() << " resuming" << std::endl;
        } else if (line == "process kill") {
            program.Kill();
            std::cout << "Process " << program.ProcessId() << " exited with status = 9 (0x00000009)" << std::endl;
        } else if (line == "quit") {
            break;
        } else {
            std::cout << "error: '" << line.substr(0, line.find(' ')) << "' is not a valid command." << std::endl;
        }
    }
    program.Kill();
    return 0;
}

// One Debug Adapter Protocol message from the input: its body, or "" at the end
std::string ReadDapMessage() {
    std::string header;
    int c;
    while ((c = std::fgetc(stdin)) != EOF) {
        header += static_cast<char>(c);
        if (header.size() >= 4 && header.compare(header.size() - 4, 4, "\r\n\r\n") == 0) break;
    }
    const size_t at = header.find("Content-Length:");
    if (c == EOF || at == std::string::npos) return "";
    const size_t length = std::stoul(header.substr(at + 15));
    std::string body(length, '\0');
    if (std::fread(&body[0], 1, length, stdin) != length) return "";
    return body;
}

void WriteDapMessage(const std::string& body) {
    std::fprintf(stdout, "Content-Length: %zu\r\n\r\n%s", body.size(), body.c_str());
    std::fflush(stdout);
}

int Dap(const std::vector<std::string>& args) {
#ifdef _WIN32
    // Content-Length counts bytes: no CR added to an LF, none taken away
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::string joined;
    for (size_t i = 1; i < args.size(); ++i) joined += (i > 1 ? "|" : "") + args[i];
    Log("dap args: " + joined);
    int seq = 1;
    for (;;) {
        const std::string message = ReadDapMessage();
        if (message.empty()) return 0;
        Log("dap: " + message);
        const size_t seqAt = message.find("\"seq\":");
        const int requestSeq = seqAt == std::string::npos ? 0 : std::stoi(message.substr(seqAt + 6));
        const size_t commandAt = message.find("\"command\":\"");
        const std::string command = commandAt == std::string::npos ? ""
            : message.substr(commandAt + 11, message.find('"', commandAt + 11) - commandAt - 11);
        WriteDapMessage("{\"seq\":" + std::to_string(seq++) + ",\"type\":\"response\",\"request_seq\":" +
                        std::to_string(requestSeq) + ",\"success\":true,\"command\":\"" + command + "\",\"body\":{}}");
        if (command == "initialize") {
            WriteDapMessage("{\"seq\":" + std::to_string(seq++) + ",\"type\":\"event\",\"event\":\"initialized\"}");
        } else if (command == "disconnect") {
            return 0;
        }
    }
}

// Where a failed assertion is, as the test framework prints it: "file:3"
// (GCC, Clang), "file(3)" (Visual C++)
std::string FailurePlace(int line) {
#ifdef _MSC_VER
    return "fake_tests.cpp(" + std::to_string(line) + ")";
#else
    return "fake_tests.cpp:" + std::to_string(line);
#endif
}

int GoogleTest(const std::vector<std::string>& args) {
    if (args.size() > 1 && args[1] == "--gtest_list_tests") {
        std::cout << "Math.\n  Adds\n  Subtracts\nText.\n  Splits\n";
        return 0;
    }
    // A run, as Google Test prints it: the tests --gtest_filter names (a ":"
    // list of names; all, without it). Wait.Forever, named, never ends.
    std::vector<std::string> filter;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i].rfind("--gtest_filter=", 0) == 0) {
            std::stringstream names(args[i].substr(15));
            std::string name;
            while (std::getline(names, name, ':')) filter.push_back(name);
        } else if (args[i].rfind("--gtest_output=xml:", 0) == 0) {
            std::cout << "fake-gtest: results to " << args[i].substr(19) << std::endl;
        } else if (args[i] == "--gtest_break_on_failure") {
            std::cout << "fake-gtest: break on failure" << std::endl;   // only a debugger takes it
        } else if (args[i].rfind("--gtest_", 0) != 0) {
            std::cerr << "fake-gtest: unknown option " << args[i] << std::endl;
            return 1;
        }
    }
    auto runs = [&](const std::string& name) {
        return filter.empty() || std::find(filter.begin(), filter.end(), name) != filter.end();
    };
    std::cout << "Running main() from fake-gtest\n";
    std::cout << "[==========] Running some tests.\n[----------] Global test environment set-up.\n";
    int failed = 0;
    std::string suite;
    for (const char* name : {"Math.Adds", "Math.Subtracts", "Text.Splits", "Wait.Forever"}) {
        const std::string test = name;
        if (!runs(test) || (test == "Wait.Forever" && filter.empty())) continue;
        const std::string testSuite = test.substr(0, test.find('.'));
        if (testSuite != suite) {
            if (!suite.empty()) std::cout << "[----------] tests from " << suite << " (0 ms total)\n\n";
            suite = testSuite;
            std::cout << "[----------] 1 test from " << suite << "\n";
        }
        std::cout << "[ RUN      ] " << test << std::endl;
        if (test == "Wait.Forever") {
            for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
        }
        if (test == "Math.Subtracts") {
#ifdef _MSC_VER
            std::cout << FailurePlace(3) << ": error: Expected equality of these values:\n";
#else
            std::cout << FailurePlace(3) << ": Failure\nExpected equality of these values:\n";
#endif
            std::cout << "  3 - 1\n    Which is: 2\n  1\nwrong difference\n\n";
            std::cout << "[  FAILED  ] " << test << " (1 ms)" << std::endl;
            ++failed;
        } else {
            std::cout << "[       OK ] " << test << " (0 ms)" << std::endl;
        }
    }
    if (!suite.empty()) std::cout << "[----------] tests from " << suite << " (0 ms total)\n\n";
    std::cout << "[----------] Global test environment tear-down\n[==========] tests ran. (1 ms total)\n";
    if (failed) std::cout << "[  FAILED  ] " << failed << " test, listed below:\n[  FAILED  ] Math.Subtracts\n";
    std::cout << std::flush;
    return failed ? 1 : 0;
}

int Catch2(const std::vector<std::string>& args) {
    if (args.size() > 1 && args[1] == "--version") {
        std::cout << "Catch2 v3.5.2\n";
        return 0;
    }
    if (args.size() > 1 && args[1] == "--list-tests") {
        // As Catch2 v3 lists them: each test's tags on a line of their own
        std::cout << "All available test cases:\n"
                     "  Adds numbers\n"
                     "      [math]\n"
                     "  Splits text\n"
                     "      [string][text]\n"
                     "2 test cases\n\n";
        return 0;
    }
    // A run, as Catch2 3 prints it with -s -d yes: the tests a first
    // argument not an option names ("\"Adds numbers\",\"Splits text\","); all,
    // without one. Splits text fails.
    std::vector<std::string> filter;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "-d") {
            ++i;
        } else if (args[i] == "--reporter") {
            ++i;
        } else if (!args[i].empty() && args[i][0] != '-') {
            std::stringstream names(args[i]);
            std::string name;
            while (std::getline(names, name, ',')) {
                name.erase(std::remove(name.begin(), name.end(), '"'), name.end());
                if (!name.empty()) filter.push_back(name);
            }
        } else if (args[i] != "-s") {
            std::cerr << "Error(s) in input:\n  Unrecognised token: " << args[i] << "\n";
            return 255;
        }
    }
    const std::string rule(79, '-');
    std::cout << "Randomness seeded to: 1\n\n" << std::string(79, '~') << "\nfake-catch2 is a Catch2 v3.5.2 host application.\n\n";
    int line = 2, failed = 0, passed = 0;
    for (const char* name : {"Adds numbers", "Splits text"}) {
        const std::string test = name;
        ++line;
        if (!filter.empty() && std::find(filter.begin(), filter.end(), test) == filter.end()) continue;
        std::cout << rule << "\n" << test << "\n" << rule << "\n" << FailurePlace(line) << "\n"
                  << std::string(79, '.') << "\n\n";
        std::cout << FailurePlace(line) << ": PASSED:\n  REQUIRE( 1 + 1 == 2 )\nwith expansion:\n  2 == 2\n\n";
        if (test == "Splits text") {
            std::cout << FailurePlace(line) << ": FAILED:\n  CHECK( parts.size() == 3 )\nwith expansion:\n  2 == 3\n\n";
            ++failed;
        } else {
            ++passed;
        }
        std::cout << "0.001 s: " << test << std::endl;
    }
    std::cout << std::string(79, '=') << "\ntest cases: " << passed + failed << " | " << passed << " passed | "
              << failed << " failed\n" << std::flush;
    return failed ? 1 : 0;
}

} // namespace

int main(int argc, char* argv[]) {
    const std::vector<std::string> args = CommandLineArgumentsUtf8(argc, argv);
    std::string name = PathToUtf8(PathFromUtf8(args.empty() ? "" : args[0]).stem());
    if (name == "fake-echo") return Echo(args);
    if (name == "fake-gdb") return Gdb(args);
    if (name == "fake-lldb") return Lldb(args);
    if (name == "fake-dap") return Dap(args);
    if (name == "fake-gtest") return GoogleTest(args);
    if (name == "fake-catch2") return Catch2(args);
    std::cerr << "standin: copy me as fake-echo, fake-gdb, fake-lldb, fake-dap, fake-gtest or fake-catch2 (I am \""
              << name << "\")\n";
    return 2;
}
