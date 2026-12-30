// Tests/test_launchers.cpp
// The programs CoderBox talks to while they run, started the one way
// (PipedProcess) from a folder named with "é": the pipes themselves, gdb's
// process (no console window on Windows), the LLDB plugin, the Debug Adapter
// Protocol client, and the Google Test and Catch2 adapters - each against a
// stand-in (standin_program.cpp), then gdb and lldb themselves, and the Lua
// plugin's REPL with Lua, when they are installed (required where
// CODERBOX_REQUIRE_PROGRAMS names them):
//   CoderBoxLauncherTests <path of CoderBoxStandIn>
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox
#include "Build/UCBuildManager.h"
#include "Build/UCPathUtf8.h"
#include "Build/UCProcess.h"
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
#include "Build/Plugins/UCLuaPlugin.h"
#endif
#include "Debug/Core/UCDebugManager.h"
#include "Debug/DAP/UCDAPClient.h"
#include "Debug/DAP/UCDAPDebuggerPlugin.h"
#include "Debug/GDB/UCGDBProcess.h"
#include "Debug/GDB/UCLLDBPlugin.h"
#include "Debug/Testing/UCCatch2Adapter.h"
#include "Debug/Testing/UCGoogleTestAdapter.h"
#include "Debug/Testing/UCTestDebugger.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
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

static bool EndsWith(const std::string& text, const std::string& end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

// The real programs this run must find (CODERBOX_REQUIRE_PROGRAMS, a comma
// list: gdb, lldb, lua): one missing fails instead of being skipped
static bool Required(const std::string& program) {
    return Contains("," + GetEnvVar("CODERBOX_REQUIRE_PROGRAMS") + ",", "," + program + ",");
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

// Until it is true, or for seconds at most: whether it came true
template <typename Condition>
static bool WaitFor(Condition condition, int seconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

// A run's tests as "name state; ...", in the order they ran
static std::string Outcome(const TestRunResult& result) {
    std::string text;
    for (const auto& suite : result.suites) {
        for (const auto& test : suite.tests) {
            text += test.fullName + " " + TestStateToString(test.state) + "; ";
        }
    }
    return text;
}

// A test debugger with both adapters, counting the tests it says start and end
struct WatchedTestDebugger {
    UCTestDebugger debugger;
    std::atomic<int> started{0}, finished{0}, runsFinished{0};
    WatchedTestDebugger() {
        debugger.RegisterAdapter(std::make_shared<UCGoogleTestAdapter>());
        debugger.RegisterAdapter(std::make_shared<UCCatch2Adapter>());
        debugger.onTestStarted = [this](const TestCase&) { ++started; };
        debugger.onTestFinished = [this](const TestCase&) { ++finished; };
        debugger.onRunFinished = [this](const TestRunResult&) { ++runsFinished; };
    }
    void Reset() { started = 0; finished = 0; runsFinished = 0; }
};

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
        launch.arguments = {"--flag", "a \"b\"", "tick `x`"};
        Check("Launch starts it and loads the program", plugin.Launch(launch));
        Check("running", plugin.GetSessionState() == DebugSessionState::Running);
        WaitFor([&] { return Contains(ReadLog(log), "fake-echo: waiting"); }, 10);
        // Pause: SIGINT to lldb on POSIX; on Windows a break-in to the program
        // whose process ID lldb printed, as lldb's own interrupt does
        Check("Pause", plugin.Pause());
        Check("the program stops", WaitFor([&] { return plugin.GetSessionState() == DebugSessionState::Paused; }, 10),
              DebugSessionStateToString(plugin.GetSessionState()));
#ifdef _WIN32
        Check("a break-in to the program lldb named", Contains(ReadLog(log), "fake-lldb: the program broke in"),
              ReadLog(log));
#endif
        Check("Continue", plugin.Continue() && plugin.GetSessionState() == DebugSessionState::Running);
        plugin.Terminate();
        const std::string logged = ReadLog(log);
        // In double quotes, \\, \" and \` escaped: as lldb reads them back
        auto quoted = [](const std::string& text) {
            std::string q = "\"";
            for (char c : text) {
                if (c == '\\' || c == '"' || c == '`') q += '\\';
                q += c;
            }
            return q + "\"";
        };
        Check("the program's path reached it whole", Contains(logged, "lldb: file " + quoted(launch.executablePath)),
              logged);
        Check("its arguments after --, each quoted (settings set took \"--flag\" for its own option)",
              Contains(logged, "lldb: settings set -- target.run-args \"--flag\" \"a \\\"b\\\"\" \"tick \\`x\\`\""),
              logged);
        Check("then process launch, continue, kill and quit",
              Contains(logged, "lldb: process launch") && Contains(logged, "lldb: process continue") &&
                  Contains(logged, "lldb: process kill") && Contains(logged, "lldb: quit"),
              logged);
        Check("Terminate while it runs ends the session", plugin.GetSessionState() == DebugSessionState::Terminated);
    }

    std::cout << "== What lldb prints, read\n";
    {
        using namespace LLDBOutput;
        ValueLine value;
        Check("a value", ParseValueLine("(int) argc = 2", value) && value.type == "int" && value.name == "argc" &&
                             value.value == "2" && !value.hasChildren && value.depth == 0);
        Check("a struct not shown: children", ParseValueLine("(Point) p ={...}", value) && value.name == "p" &&
                                                  value.hasChildren && value.value.empty());
        Check("a std::vector's summary", ParseValueLine("(std::vector<int>) v = size=3{...}", value) &&
                                             value.value == "size=3" && value.hasChildren);
        Check("a type with parentheses", ParseValueLine("  (int (*)(int, char)) fn = 0x0000000000401136", value) &&
                                             value.type == "int (*)(int, char)" && value.name == "fn" && value.depth == 1);
        Check("a C string: not opened", ParseValueLine("(const char *) label = 0x0000555555559008 \"hi\"{...}", value) &&
                                            !value.hasChildren && value.value == "0x0000555555559008 \"hi\"");
        Check("a reference, shown", ParseValueLine("(Outer &) ro = 0x00007fffffffb150: {", value) && value.opens &&
                                        value.value == "0x00007fffffffb150");
        Check("not a value", !ParseValueLine("error: q 0x00001d20: DW_TAG_member", value) && !ParseValueLine("}", value));
        const std::string shown = "(Outer) o = {\n"
                                  "  (Inner) in = {\n"
                                  "    (int) a = 1\n"
                                  "    (double) b = 2.5\n"
                                  "  }\n"
                                  "  (int[3]) arr ={...}\n"
                                  "  (Base) Base ={...}\n"
                                  "}\n";
        std::vector<ValueLine> children;
        Check("its children", ChildrenAt(ParseValues(shown), {}, children) && children.size() == 3 &&
                                  children[0].name == "in" && children[2].name == "Base");
        Check("a child's children, by where they are", ChildrenAt(ParseValues(shown), {0}, children) &&
                                                           children.size() == 2 && children[1].value == "2.5");
        Check("none there", !ChildrenAt(ParseValues(shown), {5}, children));
        StackFrame frame;
        Check("a frame, in CoderBox's format",
              ParseFrameLine("  * @@F\t0\t0x00005555555554b2\tmain\t/src/p.cpp\t11\tp", frame) && frame.level == 0 &&
                  frame.address == 0x5555555554b2ULL && frame.functionName == "main" &&
                  frame.location.filePath == "/src/p.cpp" && frame.location.line == 11 && frame.moduleName == "p" &&
                  frame.hasDebugInfo);
        Check("one without source", ParseFrameLine("    @@F\t4\t0x0000555555555305\t_start\t\t0\tp", frame) &&
                                        frame.level == 4 && !frame.hasDebugInfo);
        Check("a frame, in lldb's own",
              ParseFrameLine("    frame #1: 0x00005555555554af p`main(argc=1, argv=0x7ffe) at p.cpp:10:20", frame) &&
                  frame.level == 1 && frame.functionName == "main" && frame.location.filePath == "p.cpp" &&
                  frame.location.line == 10 && frame.moduleName == "p");
        ThreadInfo thread;
        std::string reason;
        Check("a stopped thread, in CoderBox's format",
              ParseThreadLine("* @@T\t1\t0x29d1\tbreakpoint 1.1", thread, reason) && thread.id == 1 &&
                  thread.isCurrent && reason == "breakpoint 1.1" && thread.stopReason == StopReason::Breakpoint);
        Check("in lldb's own", ParseThreadLine("* thread #2, name = 'worker', stop reason = signal SIGSTOP", thread, reason) &&
                                   thread.id == 2 && thread.name == "worker" && reason == "signal SIGSTOP");
        Check("a Pause's stop", StopReasonOf("signal SIGSTOP", true) == StopReason::UserRequest &&
                                    StopReasonOf("signal SIGSTOP", false) == StopReason::Signal &&
                                    StopReasonOf("step out", false) == StopReason::FunctionFinished);
        Check("a breakpoint's number", BreakpointNumber("Breakpoint 3: where = p`main + 4 at p.cpp:5:3") == 3 &&
                                           BreakpointNumber("error: no such file") == -1);
        Check("an error, without where in the expression",
              ErrorOf("error: <user expression 2>:1:1: use of undeclared identifier 'nosuch'\n    1 | nosuch") ==
                  "use of undeclared identifier 'nosuch'");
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

    std::cout << "== The test debugger, with the stand-in test programs\n";
    {
        WatchedTestDebugger watched;
        UCTestDebugger& tests = watched.debugger;
        const std::string gtestProgram = fake("fake-gtest");
        Check("Google Test: discovered", tests.DiscoverTests(gtestProgram).size() == 3);
        TestDebugConfig config;
        config.executablePath = gtestProgram;
        config.framework = tests.DetectFramework(gtestProgram);
        Check("Google Test: its framework", config.framework == TestFramework::GoogleTest);
        // breakOnFailure is on by default: a run without the debugger must not pass it on
        Check("a run starts", tests.RunAllTests(config));
        Check("and ends", tests.WaitForRun(30000));
        TestRunResult result = tests.GetLastResult();
        Check("each test, read as the program printed it",
              Outcome(result) == "Math.Adds passed; Math.Subtracts failed; Text.Splits passed; ", Outcome(result));
        Check("the totals", result.totalTests == 3 && result.passedTests == 2 && result.failedTests == 1);
        Check("each test said to start and to end", watched.started == 3 && watched.finished == 3,
              std::to_string(watched.started) + " started, " + std::to_string(watched.finished) + " ended");
        Check("the run said to end, once", watched.runsFinished == 1);
        Check("the failure's message", Contains(result.outputLog, "wrong difference") &&
                                       result.failedTests == 1 &&
                                       Contains(result.suites[0].tests[1].errorMessage, "wrong difference"),
              result.suites.empty() || result.suites[0].tests.size() < 2 ? "" : result.suites[0].tests[1].errorMessage);
        Check("without a debugger, not --gtest_break_on_failure", !Contains(result.outputLog, "break on failure"));
        Check("a discovered test's state follows", tests.FindTest("Math.Subtracts") &&
                                                   tests.FindTest("Math.Subtracts")->state == TestState::Failed);
        watched.Reset();
        Check("the failed tests run again", tests.RunFailedTests(config) && tests.WaitForRun(30000));
        result = tests.GetLastResult();
        Check("only those", Outcome(result) == "Math.Subtracts failed; ", Outcome(result));
        Check("one test", tests.RunTest(config, "Text.Splits") && tests.WaitForRun(30000));
        result = tests.GetLastResult();
        Check("only that one", Outcome(result) == "Text.Splits passed; ", Outcome(result));
        Check("the runs kept", tests.GetRunHistory().size() == 3);
        // A test that never ends: the run stopped
        watched.Reset();
        Check("a run that would not end", tests.RunTest(config, "Wait.Forever"));
        Check("starts its test", WaitFor([&] { return watched.started == 1; }, 15));
        Check("a second run while it runs: refused", !tests.RunAllTests(config));
        const auto stopAsked = std::chrono::steady_clock::now();
        tests.StopTestRun();
        Check("StopTestRun ends it", !tests.IsRunning() && watched.runsFinished == 1);
        Check("at once", std::chrono::steady_clock::now() - stopAsked < std::chrono::seconds(5));
        Check("the run after it starts", tests.RunTest(config, "Math.Adds") && tests.WaitForRun(30000) &&
                                         Outcome(tests.GetLastResult()) == "Math.Adds passed; ",
              Outcome(tests.GetLastResult()));
        // The results file: in the working directory, none without one (not
        // test_results.xml at the root of the drive)
        Check("no working directory: no results file asked for",
              !Contains(tests.GetLastResult().outputLog, "results to"), tests.GetLastResult().outputLog);
        config.workingDirectory = PathToUtf8(folder);
        tests.RunTest(config, "Math.Adds");
        tests.WaitForRun(30000);
        Check("a working directory: the results file there",
              Contains(tests.GetLastResult().outputLog, "results to " + PathToUtf8(folder / "test_results.xml")),
              tests.GetLastResult().outputLog);
        config.workingDirectory.clear();
        const fs::path exported = folder / PathFromUtf8("results \xC3\xA9.xml");
        Check("results exported (a UTF-8 path)", tests.ExportResults(PathToUtf8(exported), "xml") &&
                                                 fs::exists(exported));

        // Catch2's console output, read as it comes
        const std::string catchProgram = fake("fake-catch2");
        Check("Catch2: discovered", tests.DiscoverTests(catchProgram).size() == 2);
        config.executablePath = catchProgram;
        config.framework = tests.DetectFramework(catchProgram);
        watched.Reset();
        Check("Catch2: a run", tests.RunAllTests(config) && tests.WaitForRun(30000));
        result = tests.GetLastResult();
        Check("Catch2: each test", Outcome(result) == "Adds numbers passed; Splits text failed; ", Outcome(result) + "\n" + result.outputLog);
        Check("Catch2: in the suites discovery gave them",
              result.suites.size() == 2 && result.suites[0].name == "math" && result.suites[1].name == "string");
        Check("Catch2: where each test is", !result.suites.empty() && !result.suites[0].tests.empty() &&
                                            result.suites[0].tests[0].sourceLine == 3);
        Check("Catch2: the failure's expression", result.suites.size() == 2 &&
                                                  Contains(result.suites[1].tests[0].errorMessage, "CHECK( parts.size() == 3 )"),
              result.suites.size() == 2 ? result.suites[1].tests[0].errorMessage : "");
        Check("Catch2: each test said to start and to end", watched.started == 2 && watched.finished == 2);
        Check("Catch2: the failed one again", tests.RunFailedTests(config) && tests.WaitForRun(30000) &&
                                              Outcome(tests.GetLastResult()) == "Splits text failed; ",
              Outcome(tests.GetLastResult()));
        Check("no debug run without a debug manager", !tests.DebugAllTests(config));
    }

    std::cout << "== gdb itself\n";
    {
        const std::string gdbPath = FindGDBExecutable();
        if (gdbPath.empty()) {
            if (Required("gdb")) Check("gdb found", false, "not found, and CODERBOX_REQUIRE_PROGRAMS names it");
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

            // Through the debug manager and its gdb plugin, as the app debugs
            std::cout << "  through the debug manager:\n";
            UCDebugManager& manager = UCDebugManager::Instance();
            Check("the debug manager starts", manager.Initialize());
            const fs::path debugFolder = fs::temp_directory_path() / "CoderBox debug test";
            fs::create_directories(debugFolder, ec);
            auto plainCopy = [&](const std::string& name) {
                const fs::path copy = debugFolder / (name + kExe);
                fs::copy_file(PathFromUtf8(fake(name)), copy, fs::copy_options::overwrite_existing, ec);
                return PathToUtf8(copy);
            };
            std::mutex outputMutex;
            std::string programOutput;   // what the app's own handler is given
            auto programSaid = [&] {
                std::lock_guard<std::mutex> lock(outputMutex);
                return programOutput;
            };
            manager.onProgramOutput = [&](const std::string& text) {
                std::lock_guard<std::mutex> lock(outputMutex);
                programOutput += text;
            };
            auto debugRun = [&](const std::vector<std::string>& arguments) {
                {
                    std::lock_guard<std::mutex> lock(outputMutex);
                    programOutput.clear();
                }
                DebugLaunchConfig launch;
                launch.executablePath = plainCopy("fake-echo");
                launch.arguments = arguments;
                if (!manager.StartDebugging(launch)) return std::string("(not started)");
                WaitFor([&] { return !manager.IsDebugging(); }, 90);
                manager.StopDebugging();
                return programSaid();
            };
            // -exec-arguments takes them as they are: quotes and backslashes
            // reached the program, and gdb split one with a blank in two
            std::string said = debugRun({"--program-run", "x\"y", "back\\slash"});
            Check("the program's arguments, each as it was", Contains(said, "args=x\"y|back\\slash"), said);
            said = debugRun({"--program-run", "a b", "", "it's"});
            Check("one with a blank in it, an empty one", Contains(said, "args=a b||it's"), said);
#ifndef _WIN32
            {
                // Those need the shell gdb starts a program through, $SHELL:
                // one that starts another shell cost every breakpoint (gdb
                // took that shell for the program). The program has its own
                const std::string shell = GetEnvVar("SHELL");
                const fs::path wrapper = debugFolder / "shell-wrapper.sh";
                std::ofstream(wrapper) << "#!/bin/sh\nexec /bin/sh \"$@\"\n";
                fs::permissions(wrapper, fs::perms::owner_all, fs::perm_options::add, ec);
                SetEnvVar("SHELL", PathToUtf8(wrapper));
                std::atomic<int> stops{0};
                manager.onTargetStop = [&](StopReason, const SourceLocation&) { ++stops; };
                {
                    std::lock_guard<std::mutex> lock(outputMutex);
                    programOutput.clear();
                }
                DebugLaunchConfig launch;
                launch.executablePath = plainCopy("fake-echo");
                launch.arguments = {"--program-run", "a b"};
                launch.environment["CODERBOX_TEST_VAR"] = "from the launch";
                launch.stopOnEntry = true;
                const bool started = manager.StartDebugging(launch);
                Check("a SHELL that starts another shell: stops at main",
                      started && WaitFor([&] { return stops > 0; }, 60), programSaid());
                manager.Continue();
                WaitFor([&] { return !manager.IsDebugging(); }, 60);
                manager.StopDebugging();
                manager.onTargetStop = nullptr;
                said = programSaid();
                Check("the program has its own SHELL, and the launch's variables",
                      Contains(said, "args=a b") && Contains(said, "shell=" + PathToUtf8(wrapper) + " var=from the launch"),
                      said);
                SetEnvVar("SHELL", shell);
            }
#endif

            {
                // A launch that asks for LLDB gets it, though the session
                // before had gdb; the breakpoints are set in it; and the next
                // launch, which asks for none, gets the best one again
                UCLLDBPlugin probe;
                if (probe.IsAvailable()) {
                    std::atomic<int> stops{0};
                    std::atomic<int> reason{-1};
                    manager.onTargetStop = [&](StopReason why, const SourceLocation&) {
                        reason = static_cast<int>(why);
                        ++stops;
                    };
                    const int breakpoint = manager.GetBreakpointManager().AddFunctionBreakpoint("DebugTarget");
                    DebugLaunchConfig launch;
                    launch.executablePath = plainCopy("fake-echo");
                    launch.arguments = {"--debug-me"};
                    launch.debuggerType = DebuggerType::LLDB;
                    {
                        std::lock_guard<std::mutex> lock(outputMutex);
                        programOutput.clear();
                    }
                    const bool started = manager.StartDebugging(launch);
                    Check("LLDB, asked for after gdb", started && manager.GetActiveDebugger() &&
                                                           manager.GetActiveDebugger()->GetDebuggerType() ==
                                                               DebuggerType::LLDB);
                    Check("stops at the debug manager's breakpoint",
                          WaitFor([&] { return stops > 0; }, 60) &&
                              reason == static_cast<int>(StopReason::Breakpoint) &&
                              manager.GetCallStack(10).size() >= 2,
                          programSaid());
                    manager.Continue();
                    Check("then runs to the end", WaitFor([&] { return !manager.IsDebugging(); }, 60) &&
                                                      WaitFor([&] { return Contains(programSaid(), "debug-me says 45"); }, 10),
                          programSaid());
                    manager.StopDebugging();
                    manager.GetBreakpointManager().RemoveBreakpoint(breakpoint);
                    manager.onTargetStop = nullptr;
                    const std::string again = debugRun({"--program-run", "x"});
                    Check("and the next launch, none asked for: gdb again",
                          Contains(again, "args=x") && manager.GetActiveDebugger() &&
                              manager.GetActiveDebugger()->GetDebuggerType() == DebuggerType::GDB,
                          again);
                }
            }

            // The test debugger's debug run: the tests read from the program's
            // output, which the app's own handler still gets
            WatchedTestDebugger watched;
            watched.debugger.SetDebugManager(&manager);
            TestDebugConfig config;
            config.executablePath = plainCopy("fake-gtest");
            config.framework = TestFramework::GoogleTest;
            watched.debugger.DiscoverTests(config.executablePath);
            {
                std::lock_guard<std::mutex> lock(outputMutex);
                programOutput.clear();
            }
            // Break on failure (the default) sets breakpoints on Google Test's
            // failure functions, which this program has none of
            Check("the test debugger: a debug run", watched.debugger.DebugAllTests(config) &&
                                                    watched.debugger.WaitForRun(90000));
            TestRunResult result = watched.debugger.GetLastResult();
            Check("each test, read from the program's output",
                  Outcome(result) == "Math.Adds passed; Math.Subtracts failed; Text.Splits passed; ",
                  Outcome(result) + "\n" + result.outputLog);
            Check("the app's own handler still given the program's output",
                  Contains(programSaid(), "[ RUN      ] Math.Adds"), programSaid());
            // Stopped at a failure by a breakpoint where Google Test reports
            // it - not also by --gtest_break_on_failure's trap, after it: two
            // stops for one failure
            bool failureBreakpoint = false;
            for (const auto& bp : UCDebugManager::Instance().GetBreakpointManager().GetAllBreakpoints()) {
                if (bp.GetFunctionName() == "testing::internal::AssertHelper::operator=") failureBreakpoint = true;
            }
            Check("break on failure: a breakpoint where Google Test reports one, once",
                  failureBreakpoint && !Contains(result.outputLog, "fake-gtest: break on failure"), result.outputLog);
            watched.Reset();
            Check("a debug run that would not end", watched.debugger.DebugTest(config, "Wait.Forever"));
            Check("starts its test", WaitFor([&] { return watched.started == 1; }, 60));
            watched.debugger.StopTestRun();
            Check("StopTestRun ends it, and the debug session",
                  !watched.debugger.IsRunning() && watched.runsFinished == 1 &&
                      WaitFor([&] { return !manager.IsDebugging(); }, 10));
            watched.debugger.SetDebugManager(nullptr);
            Check("the handlers it had, back", static_cast<bool>(manager.onProgramOutput));
            manager.Shutdown();
            fs::remove_all(debugFolder, ec);
        }
    }

    std::cout << "== lldb itself\n";
    {
        const std::string lldbPath = FindLLDBExecutable();
        if (lldbPath.empty()) {
            if (Required("lldb")) Check("lldb found", false, "not found, and CODERBOX_REQUIRE_PROGRAMS names it");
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
            if (plugin.IsAvailable()) {
                // A program that waits, run by lldb: paused, continued, ended
                DebugLaunchConfig launch;
                launch.executablePath = fake("fake-echo");
                launch.arguments = {"--wait-for-break", "--verbose", "a \"b\"", "back\\slash", "tick `1+2`", "\xC3\xA9"};
                std::mutex outputMutex;
                std::string output;   // what lldb said, for a failure's message
                plugin.onOutput = [&](const std::string& text) {
                    std::lock_guard<std::mutex> lock(outputMutex);
                    output += text;
                };
                auto said = [&] {
                    std::lock_guard<std::mutex> lock(outputMutex);
                    return output;
                };
                fs::remove(log, ec);
                Check("runs a program", plugin.Launch(launch) &&
                                        plugin.GetSessionState() == DebugSessionState::Running);
                Check("which starts, each argument whole",
                      WaitFor([&] {
                          return Contains(ReadLog(log),
                                          "fake-echo: waiting, args=--verbose|a \"b\"|back\\slash|tick `1+2`|\xC3\xA9");
                      }, 15),
                      ReadLog(log));
                Check("Pause stops it", plugin.Pause() &&
                      WaitFor([&] { return plugin.GetSessionState() == DebugSessionState::Paused; }, 15),
                      DebugSessionStateToString(plugin.GetSessionState()) + "; lldb said: " + said());
                Check("Continue", plugin.Continue() && plugin.GetSessionState() == DebugSessionState::Running);
                const auto before = std::chrono::steady_clock::now();
                plugin.Terminate();
                const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
                Check("Terminate while it runs: ended, without waiting for lldb to be killed",
                      plugin.GetSessionState() == DebugSessionState::Terminated && !plugin.IsSessionActive() &&
                      seconds < 5, std::to_string(seconds) + " s");
            }
            if (plugin.IsAvailable()) {
                // What the debug view asks once the program has stopped
                std::cout << "  what the debug view asks:\n";
                UCLLDBPlugin lldb;
                std::mutex stopMutex;
                std::vector<std::pair<StopReason, SourceLocation>> stops;
                std::string programOutput;
                lldb.onTargetStop = [&](StopReason reason, const SourceLocation& where) {
                    std::lock_guard<std::mutex> lock(stopMutex);
                    stops.emplace_back(reason, where);
                };
                lldb.onProgramOutput = [&](const std::string& text) {
                    std::lock_guard<std::mutex> lock(stopMutex);
                    programOutput += text;
                };
                auto stopCount = [&] {
                    std::lock_guard<std::mutex> lock(stopMutex);
                    return stops.size();
                };
                auto lastStop = [&] {
                    std::lock_guard<std::mutex> lock(stopMutex);
                    return stops.empty() ? std::make_pair(StopReason::UnknownStop, SourceLocation{}) : stops.back();
                };
                Breakpoint breakpoint;
                lldb.onBeforeRun = [&] { breakpoint = lldb.AddFunctionBreakpoint("DebugTarget"); };
                DebugLaunchConfig launch;
                launch.executablePath = fake("fake-echo");
                launch.arguments = {"--debug-me"};
                Check("a function breakpoint, set before the run", lldb.Launch(launch) && breakpoint.debuggerId > 0 &&
                                                                       breakpoint.verified);
                Check("stops there", WaitFor([&] { return stopCount() == 1; }, 30) &&
                                         lastStop().first == StopReason::Breakpoint &&
                                         lldb.GetSessionState() == DebugSessionState::Paused);
                const SourceLocation at = lastStop().second;
                Check("where: the source file and line", Contains(at.filePath, "standin_program.cpp") && at.line > 0,
                      at.filePath + ":" + std::to_string(at.line));
                const auto frames = lldb.GetCallStack(50);
                // "DebugTarget", in an anonymous namespace: without its arguments
                Check("the call stack", frames.size() >= 2 && EndsWith(frames[0].functionName, "::DebugTarget") &&
                                            frames[0].location.line == at.line && frames[0].hasDebugInfo &&
                                            frames[1].level == 1,
                      frames.empty() ? "none" : frames[0].functionName);
                const auto arguments = lldb.GetArguments();
                Check("the arguments", arguments.size() == 2 && arguments[0].name == "a" && arguments[0].value == "20" &&
                                           arguments[1].name == "b" && arguments[1].type == "int");
                // Two lines on: the struct and the vector hold their values
                Check("step over", lldb.StepOver() && WaitFor([&] { return stopCount() == 2; }, 30) &&
                                       lastStop().first == StopReason::Step &&
                                       lastStop().second.line == at.line + 1);
                Check("again", lldb.StepOver() && WaitFor([&] { return stopCount() == 3; }, 30) &&
                                   lastStop().second.line == at.line + 2);
                const auto locals = lldb.GetLocals();
                auto find = [](const std::vector<Variable>& variables, const std::string& name) {
                    for (const auto& variable : variables) {
                        if (variable.name == name) return variable;
                    }
                    return Variable{};
                };
                const Variable shape = find(locals, "shape"), numbers = find(locals, "numbers");
                Check("the locals", shape.type == "DebugShape" && shape.variablesReference > 0 &&
                                        Contains(numbers.value, "size=3") && find(locals, "sum").type == "int",
                      std::to_string(locals.size()) + " locals");
                const auto members = lldb.ExpandVariable(shape.variablesReference);
                Check("a struct, opened", members.size() == 3 && members[0].name == "corner" &&
                                              members[1].name == "sides" && Contains(members[2].value, "\"triangle\""));
                const auto corner = members.empty() ? std::vector<Variable>{}
                                                    : lldb.ExpandVariable(members[0].variablesReference);
                Check("one inside it", corner.size() == 2 && corner[0].name == "x" && corner[0].value == "20" &&
                                           corner[1].value == "22");
                const auto elements = lldb.ExpandVariable(numbers.variablesReference);
                Check("a std::vector, opened", elements.size() == 3 && elements[0].name == "[0]" &&
                                                   elements[2].value == "3");
                const EvaluationResult sum = lldb.Evaluate("shape.corner.x + shape.corner.y");
                Check("an expression", sum.success && sum.variable.value == "42" && sum.variable.type == "int",
                      sum.variable.value + sum.errorMessage);
                const EvaluationResult missing = lldb.Evaluate("no_such_name");
                Check("one that is not", !missing.success && Contains(missing.errorMessage, "no_such_name"),
                      missing.errorMessage);
                const EvaluationResult whole = lldb.Evaluate("shape");
                Check("a struct as a watch, opened",
                      whole.success && whole.variable.variablesReference > 0 &&
                          lldb.ExpandVariable(whole.variable.variablesReference).size() == 3);
                const auto threads = lldb.GetThreads();
                Check("the threads", !threads.empty() && threads[0].isCurrent && threads[0].id == 1);
                Check("the registers", !lldb.GetRegisters().empty());
                Check("another frame", lldb.SwitchFrame(1) && lldb.GetCurrentFrame().level == 1 && lldb.SwitchFrame(0));
                // Memory: the struct's first int, read, then written - which
                // the program's answer shows: 7 + 22 + 3 elements
                const EvaluationResult address = lldb.Evaluate("&shape.corner.x");
                uint64_t where = 0;
                try {
                    where = std::stoull(address.variable.value, nullptr, 16);
                } catch (...) {
                }
                const MemoryRegion memory = lldb.ReadMemory(where, 4);
                Check("memory read", memory.data.size() == 4 && memory.data[0] == 20, address.variable.value);
                Check("memory written", lldb.WriteMemory(where, {7}) &&
                                            lldb.Evaluate("shape.corner.x").variable.value == "7");
                Check("step out", lldb.StepOut() && WaitFor([&] { return stopCount() == 4; }, 30) &&
                                      lastStop().first == StopReason::FunctionFinished);
                Check("continue to the end", lldb.Continue() && WaitFor([&] {
                          return lldb.GetSessionState() == DebugSessionState::Terminated;
                      }, 30) && lastStop().first == StopReason::ExitNormal);
                {
                    std::lock_guard<std::mutex> lock(stopMutex);
                    Check("the program's output, and what it computed", Contains(programOutput, "debug-me says 32"),
                          programOutput);
                }
                lldb.Terminate();
                // Stop on entry, a working folder, a variable: where it starts
                stops.clear();
                const fs::path workFolder = folder / PathFromUtf8("lldb work \xC3\xA9");
                fs::create_directories(workFolder, ec);
                launch = DebugLaunchConfig{};
                launch.executablePath = fake("fake-echo");
                launch.arguments = {"--program-run", "a b"};
                launch.workingDirectory = PathToUtf8(workFolder);
                launch.environment["CODERBOX_TEST_VAR"] = "lldb's";
                launch.stopOnEntry = true;
                {
                    std::lock_guard<std::mutex> lock(stopMutex);
                    programOutput.clear();
                }
                lldb.onBeforeRun = nullptr;
                Check("stop on entry: at main", lldb.Launch(launch) && WaitFor([&] { return stopCount() == 1; }, 30) &&
                                                    lldb.GetCallStack(1).size() == 1 &&
                                                    lldb.GetCallStack(1)[0].functionName == "main");
                Check("then on to the end", lldb.Continue() && WaitFor([&] {
                          return lldb.GetSessionState() == DebugSessionState::Terminated;
                      }, 30));
                {
                    std::lock_guard<std::mutex> lock(stopMutex);
                    Check("its arguments, variables and folder",
                          Contains(programOutput, "args=a b") && Contains(programOutput, "var=lldb's") &&
                              Contains(programOutput, "cwd=" + PathToUtf8(workFolder)),
                          programOutput);
                }
                lldb.Terminate();
                DebugLaunchConfig none;
                none.executablePath = PathToUtf8(folder / "no-such-program");
                std::string error;
                lldb.onError = [&](const std::string& text) { error = text; };
                const bool launched = lldb.Launch(none);
                lldb.onError = nullptr;
                Check("a program that is not there: Launch says so",
                      !launched && Contains(error, "Failed to load executable") &&
                          lldb.GetSessionState() == DebugSessionState::ErrorState,
                      error + " (" + DebugSessionStateToString(lldb.GetSessionState()) + ")");
            }
        }
    }

    std::cout << "== A debug adapter as the debugger, with lldb-dap\n";
    {
        Check("a command line, in words", SplitCommandLine("python -m  debugpy.adapter") ==
                                              std::vector<std::string>{"python", "-m", "debugpy.adapter"});
        Check("a word in quotes, with blanks and a quote",
              SplitCommandLine("\"C:\\Program Files\\LLVM\\bin\\lldb-dap.exe\" --x \"a \\\"b\\\"\" \"\"") ==
                  std::vector<std::string>{"C:\\Program Files\\LLVM\\bin\\lldb-dap.exe", "--x", "a \"b\"", ""});
        std::string adapter;
        for (const char* name : {"lldb-dap", "lldb-dap-20", "lldb-dap-19", "lldb-dap-18"}) {
            if (adapter.empty()) adapter = FindCommand(name);
        }
        // One that is there but does not start (as LLVM's lldb on the Windows
        // CI runner): not tested, as lldb is not
        std::string usage;
        if (!adapter.empty()) {
            RunOptions options;
            options.timeLimit = std::chrono::seconds(20);
            usage = RunProgram({adapter, "--help"}, options).output;
        }
        if (adapter.empty() || !Contains(usage, "USAGE")) {
            const std::string why = adapter.empty() ? "no lldb-dap" : adapter + " does not start";
            if (Required("lldb-dap")) Check("lldb-dap runs", false, why + ", and CODERBOX_REQUIRE_PROGRAMS names it");
            else std::cout << "  skipped: " << why << "\n";
        } else {
            std::cout << "  " << adapter << "\n";
            UCDAPDebuggerPlugin dap;
            dap.SetDebuggerPath(adapter);
            std::mutex stopMutex;
            std::vector<std::pair<StopReason, SourceLocation>> stops;
            std::string programOutput, errors;
            dap.onTargetStop = [&](StopReason reason, const SourceLocation& where) {
                std::lock_guard<std::mutex> lock(stopMutex);
                stops.emplace_back(reason, where);
            };
            dap.onProgramOutput = [&](const std::string& text) {
                std::lock_guard<std::mutex> lock(stopMutex);
                programOutput += text;
            };
            dap.onError = [&](const std::string& text) {
                std::lock_guard<std::mutex> lock(stopMutex);
                errors += text + "\n";
            };
            auto stopCount = [&] {
                std::lock_guard<std::mutex> lock(stopMutex);
                return stops.size();
            };
            auto lastStop = [&] {
                std::lock_guard<std::mutex> lock(stopMutex);
                return stops.empty() ? std::make_pair(StopReason::UnknownStop, SourceLocation{}) : stops.back();
            };
            auto said = [&] {
                std::lock_guard<std::mutex> lock(stopMutex);
                return programOutput + errors;
            };
            Check("available", dap.IsAvailable());
            Breakpoint breakpoint;
            dap.onBeforeRun = [&] { breakpoint = dap.AddFunctionBreakpoint("DebugTarget"); };
            DebugLaunchConfig launch;
            launch.executablePath = fake("fake-echo");
            launch.arguments = {"--debug-me"};
            Check("a function breakpoint, set before the run", dap.Launch(launch) && breakpoint.debuggerId > 0 &&
                                                                   breakpoint.verified, said());
            Check("stops there", WaitFor([&] { return stopCount() == 1; }, 30) &&
                                     lastStop().first == StopReason::Breakpoint &&
                                     Contains(lastStop().second.filePath, "standin_program.cpp"),
                  said());
            const int line = lastStop().second.line;
            const auto frames = dap.GetCallStack(20);
            Check("the call stack", frames.size() >= 2 && EndsWith(frames[0].functionName, "DebugTarget") &&
                                        frames[0].location.line == line,
                  frames.empty() ? "none" : frames[0].functionName);
            Check("step over, twice", dap.StepOver() && WaitFor([&] { return stopCount() == 2; }, 30) &&
                                          dap.StepOver() && WaitFor([&] { return stopCount() == 3; }, 30) &&
                                          lastStop().first == StopReason::Step && lastStop().second.line == line + 2);
            const auto locals = dap.GetLocals();
            Variable shape;
            for (const auto& variable : locals) {
                if (variable.name == "shape") shape = variable;
            }
            Check("the locals", locals.size() >= 4 && shape.variablesReference > 0, std::to_string(locals.size()));
            const auto members = dap.ExpandVariable(shape.variablesReference);
            Check("a struct, opened", members.size() == 3 && members[0].name == "corner");
            const EvaluationResult sum = dap.Evaluate("shape.corner.x + shape.corner.y");
            Check("an expression", sum.success && sum.variable.value == "42", sum.variable.value + sum.errorMessage);
            const EvaluationResult missing = dap.Evaluate("no_such_name");
            Check("one that is not", !missing.success && Contains(missing.errorMessage, "no_such_name"),
                  missing.errorMessage);
            Check("the threads", dap.GetThreads().size() == 1);
            Check("the registers", !dap.GetRegisters().empty());
            Check("continue to the end", dap.Continue() && WaitFor([&] {
                      return dap.GetSessionState() == DebugSessionState::Terminated;
                  }, 30) && lastStop().first == StopReason::ExitNormal);
            Check("the program's output", WaitFor([&] { return Contains(said(), "debug-me says 45"); }, 10), said());
            dap.Terminate();
            {
                std::lock_guard<std::mutex> lock(stopMutex);
                stops.clear();
                programOutput.clear();
            }
            const fs::path workFolder = folder / PathFromUtf8("dap work \xC3\xA9");
            fs::create_directories(workFolder, ec);
            launch = DebugLaunchConfig{};
            launch.executablePath = fake("fake-echo");
            launch.arguments = {"--program-run", "a b"};
            launch.workingDirectory = PathToUtf8(workFolder);
            launch.environment["CODERBOX_TEST_VAR"] = "the adapter's";
            launch.stopOnEntry = true;
            dap.onBeforeRun = nullptr;
            Check("stop on entry: at main", dap.Launch(launch) && WaitFor([&] { return stopCount() == 1; }, 30) &&
                                                lastStop().first == StopReason::LocationReached &&
                                                dap.GetCurrentFrame().functionName == "main",
                  said());
            Check("then on to the end", dap.Continue() && WaitFor([&] {
                      return dap.GetSessionState() == DebugSessionState::Terminated;
                  }, 30));
            Check("its arguments, variables and folder",
                  WaitFor([&] {
                      const std::string text = said();
                      return Contains(text, "args=a b") && Contains(text, "var=the adapter's") &&
                             Contains(text, "cwd=" + PathToUtf8(workFolder));
                  }, 10),
                  said());
            dap.Terminate();
            launch = DebugLaunchConfig{};
            launch.executablePath = PathToUtf8(folder / "no-such-program");
            {
                std::lock_guard<std::mutex> lock(stopMutex);
                errors.clear();
            }
            Check("a program that is not there: Launch says so",
                  !dap.Launch(launch) && dap.GetSessionState() == DebugSessionState::ErrorState && !said().empty(),
                  said());
        }
    }

#ifdef CODERBOX_PLUGIN_LUA_ENABLED
    std::cout << "== The Lua plugin's REPL, with Lua itself\n";
    {
        UCLuaPlugin lua;
        if (!lua.IsAvailable()) {
            if (Required("lua")) Check("lua found", false, "not found, and CODERBOX_REQUIRE_PROGRAMS names it");
            else std::cout << "  skipped: no lua\n";
        } else {
            std::cout << "  " << lua.GetCompilerPath() << "\n";
            std::mutex outputMutex;
            std::string output;
            auto said = [&] {
                std::lock_guard<std::mutex> lock(outputMutex);
                return output;
            };
            const bool started = lua.StartRepl([&](const std::string& text) {
                std::lock_guard<std::mutex> lock(outputMutex);
                output += text;
            });
            Check("starts (lua -i, on Windows too: it ran each line as a program of its own there)", started);
            if (started) {
                auto times = [](const std::string& text, const std::string& part) {
                    int n = 0;
                    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) ++n;
                    return n;
                };
                // Sent at once: before lua has asked for a line
                Check("a line answered", lua.SendReplInput("print(6 * 7)") &&
                                         WaitFor([&] { return Contains(said(), "42"); }, 15), said());
                // Lua built with readline repeats it, one without does not
                // (Windows'): either way it shows once, after the prompt
                Check("the line, once, after the prompt",
                      times(said(), "print(6 * 7)") == 1 && Contains(said(), "> print(6 * 7)\n"), said());
                // One session: a variable set by one line is there for the next
                Check("one session for every line", lua.SendReplInput("x = '\xC3\xA9'") &&
                                                    lua.SendReplInput("print('length', #x)") &&
                                                    WaitFor([&] { return Contains(said(), "length\t2"); }, 15),
                      said());
                Check("two lines sent at once: each once",
                      times(said(), "x = '\xC3\xA9'") == 1 && times(said(), "print('length', #x)") == 1, said());
                Check("its errors with its output", lua.SendReplInput("error('boom')") &&
                                                    WaitFor([&] { return Contains(said(), "boom"); }, 15), said());
                lua.StopRepl();
                Check("StopRepl ends it", !lua.IsReplRunning());
                Check("a line once stopped: not sent", !lua.SendReplInput("print(1)"));
                // Ended by itself (os.exit): not running, and it starts again
                Check("starts again", lua.StartRepl([](const std::string&) {}));
                lua.SendReplInput("os.exit(0)");
                Check("os.exit: no longer running", WaitFor([&] { return !lua.IsReplRunning(); }, 15));
                lua.StopRepl();
            }
        }
    }
#endif

    fs::remove_all(folder, ec);
    fs::remove(log, ec);
    std::cout << (failures ? "FAILED: " + std::to_string(failures) + "\n" : "All passed\n");
    return failures ? 1 : 0;
}
