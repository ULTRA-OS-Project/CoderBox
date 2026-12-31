// Tests/test_output_parsers.cpp
// CoderBox's compiler-output parsers against the lines real toolchains print:
// Windows paths with a drive, MSVC / clang-cl, MSBuild (which lists each error
// again at the end), dotnet, javac, gfortran, fpc, Go, Lua, Python, and the
// CR LF that ends a Windows program's lines; and starting programs (a folder
// with a non-ASCII name, one not found, a time limit, a plugin's Cancel).
// Needs no compiler to run:
//   cmake -DCODERBOX_BUILD_TESTS=ON .. && cmake --build . --target CoderBoxParserTests && ctest
// Version: 1.0.0
// Last Modified: 2026-12-28
// Author: UltraCanvas Framework / CoderBox
#include "Build/UCBuildManager.h"
#include "Build/UCBuildOutput.h"
#ifdef CODERBOX_PLUGIN_GO_ENABLED
#include "Build/Plugins/UCGoPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
#include "Build/Plugins/UCLuaPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_JAVA_ENABLED
#include "Build/Plugins/UCJavaPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_FORTRAN_ENABLED
#include "Build/Plugins/UCFortranPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_FREEPASCAL_ENABLED
#include "Build/Plugins/UCFreePascalPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_CSHARP_ENABLED
#include "Build/Plugins/UCCSharpPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_PYTHON_ENABLED
#include "Build/Plugins/UCPythonPlugin.h"
#endif
#include "Build/UCPathUtf8.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif
using namespace UltraCanvas::CoderBox;

static int failures = 0;
static const char* Kind(CompilerMessageType t) {
    switch (t) { case CompilerMessageType::Error: return "error"; case CompilerMessageType::FatalError: return "fatal";
                 case CompilerMessageType::Warning: return "warning"; case CompilerMessageType::Note: return "note"; default: return "info"; }
}
// Expect: kind, file, line, column, message (code shown as [code] when set)
static void Check(const std::string& what, const CompilerMessage& m, const std::string& kind,
                  const std::string& file = "", int line = 0, int col = 0, const std::string& text = "") {
    std::string got = std::string(Kind(m.type)) + " <" + m.filePath + "> " + std::to_string(m.line) + ":" + std::to_string(m.column) +
                      (m.code.empty() ? "" : " [" + m.code + "]") + " <" + m.message + ">";
    bool ok = kind == Kind(m.type) && file == m.filePath && line == m.line && col == m.column &&
              (text.empty() || m.message == text);
    if (!ok) ++failures;
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n         " << got << "\n";
}

int main() {
    std::cout << "== GCC / CMake build output parser\n";
    {
        auto p = UCBuildOutput::GetParserForCompiler(CompilerType::GPlusPlus);
        Check("cl error, column, MSBuild project", p->ParseLine(R"(  C:\src\app\main.cpp(12,5): error C2065: 'x': undeclared identifier [C:\build\app.vcxproj])"),
              "error", R"(C:\src\app\main.cpp)", 12, 5, "'x': undeclared identifier");
        Check("cl warning, no column", p->ParseLine(R"(C:\src\app\main.cpp(7): warning C4189: 'y': local variable is initialized but not referenced)"),
              "warning", R"(C:\src\app\main.cpp)", 7, 0, "'y': local variable is initialized but not referenced");
        Check("cl note", p->ParseLine(R"(C:\src\app\util.h(3): note: see declaration of 'f')"), "note", R"(C:\src\app\util.h)", 3, 0, "see declaration of 'f'");
        Check("cl fatal error", p->ParseLine(R"(C:\src\app\main.cpp(1): fatal error C1083: Cannot open include file: 'foo.h': No such file or directory)"),
              "fatal", R"(C:\src\app\main.cpp)", 1, 0, "Cannot open include file: 'foo.h': No such file or directory");
        Check("path with brackets", p->ParseLine(R"(C:\Program Files (x86)\Lib\x.h(40,1): error C2143: syntax error: missing ';' before '}')"),
              "error", R"(C:\Program Files (x86)\Lib\x.h)", 40, 1, "syntax error: missing ';' before '}'");
        Check("clang-cl keeps its warning flag", p->ParseLine(R"(src\main.cpp(2,9): warning: unused variable 'u' [-Wunused-variable])"),
              "warning", R"(src\main.cpp)", 2, 9, "unused variable 'u' [-Wunused-variable]");
        Check("linker, object file", p->ParseLine(R"x(main.obj : error LNK2019: unresolved external symbol "int __cdecl f(void)" (?f@@YAHXZ) referenced in function main [C:\build\app.vcxproj])x"),
              "error", "", 0, 0, R"x(main.obj: unresolved external symbol "int __cdecl f(void)" (?f@@YAHXZ) referenced in function main)x");
        Check("linker, LINK", p->ParseLine("LINK : fatal error LNK1104: cannot open file 'foo.lib'"), "fatal", "", 0, 0, "LINK: cannot open file 'foo.lib'");
        Check("cl command line", p->ParseLine("cl : command line warning D9002: ignoring unknown option '/foo'"), "warning", "", 0, 0, "cl: ignoring unknown option '/foo'");
        Check("MinGW g++ with a drive", p->ParseLine(R"(C:\src\app\main.cpp:6:12: error: 'x' was not declared in this scope)"),
              "error", R"(C:\src\app\main.cpp)", 6, 12);
        Check("MSBuild 0 Warning(s)", p->ParseLine("    0 Warning(s)"), "info");
        Check("MSBuild 1 Error(s)", p->ParseLine("    1 Error(s)"), "info");
        Check("MSBuild Build FAILED.", p->ParseLine("Build FAILED."), "info");
        Check("clang summary", p->ParseLine("1 warning and 1 error generated."), "info");
        Check("clang summary, errors", p->ParseLine("3 errors generated."), "info");
        Check("gcc still: a real error word", p->ParseLine("collect2.exe: error: ld returned 1 exit status"), "error", "", 0, 0);
    }
    std::cout << "== A whole MSBuild build through UCBuildOutput (each error listed again at the end)\n";
    {
        UCBuildOutput out; out.SetParser(UCBuildOutput::GetParserForCompiler(CompilerType::GPlusPlus));
        for (const char* l : {"MSBuild version 17.9.8+b34f75857 for .NET Framework", "  main.cpp",
                              R"(C:\src\app\main.cpp(6,12): error C2065: 'x': undeclared identifier [C:\build\app.vcxproj])",
                              R"(C:\src\app\main.cpp(2,9): warning C4101: 'u': unreferenced local variable [C:\build\app.vcxproj])", "",
                              "Build FAILED.", "",
                              R"("C:\build\app.sln" (default target) (1) ->)",
                              R"(  C:\src\app\main.cpp(2,9): warning C4101: 'u': unreferenced local variable [C:\build\app.vcxproj])",
                              R"(  C:\src\app\main.cpp(6,12): error C2065: 'x': undeclared identifier [C:\build\app.vcxproj])", "",
                              "    1 Warning(s)", "    1 Error(s)", "", "Time Elapsed 00:00:01.23"})
            out.ProcessLine(l);
        const bool ok = out.GetErrorCount() == 1 && out.GetWarningCount() == 1;
        if (!ok) ++failures;
        std::cout << (ok ? "  ok   " : "  FAIL ") << "counts: " << out.GetErrorCount() << " error, " << out.GetWarningCount() << " warning\n";
    }

#ifdef CODERBOX_PLUGIN_GO_ENABLED
    std::cout << "== Go\n";
    {
        UCGoPlugin go;
        Check("absolute, drive", go.ParseOutputLine(R"(C:\src\app\main.go:4:2: declared and not used: x)"), "error", R"(C:\src\app\main.go)", 4, 2, "declared and not used: x");
        Check("relative", go.ParseOutputLine(R"(.\main.go:4:2: declared and not used: x)"), "error", R"(.\main.go)", 4, 2);
        Check("no column", go.ParseOutputLine(R"(C:\src\app\main.go:9: undefined: y)"), "error", R"(C:\src\app\main.go)", 9, 0);
    }
#endif
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
    std::cout << "== Lua\n";
    {
        UCLuaPlugin lua;
        Check("interpreter in Program Files", lua.ParseOutputLine(R"(C:\Program Files\Lua\lua.exe: C:\src\bad.lua:2: ')' expected near 'local')"),
              "error", R"(C:\src\bad.lua)", 2, 0, "')' expected near 'local'");
        Check("luac54", lua.ParseOutputLine(R"(luac54: C:\src\bad.lua:2: unexpected symbol near 'x')"), "error", R"(C:\src\bad.lua)", 2, 0);
        Check("no interpreter name", lua.ParseOutputLine(R"(C:\src\bad.lua:2: syntax error near 'end')"), "error", R"(C:\src\bad.lua)", 2, 0);
        Check("traceback entry", lua.ParseOutputLine("\t" R"(C:\src\a.lua:5: in main chunk)"), "note", R"(C:\src\a.lua)", 5, 0);
        Check("Linux still", lua.ParseOutputLine("lua: /home/u/bad.lua:2: ')' expected near 'local'"), "error", "/home/u/bad.lua", 2, 0);
        Check("Linux path with lua in it", lua.ParseOutputLine("/usr/bin/lua5.4: /home/u/lua stuff/bad.lua:3: attempt to call a nil value (global 'f')"),
              "error", "/home/u/lua stuff/bad.lua", 3, 0);
    }
#endif
#ifdef CODERBOX_PLUGIN_JAVA_ENABLED
    std::cout << "== Java\n";
    {
        UCJavaPlugin java;
        Check("javac, drive", java.ParseOutputLine(R"(C:\src\app\Main.java:3: error: incompatible types: String cannot be converted to int)"),
              "error", R"(C:\src\app\Main.java)", 3, 0, "incompatible types: String cannot be converted to int");
        Check("javac warning", java.ParseOutputLine(R"(C:\src\app\Main.java:8: warning: [removal] Integer(int) in Integer has been deprecated)"),
              "warning", R"(C:\src\app\Main.java)", 8, 0);
    }
#endif
#ifdef CODERBOX_PLUGIN_FORTRAN_ENABLED
    std::cout << "== Fortran (gfortran)\n";
    {
        UCFortranPlugin f;
        f.ParseOutputLine(R"(C:\src\app\bad.f90:3:6:)"); f.ParseOutputLine(""); f.ParseOutputLine("    3 |   i = 'a'"); f.ParseOutputLine("      |      1");
        Check("block with a drive", f.ParseOutputLine("Error: Cannot convert CHARACTER(1) to INTEGER(4) at (1)"),
              "error", R"(C:\src\app\bad.f90)", 3, 6);
    }
#endif
#ifdef CODERBOX_PLUGIN_FREEPASCAL_ENABLED
    std::cout << "== FreePascal\n";
    {
        UCFreePascalPlugin fp;
        Check("error, drive", fp.ParseOutputLine(R"(C:\src\app\hello.pas(3,5) Error: Identifier not found "x")"), "error", R"(C:\src\app\hello.pas)", 3, 5);
        Check("summary: errors compiling module", fp.ParseOutputLine(R"(C:\src\app\hello.pas(5) Fatal: There were 1 errors compiling module, stopping)"), "info", R"(C:\src\app\hello.pas)", 5, 0);
        Check("summary: compilation aborted", fp.ParseOutputLine("Fatal: Compilation aborted"), "info");
        Check("summary: returned an error exitcode", fp.ParseOutputLine(R"(Error: C:\FPC\3.2.2\bin\i386-win32\ppcrossx64.exe returned an error exitcode)"), "info");
        Check("a real fatal still", fp.ParseOutputLine(R"(C:\src\app\hello.pas(1,10) Fatal: Can't find unit Foo used by Hello)"), "fatal", R"(C:\src\app\hello.pas)", 1, 10);
    }
#endif
#ifdef CODERBOX_PLUGIN_CSHARP_ENABLED
    std::cout << "== C# (csc, mcs, dotnet build)\n";
    {
        UCCSharpPlugin cs;
        Check("csc", cs.ParseOutputLine(R"(C:\src\app\Program.cs(3,9): error CS0029: Cannot implicitly convert type 'string' to 'int')"),
              "error", R"(C:\src\app\Program.cs)", 3, 9, "CS0029: Cannot implicitly convert type 'string' to 'int'");
        Check("dotnet build, project at the end, indented", cs.ParseOutputLine(R"(    C:\src\app\Program.cs(3,9): error CS0029: Cannot implicitly convert type 'string' to 'int' [C:\src\app\app.csproj])"),
              "error", R"(C:\src\app\Program.cs)", 3, 9, "CS0029: Cannot implicitly convert type 'string' to 'int'");
        Check("MSBuild code", cs.ParseOutputLine(R"(C:\Program Files\dotnet\sdk\8.0.100\Microsoft.Common.CurrentVersion.targets(4651,5): error MSB3021: Unable to copy file "obj\Debug\app.dll" to "bin\Debug\app.dll". [C:\src\app\app.csproj])"),
              "error", R"(C:\Program Files\dotnet\sdk\8.0.100\Microsoft.Common.CurrentVersion.targets)", 4651, 5);
        Check("NuGet", cs.ParseOutputLine(R"(C:\src\app\app.csproj : error NU1101: Unable to find package Foo. No packages exist with this id in source(s): nuget.org)"),
              "error", R"(C:\src\app\app.csproj)", 0, 0, "NU1101: Unable to find package Foo. No packages exist with this id in source(s): nuget.org");
        Check("CSC tool", cs.ParseOutputLine("CSC : error CS2001: Source file 'C:\\src\\x.cs' could not be found."), "error", "", 0, 0, "CS2001: Source file 'C:\\src\\x.cs' could not be found.");
        Check("Build FAILED.", cs.ParseOutputLine("Build FAILED."), "info");
        Check("1 Error(s)", cs.ParseOutputLine("    1 Error(s)"), "info");
        Check("Build failed with", cs.ParseOutputLine("Build failed with 1 error(s) in 1.8s"), "info");
        Check("terminal logger", cs.ParseOutputLine("  app net8.0 failed with 1 error(s) (0.9s)"), "info");
        Check("warning, a range", cs.ParseOutputLine(R"(C:\src\app\Program.cs(5,13,5,14): warning CS0168: The variable 'e' is declared but never used [C:\src\app\app.csproj])"),
              "warning", R"(C:\src\app\Program.cs)", 5, 13);
    }
#endif
#ifdef CODERBOX_PLUGIN_PYTHON_ENABLED
    std::cout << "== Python (a Windows traceback)\n";
    {
        UCPythonPlugin py;
        py.ParseOutputLine("Traceback (most recent call last):");
        py.ParseOutputLine(R"(  File "C:\src\app\main.py", line 2, in <module>)");
        py.ParseOutputLine("    print(x)");
        Check("NameError", py.ParseOutputLine("NameError: name 'x' is not defined"), "error", R"(C:\src\app\main.py)", 2, 0);
    }

#endif
    std::cout << "== CR LF from a pipe, a CR at the end of one read\n";
    {
        std::string o, e;
#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
        HANDLE outRead, outWrite, errRead, errWrite;
        CreatePipe(&outRead, &outWrite, &sa, 0); CreatePipe(&errRead, &errWrite, &sa, 0);
        std::thread writer([&] {
            auto w = [](HANDLE h, const char* s) { DWORD n = 0; WriteFile(h, s, static_cast<DWORD>(strlen(s)), &n, nullptr); std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
            w(outWrite, "SyntaxError: x\r"); w(outWrite, "\nnext\r\n"); w(outWrite, "bare\rcr\r"); w(errWrite, "e1\r\ne2\r");
            CloseHandle(outWrite); CloseHandle(errWrite);
        });
        ReadPipesTogether(outRead, errRead, [&](const char* d, size_t n) { o.append(d, n); }, [&](const char* d, size_t n) { e.append(d, n); });
        writer.join(); CloseHandle(outRead); CloseHandle(errRead);
#else
        int out[2], err[2];
        if (pipe(out) != 0 || pipe(err) != 0) return 2;
        std::thread writer([&] {
            auto w = [](int fd, const char* s) { if (write(fd, s, strlen(s)) < 0) return; std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
            w(out[1], "SyntaxError: x\r"); w(out[1], "\nnext\r\n"); w(out[1], "bare\rcr\r"); w(err[1], "e1\r\ne2\r");
            close(out[1]); close(err[1]);
        });
        ReadPipesTogether(out[0], err[0], [&](const char* d, size_t n) { o.append(d, n); }, [&](const char* d, size_t n) { e.append(d, n); });
        writer.join(); close(out[0]); close(err[0]);
#endif
        const bool ok = o == "SyntaxError: x\nnext\nbare\rcr\r" && e == "e1\ne2\r";
        if (!ok) ++failures;
        auto show = [](const std::string& s) { std::string r; for (char c : s) r += c == '\r' ? "\\r" : c == '\n' ? "\\n" : std::string(1, c); return r; };
        std::cout << (ok ? "  ok   " : "  FAIL ") << "out <" << show(o) << "> err <" << show(e) << ">\n";
    }
    std::cout << "== A program's own environment variables\n";
    {
        // One added, one in place of CoderBox's (PATH stays: the shell is found)
        SetEnvVar("CODERBOX_TEST_REPLACED", "before");
        std::string seen;
        const ProcessEnvironment extra = {{"CODERBOX_TEST_ADDED", "1 2"}, {"CODERBOX_TEST_REPLACED", "after"}};
#ifdef _WIN32
        const int code = ExecuteProcess("cmd", {"/d", "/c", "echo %CODERBOX_TEST_ADDED%/%CODERBOX_TEST_REPLACED%"}, "",
                                        [&](const std::string& l) { seen += l; }, nullptr, nullptr, extra);
#else
        const int code = ExecuteProcess("sh", {"-c", "echo \"$CODERBOX_TEST_ADDED/$CODERBOX_TEST_REPLACED\""}, "",
                                        [&](const std::string& l) { seen += l; }, nullptr, nullptr, extra);
#endif
        while (!seen.empty() && (seen.back() == ' ' || seen.back() == '\r')) seen.pop_back();
        const bool ok = code == 0 && seen == "1 2/after" && GetEnvVar("CODERBOX_TEST_REPLACED") == "before" &&
                        GetEnvVar("CODERBOX_TEST_ADDED").empty();
        if (!ok) ++failures;
        std::cout << (ok ? "  ok   " : "  FAIL ") << "the program saw <" << seen << "> (exit " << code << "), CoderBox kept <"
                  << GetEnvVar("CODERBOX_TEST_REPLACED") << ">\n";
    }
    auto report = [](bool ok, const std::string& what) {
        if (!ok) ++failures;
        std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n";
    };
    std::cout << "== A program that is not there, and one that exits 127\n";
    {
        const ProgramRun missing = RunProgram({"coderbox-no-such-program"});
        report(!missing.started && missing.exitCode == -1 &&
                   ExecuteProcess("coderbox-no-such-program", {}, "", nullptr) == -1,
               "not started: exit code " + std::to_string(missing.exitCode));
        RunOptions inMissingFolder;
        inMissingFolder.workDir = "coderbox-no-such-folder";
#ifdef _WIN32
        const ProgramRun noFolder = RunProgram({"cmd", "/d", "/c", "echo x"}, inMissingFolder);
        const ProgramRun exits127 = RunProgram({"cmd", "/d", "/c", "exit 127"});
#else
        const ProgramRun noFolder = RunProgram({"sh", "-c", "echo x"}, inMissingFolder);
        const ProgramRun exits127 = RunProgram({"sh", "-c", "exit 127"});
#endif
        report(!noFolder.started && noFolder.exitCode == -1, "in a folder that is not there: not started");
        report(exits127.started && exits127.exitCode == 127, "a program's own 127: started, exit code " + std::to_string(exits127.exitCode));
    }
    std::cout << "== Lines whole however the pipe splits them, the last one without a newline\n";
    {
#ifdef _WIN32
        // <nul set /p writes without a line end (and sets error level 1 on
        // Windows, with nothing to read: the exit 0 after it)
        const ProgramRun run = RunProgram({"cmd", "/d", "/c", "echo first& echo oops>&2& <nul set /p =last>&2& exit 0"});
        const std::string expectedOutput = "first\n";
#else
        const ProgramRun run = RunProgram({"sh", "-c", "printf 'fi'; sleep 0.2; printf 'rst\\r\\n'; echo oops >&2; printf 'la' >&2; sleep 0.2; printf 'st' >&2"});
        const std::string expectedOutput = "first\n";
#endif
        report(run.started && run.exitCode == 0 && run.output == expectedOutput && run.error == "oops\nlast\n",
               "output <" + run.output + "> error <" + run.error + "> exit code " + std::to_string(run.exitCode));
    }
    std::cout << "== A line in the console's code page (cl, MSBuild, Free Pascal)\n";
    {
#ifdef _WIN32
        // cmd writes what it echoes into a pipe in the console's code page,
        // the OEM one: "\xC3\xA9" (é) is 0x82 in 437, which the ANSI code page
        // (1252) reads as a low quotation mark
        const ProgramRun run = RunProgram({"cmd", "/d", "/c", "echo", "dir", "\xC3\xA9"});
#else
        const ProgramRun run = RunProgram({"sh", "-c", "echo 'dir \xC3\xA9'"});
#endif
        report(run.started && run.exitCode == 0 && run.output == "dir \xC3\xA9\n", "read <" + run.output + ">");
    }
    std::cout << "== A time limit\n";
    {
        RunOptions limited;
        limited.timeLimit = std::chrono::milliseconds(300);
        const auto start = std::chrono::steady_clock::now();
#ifdef _WIN32
        const ProgramRun run = RunProgram({"ping", "-n", "30", "127.0.0.1"}, limited);
#else
        const ProgramRun run = RunProgram({"sleep", "30"}, limited);
#endif
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        report(run.started && run.timedOut && run.exitCode != 0 && seconds < 5,
               "stopped after " + std::to_string(seconds) + " s, exit code " + std::to_string(run.exitCode));
        RunOptions quick;
        quick.timeLimit = std::chrono::seconds(20);
#ifdef _WIN32
        const ProgramRun fast = RunProgram({"cmd", "/d", "/c", "echo done"}, quick);
#else
        const ProgramRun fast = RunProgram({"sh", "-c", "echo done"}, quick);
#endif
        report(fast.started && !fast.timedOut && fast.exitCode == 0 && fast.output == "done\n", "one that ends in time: <" + fast.output + ">");
    }
    std::cout << "== A plugin's Cancel ends its build, and nothing else\n";
    {
        PluginRuns runs;
        report(runs.Stopper() == nullptr, "no build: no stopper");
        runs.Cancel();   // nothing to end; the next build is not stopped by it
        bool otherThreadHasNone = false;
        ProgramRun cancelled;
        double seconds = 0;
        {
            PluginRuns::Scope build(runs);
            std::thread other([&] { otherThreadHasNone = runs.Stopper() == nullptr; });
            other.join();
            std::thread canceller([&runs] {
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                runs.Cancel();
            });
            RunOptions options;
            options.stopper = runs.Stopper();
            const auto start = std::chrono::steady_clock::now();
#ifdef _WIN32
            cancelled = RunProgram({"ping", "-n", "30", "127.0.0.1"}, options);
#else
            cancelled = RunProgram({"sleep", "30"}, options);
#endif
            seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            canceller.join();
            // A program the cancelled build would start next ends at once
#ifdef _WIN32
            const ProgramRun next = RunProgram({"ping", "-n", "30", "127.0.0.1"}, options);
#else
            const ProgramRun next = RunProgram({"sleep", "30"}, options);
#endif
            report(next.exitCode != 0, "the cancelled build's next program: exit code " + std::to_string(next.exitCode));
        }
        report(otherThreadHasNone, "another thread (a version asked meanwhile) is not part of the build");
        report(cancelled.started && cancelled.exitCode != 0 && seconds < 5,
               "cancelled after " + std::to_string(seconds) + " s, exit code " + std::to_string(cancelled.exitCode));
        report(runs.Stopper() == nullptr, "the build over: no stopper");
        PluginRuns::Scope nextBuild(runs);
        report(runs.Stopper() && !runs.Stopper()->StopRequested(), "the next build starts unstopped");
    }
    std::cout << "== A folder and an argument with a non-ASCII name\n";
    {
        // UTF-8 in, as everywhere in CoderBox. CreateProcessA read it in the
        // ANSI code page: "dir \xC3\xA9" was "dir Ã©" to the program
        const std::string folder = PathToUtf8(std::filesystem::temp_directory_path() / "CoderBox process test") + "/dir \xC3\xA9";
        const std::string file = "hello \xC3\xA9.txt";
        std::error_code error;
        std::filesystem::remove_all(PathFromUtf8(folder), error);
        std::filesystem::create_directories(PathFromUtf8(folder), error);
        { std::ofstream(PathFromUtf8(folder + "/" + file), std::ios::binary) << "inside\n"; }
        RunOptions there;
        there.workDir = folder;
#ifdef _WIN32
        const ProgramRun run = RunProgram({"cmd", "/d", "/c", "type", file}, there);
#else
        const ProgramRun run = RunProgram({"cat", file}, there);
#endif
        report(run.started && run.exitCode == 0 && run.output == "inside\n",
               "read <" + file + "> in <" + folder + ">: <" + run.output + run.error + "> exit code " +
                   std::to_string(run.exitCode) + (std::filesystem::exists(PathFromUtf8(folder + "/" + file), error) ? "" : " (no file)"));
        std::filesystem::remove_all(PathFromUtf8(folder).parent_path(), error);
    }
#ifdef _WIN32
    std::cout << "== A line's code page: the one its program was given the letters in\n";
    {
        // `type` prints a file's bytes as they are: a file named with "é"
        // holding a path in the OEM code page (cl, MSBuild, Free Pascal) and
        // one holding it in the ANSI one (gcc, lua). The OEM file's second
        // line has no letter of the command line: the program's code page,
        // as the first line showed it, stays.
        if ((GetOEMCP() == 437 || GetOEMCP() == 850) && GetACP() == 1252) {
            const std::filesystem::path folder = std::filesystem::temp_directory_path() / "CoderBox code page test";
            std::error_code error;
            std::filesystem::create_directories(folder, error);
            const std::string oemFile = "oem \xC3\xA9.txt";
            const std::string ansiFile = "ansi \xC3\xA9.txt";
            { std::ofstream(folder / PathFromUtf8(oemFile), std::ios::binary) << "C:\\src dir \x82\\bad.cpp(3)\r\nk\x81" "che\r\n"; }
            { std::ofstream(folder / PathFromUtf8(ansiFile), std::ios::binary) << "C:\\src dir \xE9\\bad.c:3\r\n"; }
            RunOptions there;
            there.workDir = PathToUtf8(folder);
            const ProgramRun oem = RunProgram({"cmd", "/d", "/c", "type", oemFile}, there);
            report(oem.output == "C:\\src dir \xC3\xA9\\bad.cpp(3)\nk\xC3\xBC" "che\n", "OEM: <" + oem.output + ">");
            const ProgramRun ansi = RunProgram({"cmd", "/d", "/c", "type", ansiFile}, there);
            report(ansi.output == "C:\\src dir \xC3\xA9\\bad.c:3\n", "ANSI: <" + ansi.output + ">");
            std::filesystem::remove_all(folder, error);
        } else {
            std::cout << "  skipped: code pages " << GetACP() << " / " << GetOEMCP() << ", not 1252 / 437 or 850\n";
        }
    }
#endif
    std::cout << (failures ? "FAILURES: " + std::to_string(failures) : std::string("all passed")) << "\n";
    return failures ? 1 : 0;
}
