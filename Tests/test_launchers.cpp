// Tests/test_launchers.cpp
// The programs CoderBox talks to while they run, started the one way
// (PipedProcess) from a folder named with "é": the pipes themselves, gdb's
// process (no console window on Windows), the LLDB plugin, the Debug Adapter
// Protocol client, and the Google Test and Catch2 adapters - each against a
// stand-in (standin_program.cpp), then gdb and lldb themselves when they are
// installed (required where CODERBOX_REQUIRE_DEBUGGERS names them):
//   CoderBoxLauncherTests <path of CoderBoxStandIn>
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox
#include "Build/UCBuildManager.h"
#include "Build/UCPathUtf8.h"
#include "Build/UCProcess.h"
#include "Debug/DAP/UCDAPClient.h"
#include "Debug/GDB/UCGDBProcess.h"
#include "Debug/GDB/UCLLDBPlugin.h"
#include "Debug/Testing/UCCatch2Adapter.h"
#include "Debug/Testing/UCGoogleTestAdapter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

using namespace UltraCanvas::CoderBox;
namespace fs = std::filesystem;

static int failures = 0;

static void Check(const std::string& what, bool ok, const std::string& detail = "") {
    if (!ok) ++failures;
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n";
    if (!ok && !detail.empty()) std::cout << "         " << detail << "\n";
}

static bool Contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

static bool Required(const std::string& debugger) {
    return Contains("," + GetEnvVar("CODERBOX_REQUIRE_DEBUGGERS") + ",", "," + debugger + ",");
}

#ifdef _WIN32
static const char* kExe = ".exe";
#else
static const char* kExe = "";
#endif

// Lines from a pipe until @p count have come, or @p seconds have gone by
static std::vector<std::string> ReadLines(PipedProcess& process, bool errorOutput, size_t count, int seconds) {
    std::vector<std::string> lines;
    std::string pending;
    char buffer[512];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (lines.size() < count && std::chrono::steady_clock::now() < deadline) {
        const int n = errorOutput ? process.ReadError(buffer, sizeof(buffer), 100)
                                  : process.ReadOutput(buffer, sizeof(buffer), 100);
        if (n < 0) break;
        pending.append(buffer, static_cast<size_t>(std::max(n, 0)));
        size_t end;
        while ((end = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, end);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
            pending.erase(0, end + 1);
        }
    }
    return lines;
}

static std::string Joined(const std::vector<std::string>& lines) {
    std::string text;
    for (const auto& line : lines) text += line + " / ";
    return text;
}

static std::string ReadLog(const fs::path& log) {
    std::ifstream in(log, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

int main(int argc, char* argv[]) {
    const std::vector<std::string> args = CommandLineArgumentsUtf8(argc, argv);
    if (args.size() < 2) {
        std::cerr << "usage: CoderBoxLauncherTests <path of CoderBoxStandIn>\n";
        return 2;
    }

    // The stand-in under each name it plays, in a folder named with "é"
    std::error_code ec;
    const fs::path folder = fs::temp_directory_path() / PathFromUtf8("CoderBox launchers \xC3\xA9");
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    auto fake = [&](const std::string& name) {
        const fs::path copy = folder / PathFromUtf8(name + kExe);
        if (!fs::exists(copy)) {
            fs::copy_file(PathFromUtf8(args[1]), copy, ec);
            fs::permissions(copy, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                            fs::perm_options::add, ec);
        }
        return PathToUtf8(copy);
    };
    const fs::path log = fs::temp_directory_path() / "coderbox-standin.log";
    SetEnvVar("CODERBOX_STANDIN_LOG", PathToUtf8(log));
    const std::string folderName = "CoderBox launchers \xC3\xA9";

    std::cout << "== PipedProcess: a program CoderBox talks to\n";
    {
        PipedProcess process;
        RunOptions options;
        options.workDir = PathToUtf8(folder);
        options.environment = {{"CODERBOX_TEST_VAR", "valu\xC3\xA9"}};
        const bool started = process.Start({fake("fake-echo"), "a b", "\xC3\xA9", "\"quoted\""}, options);
        Check("starts from a folder named with \xC3\xA9", started);
        if (started) {
            const auto lines = ReadLines(process, false, 4, 20);
            const std::string all = Joined(lines);
            Check("no console window of its own", Contains(all, "console-window=0"), all);
            Check("in the folder it was given", Contains(all, "cwd=") && Contains(all, folderName), all);
            Check("with the environment variable it was given", Contains(all, "var=valu\xC3\xA9"), all);
            Check("each argument whole (a space, an \xC3\xA9, quotes)", Contains(all, "args=a b|\xC3\xA9|\"quoted\""), all);

            Check("writes a line", process.Write("ping \xC3\xA9\n"));
            const auto out = ReadLines(process, false, 1, 20);
            const auto err = ReadLines(process, true, 1, 20);
            Check("reads its answer", !out.empty() && out[0] == "out:ping \xC3\xA9", Joined(out));
            Check("reads its error output apart", !err.empty() && err[0] == "err:ping \xC3\xA9", Joined(err));
            Check("nothing more within 200 ms: 0", [&] { char b[16]; return process.ReadOutput(b, 16, 200) == 0; }());

            Check("is running", process.IsRunning());
            process.Write("exit 7\n");
            Check("ends with the exit code it chose", process.Wait() == 7);
            Check("no longer running", !process.IsRunning());
            char b[16];
            Check("its output closed: -1", process.ReadOutput(b, 16, 2000) == -1);
            Check("a write once it has gone: false, CoderBox still here", !process.Write("anyone?\n"));
            process.ClosePipes();
        }
    }
    {
        PipedProcess process;
        const bool started = process.Start({fake("fake-echo")}, {}, PipedProcess::ErrorOutput::WithOutput);
        Check("error output with the output: starts", started);
        if (started) {
            ReadLines(process, false, 4, 20);
            process.Write("both\n");
            const auto lines = ReadLines(process, false, 2, 20);
            Check("both on the output pipe", lines.size() == 2 && Contains(Joined(lines), "out:both") &&
                                             Contains(Joined(lines), "err:both"), Joined(lines));
            process.Write("sleep\n");
            const auto start = std::chrono::steady_clock::now();
            const int code = process.Stop(300);
            const auto took = std::chrono::steady_clock::now() - start;
            Check("Stop ends a program that does not answer", !process.IsRunning() && code != 0,
                  "exit code " + std::to_string(code));
            Check("within its grace time and a little", took < std::chrono::seconds(5));
        }
    }
    {
        PipedProcess process;
        Check("a program that is not there: not started",
              !process.Start({PathToUtf8(folder / PathFromUtf8(std::string("no-such-program") + kExe))}));
        Check("nothing running then", !process.IsRunning() && process.ProcessId() == -1);
    }

    std::cout << "== gdb's process (UCGDBProcess) with a stand-in gdb\n";
    {
        fs::remove(log, ec);
        UCGDBProcess gdb;
        std::atomic<bool> sawError{false}, exited{false};
        gdb.onStderr = [&](const std::string& text) { if (Contains(text, "fake gdb")) sawError = true; };
        gdb.onExit = [&](int) { exited = true; };
        const bool started = gdb.Start(fake("fake-gdb"), {"-nx", "a b"});
        Check("starts", started);
        if (started) {
            std::string first;
            for (int i = 0; i < 2; ++i) first += gdb.ReadLine(10000) + " / ";
            Check("its first lines", Contains(first, "=thread-group-added") && Contains(first, "(gdb)"), first);
            gdb.SendCommand("-console-window");
            const std::string answer = gdb.ReadLine(10000);
            Check("no console window (CREATE_NO_WINDOW)", answer == "^done,window=\"0\"", answer);
            for (int i = 0; i < 50 && !sawError; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            Check("its error output reaches onStderr", sawError);
            gdb.Stop();
            Check("Stop: onExit", exited && !gdb.IsRunning());
            const std::string logged = ReadLog(log);
            Check("--interpreter=mi first, then its arguments whole",
                  Contains(logged, "gdb args: --interpreter=mi -nx a b"), logged);
        }
    }

    std::cout << "== The LLDB plugin with a stand-in lldb\n";
    {
        fs::remove(log, ec);
        LLDBPluginConfig config = LLDBPluginConfig::Default();
        config.lldbPath = fake("fake-lldb");
        UCLLDBPlugin plugin(config);
        Check("its version, asked through RunProgram", plugin.GetDebuggerVersion() == "lldb version 99.0.0 (stand-in)",
              plugin.GetDebuggerVersion());
        UCLLDBPlugin silent(LLDBPluginConfig{});
        silent.SetDebuggerPath(fake("fake-gtest"));   // there, but no lldb: --version is an unknown option to it
        Check("a program that does not answer --version: not available", !silent.IsAvailable());
        DebugLaunchConfig launch;
        launch.executablePath = PathToUtf8(folder / PathFromUtf8("program \xC3\xA9"));
        Check("Launch starts it and loads the program", plugin.Launch(launch));
        plugin.Terminate();
        const std::string logged = ReadLog(log);
        Check("the program's path reached it whole",
              Contains(logged, "lldb: file \"" + launch.executablePath + "\""), logged);
        Check("then run, kill and quit", Contains(logged, "lldb: run") && Contains(logged, "lldb: kill") &&
                                         Contains(logged, "lldb: quit"), logged);
    }

    std::cout << "== The Debug Adapter Protocol client with a stand-in adapter\n";
    {
        fs::remove(log, ec);
        DAP::UCDAPClient client;
        std::atomic<bool> initialized{false};
        client.onInitialized = [&] { initialized = true; };
        const bool connected = client.ConnectStdio(fake("fake-dap"), {"--flag", "a b \xC3\xA9"});
        Check("starts the adapter", connected);
        if (connected) {
            auto response = client.Initialize();
            const bool answered = response.wait_for(std::chrono::seconds(20)) == std::future_status::ready;
            Check("initialize answered", answered);
            if (answered) {
                const DAP::Response r = response.get();
                Check("successfully", r.success && r.command == "initialize", r.command);
            }
            for (int i = 0; i < 50 && !initialized; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            Check("the initialized event", initialized);
            client.Disconnect();
            Check("disconnected", !client.IsConnected());
            const std::string logged = ReadLog(log);
            Check("its arguments whole (CreateProcessA joined them unquoted)",
                  Contains(logged, "dap args: --flag|a b \xC3\xA9"), logged);
        }
        DAP::UCDAPClient missing;
        Check("an adapter that is not there: not connected",
              !missing.ConnectStdio(PathToUtf8(folder / PathFromUtf8(std::string("no-adapter") + kExe))));
    }

    std::cout << "== The test adapters, with stand-in test programs\n";
    {
        UCGoogleTestAdapter gtest;
        Check("Google Test: knows its program", gtest.CanHandle(fake("fake-gtest")));
        Check("Google Test: not a Catch2 program", !gtest.CanHandle(fake("fake-catch2")));
        const auto tests = gtest.DiscoverTests(fake("fake-gtest"));
        std::string names;
        for (const auto& t : tests) names += t.fullName + " ";
        Check("Google Test: its tests", names == "Math.Adds Math.Subtracts Text.Splits ", names);

        UCCatch2Adapter catch2;
        Check("Catch2: knows its program", catch2.CanHandle(fake("fake-catch2")));
        const auto cases = catch2.DiscoverTests(fake("fake-catch2"));
        names.clear();
        for (const auto& t : cases) {
            names += t.name + " (" + t.suiteName + ":";
            for (const auto& tag : t.tags) names += " " + tag;
            names += "); ";
        }
        Check("Catch2: its tests, each with the tags on the line below it",
              names == "Adds numbers (math: math); Splits text (string: string text); ", names);
    }

    std::cout << "== gdb itself\n";
    {
        const std::string gdbPath = FindGDBExecutable();
        if (gdbPath.empty()) {
            if (Required("gdb")) Check("gdb found", false, "not found, and CODERBOX_REQUIRE_DEBUGGERS names it");
            else std::cout << "  skipped: no gdb\n";
        } else {
            std::cout << "  " << GetGDBVersion(gdbPath) << " (" << gdbPath << ")\n";
            UCGDBProcess gdb;
            const bool started = gdb.Start(gdbPath, {"-nx", "-q"});
            Check("starts", started);
            if (started) {
                // The program in a folder with an ASCII name: what gdb itself
                // makes of a file name with "é" is not what this checks
                const fs::path plainFolder = fs::temp_directory_path() / "CoderBox gdb test";
                fs::create_directories(plainFolder, ec);
                const fs::path plainProgram = plainFolder / (std::string("fake-echo") + kExe);
                fs::copy_file(PathFromUtf8(fake("fake-echo")), plainProgram, fs::copy_options::overwrite_existing, ec);
                std::string program = PathToUtf8(plainProgram);
                std::string escaped;
                for (char c : program) {
                    if (c == '\\' || c == '"') escaped += '\\';
                    escaped += c;
                }
                gdb.SendCommand("-file-exec-and-symbols \"" + escaped + "\"");
                gdb.SendCommand("-exec-arguments --program-run");
                gdb.SendCommand("-exec-run");
                std::string all;
                bool ended = false;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
                while (!ended && std::chrono::steady_clock::now() < deadline) {
                    const std::string line = gdb.ReadLine(1000);
                    if (line.empty()) continue;
                    all += line + "\n";
                    ended = line.rfind("*stopped", 0) == 0 && Contains(line, "exited");
                    if (line.rfind("^error", 0) == 0) break;
                }
                Check("runs a program to its end", ended, all);
                Check("the program's output reaches CoderBox", Contains(all, "program says hello"), all);
                Check("the program has no console window either", Contains(all, "console-window=0"), all);
                gdb.SendCommand("-gdb-exit");
                gdb.Stop();
                fs::remove_all(plainFolder, ec);
            }
        }
    }

    std::cout << "== lldb itself\n";
    {
        const std::string lldbPath = FindLLDBExecutable();
        if (lldbPath.empty()) {
            if (Required("lldb")) Check("lldb found", false, "not found, and CODERBOX_REQUIRE_DEBUGGERS names it");
            else std::cout << "  skipped: no lldb\n";
        } else {
            const std::string version = GetLLDBVersion(lldbPath);
            std::cout << "  " << (version.empty() ? "(no answer)" : version) << " (" << lldbPath << ")\n";
            if (version.empty() && !Required("lldb")) {
                // Found, but it does not start: say how it ended
                RunOptions options;
                options.timeLimit = std::chrono::seconds(10);
                const ProgramRun run = RunProgram({lldbPath, "--version"}, options);
                std::ostringstream how;
                how << "exit code " << run.exitCode << " (0x" << std::hex << static_cast<unsigned>(run.exitCode)
                    << std::dec << "), " << (run.started ? "started" : "not started")
                    << (run.timedOut ? ", timed out" : "") << ": " << run.output.substr(0, 300) << run.error.substr(0, 300);
                std::cout << "  skipped: it does not answer --version - " << how.str() << "\n";
            } else {
                Check("its version", version.rfind("lldb", 0) == 0, version);
            }
            UCLLDBPlugin plugin;
            Check("the plugin: available exactly when it answers", plugin.IsAvailable() == !version.empty() &&
                                                                  plugin.GetDebuggerVersion() == version);
        }
    }

    fs::remove_all(folder, ec);
    fs::remove(log, ec);
    std::cout << (failures ? "FAILED: " + std::to_string(failures) + "\n" : "All passed\n");
    return failures ? 1 : 0;
}
