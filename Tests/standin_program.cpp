// Tests/standin_program.cpp
// A stand-in for the programs CoderBox talks to, for test_launchers.cpp. It
// plays the program its file is named after - the test copies it into a
// folder named with "é" as each of these:
//   fake-echo     says how it was started (its console window, folder, an
//                 environment variable, its arguments), then answers each
//                 line: "out:<line>" on its output and "err:<line>" on its
//                 error output; "exit N" ends it with N, "sleep" stops it
//                 answering. With --program-run: says hello and ends (the
//                 program gdb runs).
//   fake-gdb      a gdb with --interpreter=mi: a prompt, then ^done for
//                 each command; -console-window says whether it has one
//   fake-lldb     an lldb: "lldb version ..." for --version; answers "file",
//                 "run", "kill", "quit" as lldb does
//   fake-dap      a debug adapter on its input and output: answers
//                 initialize, then sends the initialized event
//   fake-gtest    a Google Test program's --gtest_list_tests
//   fake-catch2   a Catch2 v3 program's --version and --list-tests
// Each one adds what it was given (its arguments, the lines it read) to the
// file CODERBOX_STANDIN_LOG names, when it is set.
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox
#include "Build/UCBuildManager.h"
#include "Build/UCPathUtf8.h"
#include "Build/UCProcess.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

using namespace UltraCanvas::CoderBox;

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

int Echo(const std::vector<std::string>& args) {
    if (args.size() > 1 && args[1] == "--program-run") {
        std::cout << "program says hello" << std::endl;
        std::cout << "console-window=" << (HasConsoleWindow() ? 1 : 0) << std::endl;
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

int Lldb(const std::vector<std::string>& args) {
    if (args.size() > 1 && args[1] == "--version") {
        std::cout << "lldb version 99.0.0 (stand-in)" << std::endl;
        return 0;
    }
    std::string line;
    while (ReadLine(line)) {
        Log("lldb: " + line);
        if (line.rfind("file ", 0) == 0) {
            std::cout << "Current executable set to " << line.substr(5) << " (x86_64)." << std::endl;
        } else if (line == "run") {
            std::cout << "Process 4242 launched" << std::endl;
        } else if (line == "kill") {
            std::cout << "Process 4242 exited with status = 9" << std::endl;
        } else if (line == "quit") {
            return 0;
        }
    }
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

int GoogleTest(const std::vector<std::string>& args) {
    if (args.size() > 1 && args[1] == "--gtest_list_tests") {
        std::cout << "Math.\n  Adds\n  Subtracts\nText.\n  Splits\n";
        return 0;
    }
    std::cerr << "fake-gtest: unknown option" << std::endl;
    return 1;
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
    std::cerr << "Error(s) in input:\n  Unrecognised token: " << (args.size() > 1 ? args[1] : "") << "\n";
    return 255;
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
