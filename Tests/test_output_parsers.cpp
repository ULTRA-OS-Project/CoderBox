// Tests/test_output_parsers.cpp
// CoderBox's compiler-output parsers against the lines real toolchains print:
// Windows paths with a drive, MSVC / clang-cl, MSBuild (which lists each error
// again at the end), dotnet, javac, gfortran, fpc, Go, Lua, Python, and the
// CR LF that ends a Windows program's lines. Needs no compiler to run:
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
    std::cout << (failures ? "FAILURES: " + std::to_string(failures) : std::string("all passed")) << "\n";
    return failures ? 1 : 0;
}
