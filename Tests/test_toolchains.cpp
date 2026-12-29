// Tests/test_toolchains.cpp
// CoderBox against the compilers on this computer, run for real: each builds
// a program, which is run, and a file with an error in it, whose error must
// arrive where the build manager reads it - one error, in that file, on that
// line - from a folder with a space and an "é" in its name. A plugin's build is read as
// UCBuildManager reads it (GCC and FreePascal output by its parser, the other
// plugins' own messages); a CMake build (make, MSBuild, which lists each
// error twice) and Visual C++ (cl) line by line with the parser CMake builds
// get.
//
// A compiler that is not installed is skipped - unless it is named in
// CODERBOX_REQUIRE_TOOLCHAINS (comma-separated case names, "all" for every
// one): CI names those its runner has, so a runner without them fails
// rather than passes with less tested.
//   cmake -DCODERBOX_BUILD_TESTS=ON .. && cmake --build . --target CoderBoxToolchainTests
//   CODERBOX_REQUIRE_TOOLCHAINS=gcc,python ./bin/CoderBoxToolchainTests [case ...]
// Version: 1.0.0
// Last Modified: 2026-12-28
// Author: UltraCanvas Framework / CoderBox
#include "Build/UCBuildManager.h"
#include "Build/UCBuildOutput.h"
#ifdef CODERBOX_PLUGIN_GCC_ENABLED
#include "Build/Plugins/UCGCCPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_PYTHON_ENABLED
#include "Build/Plugins/UCPythonPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_JAVA_ENABLED
#include "Build/Plugins/UCJavaPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_GO_ENABLED
#include "Build/Plugins/UCGoPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_RUST_ENABLED
#include "Build/Plugins/UCRustPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_CSHARP_ENABLED
#include "Build/Plugins/UCCSharpPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_FORTRAN_ENABLED
#include "Build/Plugins/UCFortranPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
#include "Build/Plugins/UCLuaPlugin.h"
#endif
#ifdef CODERBOX_PLUGIN_FREEPASCAL_ENABLED
#include "Build/Plugins/UCFreePascalPlugin.h"
#endif
#include <algorithm>
#include <chrono>
#include <deque>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace UltraCanvas::CoderBox;
namespace fs = std::filesystem;

namespace {

fs::path PathOf(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string U8(const fs::path& p) { const auto u = p.u8string(); return std::string(u.begin(), u.end()); }

void Write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// What one case found wrong (empty: passed)
struct Case {
    std::string name;
    std::vector<std::string> problems;
    void Fail(const std::string& what) { problems.push_back(what); }
};

// Errors, warnings and the messages, as the Errors and Warnings tabs get them
struct Reading {
    int errors = 0;
    int warnings = 0;
    std::vector<CompilerMessage> messages;
};

Reading ReadLines(CompilerType parserFor, const std::string& text) {
    UCBuildOutput output;
    output.SetParser(UCBuildOutput::GetParserForCompiler(parserFor));
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        output.ProcessLine(line);
    }
    Reading reading;
    reading.errors = output.GetErrorCount();
    reading.warnings = output.GetWarningCount();
    reading.messages = output.GetMessages();
    return reading;
}

// UCBuildManager::ExecuteBuild's reading of a plugin's build
Reading ReadLikeBuildManager(CompilerType type, const BuildResult& result) {
    const bool ownParser = type == CompilerType::GCC || type == CompilerType::GPlusPlus ||
                           type == CompilerType::Clang || type == CompilerType::FreePascal;
    if (!ownParser && !result.messages.empty()) {
        Reading reading;
        reading.errors = result.errorCount;
        reading.warnings = result.warningCount;
        reading.messages = result.messages;
        return reading;
    }
    return ReadLines(type, result.rawOutput);
}

bool IsError(const CompilerMessage& m) {
    return m.type == CompilerMessageType::Error || m.type == CompilerMessageType::FatalError;
}

// @p errors errors, the first in @p file on @p line: the name as it is, and
// the file itself when the compiler gave a whole path
void ExpectErrors(Case& c, const Reading& reading, int errors, const fs::path& file, int line,
                  const std::string& output) {
    std::vector<CompilerMessage> found;
    for (const auto& m : reading.messages) {
        if (IsError(m)) found.push_back(m);
    }
    if (reading.errors != errors) {
        c.Fail(std::to_string(reading.errors) + " errors counted, not " + std::to_string(errors));
    }
    if (found.empty()) {
        c.Fail("no error message");
    } else {
        const CompilerMessage& first = found.front();
        const fs::path named = PathOf(first.filePath);
        if (named.filename() != file.filename()) {
            c.Fail("the error names <" + first.filePath + ">, not " + U8(file.filename()));
        } else if (named.is_absolute()) {
            std::error_code ec;
            if (!fs::equivalent(named, file, ec)) c.Fail("the error's path <" + first.filePath + "> is not the file's");
        }
        if (first.line != line) {
            c.Fail("the error is on line " + std::to_string(first.line) + ", not " + std::to_string(line));
        }
        std::cout << "    error read: " << first.Format() << "\n";
    }
    if (!c.problems.empty()) {
        std::cout << "    --- the compiler's output:\n";
        std::istringstream lines(output);
        std::string l;
        while (std::getline(lines, l)) std::cout << "    | " << l << "\n";
    }
}

// Runs @p command; what it printed (both outputs) and its exit code
int Run(const std::vector<std::string>& command, const fs::path& workDir, std::string& printed,
        const ProcessEnvironment& environment = {}) {
    if (command.empty()) return -1;
    return ExecuteProcess(command[0], std::vector<std::string>(command.begin() + 1, command.end()), U8(workDir),
                          [&printed](const std::string& l) { printed += l + "\n"; }, nullptr, nullptr, environment);
}

// A plugin's language: a program that prints @p greeting, and a file with
// @p errors errors, the first on @p errorLine
struct PluginCase {
    std::string name;
    std::function<std::shared_ptr<IUCCompilerPlugin>()> make;
    std::string goodName, goodText, greeting;
    std::string badName, badText;
    int errors = 1;
    int errorLine = 1;
};

void RunPluginCase(Case& c, const PluginCase& pc, IUCCompilerPlugin& plugin, const fs::path& root) {
    std::cout << "    " << plugin.GetCompilerName() << " (" << plugin.GetCompilerPath() << ")\n";
    const fs::path dir = root / pc.name;
    const fs::path good = dir / PathOf(pc.goodName);
    const fs::path bad = dir / PathOf(pc.badName);
    Write(good, pc.goodText);
    Write(bad, pc.badText);
    const CompilerType type = plugin.GetCompilerType();

    BuildConfiguration config;
    config.outputDirectory = U8(dir / "out");
    config.outputName = U8(good.stem());
    fs::create_directories(dir / "out");   // the build manager makes it before a build
    BuildResult built = plugin.CompileSync({U8(good)}, config);
    if (!built.success) {
        c.Fail("the program did not build (exit " + std::to_string(built.exitCode) + ")");
        std::cout << "    --- output:\n" << built.rawOutput << "\n";
    } else {
        const auto command = plugin.GetRunCommand({U8(good)}, config, built);
        std::string printed;
        const int code = Run(command, dir, printed, plugin.GetRunEnvironment());
        if (code != 0 || printed.find(pc.greeting) == std::string::npos) {
            std::string line;
            for (const auto& a : command) line += a + " ";
            c.Fail("running it (" + line + ") printed <" + printed + "> (exit " + std::to_string(code) + ")");
        } else {
            std::cout << "    ran: " << pc.greeting << "\n";
        }
    }

    BuildConfiguration badConfig = config;
    badConfig.outputName = U8(bad.stem());
    BuildResult failed = plugin.CompileSync({U8(bad)}, badConfig);
    if (failed.success) c.Fail("the file with an error built");
    ExpectErrors(c, ReadLikeBuildManager(type, failed), pc.errors, bad, pc.errorLine, failed.rawOutput);
}

const char* kGoodCpp = "#include <cstdio>\nint main() {\n    std::puts(\"hello from c++\");\n    return 0;\n}\n";
// The error on line 3
const char* kBadCpp = "int main() {\n    int unused;\n    return x;\n}\n";
// A warning and no error: an unused variable on line 2 (cl's C4101 - which
// it leaves out of a function that has an error)
const char* kWarnCpp = "int main() {\n    int unused;\n    return 0;\n}\n";

} // namespace

int main(int argc, char** argv) {
    // The toolchains that must be there, and the cases to run (all without names)
    std::set<std::string> required;
    if (const char* list = std::getenv("CODERBOX_REQUIRE_TOOLCHAINS")) {
        std::stringstream names(list);
        std::string name;
        while (std::getline(names, name, ',')) {
            name.erase(0, name.find_first_not_of(' '));
            name.erase(name.find_last_not_of(' ') + 1);
            if (!name.empty()) required.insert(name);
        }
    }
    std::set<std::string> only(argv + 1, argv + argc);
    auto wanted = [&only](const std::string& name) { return only.empty() || only.count(name) > 0; };
    auto mustHave = [&required](const std::string& name) { return required.count("all") > 0 || required.count(name) > 0; };

    std::error_code ec;
    // A space and a non-ASCII letter: each program gets the folder as UTF-8
    // turned into UTF-16 (CreateProcessW), and each error has to name it as
    // CoderBox reads it back - from a compiler that prints it in the ANSI
    // code page (MinGW's gcc, javac 8) too. "é" is in every Western code page,
    // so a compiler that only takes ANSI names (gcc) still finds the file.
    const fs::path root = fs::temp_directory_path() / "CoderBox toolchain tests" / fs::path(u8"src dir \u00e9");
    fs::remove_all(root.parent_path(), ec);
    fs::create_directories(root);
    std::cout << "Sources in " << U8(root) << "\n";

    std::deque<Case> results;   // start() hands out a pointer to the last: a deque keeps it
    std::vector<std::string> skipped;
    std::set<std::string> known;
    auto start = [&](const std::string& name) -> Case* {
        known.insert(name);
        if (!wanted(name)) return nullptr;
        std::cout << "== " << name << "\n";
        results.push_back({name, {}});
        return &results.back();
    };
    auto skip = [&](const std::string& name, const std::string& why) {
        results.pop_back();
        if (mustHave(name)) {
            results.push_back({name, {"required, but " + why}});
            std::cout << "    FAIL: required, but " + why + "\n";
        } else {
            skipped.push_back(name);
            std::cout << "    skipped: " << why << "\n";
        }
    };

    // ---- The plugins' languages ----
    std::vector<PluginCase> plugins;
#ifdef CODERBOX_PLUGIN_GCC_ENABLED
    plugins.push_back({"gcc", [] { return std::make_shared<UCGCCPlugin>(true); },
                       "hello.cpp", kGoodCpp, "hello from c++", "bad.cpp", kBadCpp, 1, 3});
#endif
#ifdef CODERBOX_PLUGIN_PYTHON_ENABLED
    plugins.push_back({"python", [] { return std::make_shared<UCPythonPlugin>(); },
                       "hello.py", "print(\"hello from python\")\n", "hello from python",
                       "bad.py", "def f(:\n    pass\n", 1, 1});
#endif
#ifdef CODERBOX_PLUGIN_JAVA_ENABLED
    plugins.push_back({"java", [] { return std::make_shared<UCJavaPlugin>(); },
                       "Hello.java", "public class Hello {\n    public static void main(String[] a) {\n        System.out.println(\"hello from java\");\n    }\n}\n",
                       "hello from java",
                       "Bad.java", "public class Bad {\n    public static void main(String[] a) {\n        int x = \"s\";\n    }\n}\n", 1, 3});
#endif
#ifdef CODERBOX_PLUGIN_GO_ENABLED
    plugins.push_back({"go", [] { return std::make_shared<UCGoPlugin>(); },
                       "hello.go", "package main\n\nimport \"fmt\"\n\nfunc main() {\n\tfmt.Println(\"hello from go\")\n}\n", "hello from go",
                       "bad.go", "package main\n\nfunc main() {\n\tx := 1\n}\n", 1, 4});
#endif
#ifdef CODERBOX_PLUGIN_RUST_ENABLED
    plugins.push_back({"rust", [] { return std::make_shared<UCRustPlugin>(); },
                       "hello.rs", "fn main() {\n    println!(\"hello from rust\");\n}\n", "hello from rust",
                       "bad.rs", "fn main() {\n    let x: i32 = \"s\";\n}\n", 1, 2});
#endif
#ifdef CODERBOX_PLUGIN_CSHARP_ENABLED
    plugins.push_back({"csharp", [] { return std::make_shared<UCCSharpPlugin>(); },
                       "Hello.cs", "class Hello {\n    static void Main() {\n        System.Console.WriteLine(\"hello from csharp\");\n    }\n}\n",
                       "hello from csharp",
                       "Bad.cs", "class Bad {\n    static void Main() {\n        int x = \"s\";\n    }\n}\n", 1, 3});
#endif
#ifdef CODERBOX_PLUGIN_FORTRAN_ENABLED
    plugins.push_back({"fortran", [] { return std::make_shared<UCFortranPlugin>(); },
                       "hello.f90", "program hello\n  print *, \"hello from fortran\"\nend program hello\n", "hello from fortran",
                       "bad.f90", "program bad\n  integer :: x\n  x = \"s\"\nend program bad\n", 1, 3});
#endif
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
    plugins.push_back({"lua", [] { return std::make_shared<UCLuaPlugin>(); },
                       "hello.lua", "print(\"hello from lua\")\n", "hello from lua",
                       "bad.lua", "local x = 1\nlocal y = = 2\nprint(x)\n", 1, 2});
#endif
#ifdef CODERBOX_PLUGIN_FREEPASCAL_ENABLED
    plugins.push_back({"freepascal", [] { return std::make_shared<UCFreePascalPlugin>(); },
                       "hello.pas", "program Hello;\nbegin\n  writeln('hello from pascal')\nend.\n", "hello from pascal",
                       "bad.pas", "program Bad;\nbegin\n  x := 1;\n  writeln(y)\nend.\n", 2, 3});
#endif
    for (const auto& pc : plugins) {
        Case* c = start(pc.name);
        if (!c) continue;
        auto plugin = pc.make();
        if (!plugin->IsAvailable()) {
            skip(pc.name, "no " + pc.name + " compiler was found");
            continue;
        }
        const auto t0 = std::chrono::steady_clock::now();
        RunPluginCase(*c, pc, *plugin, root);
        std::cout << "    (" << std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() << " s)\n";
    }

    // ---- Visual C++ on its own: cl's lines, file(line): error C2065 ----
    if (Case* c = start("msvc")) {
        const std::string cl = FindCommand("cl");
        if (cl.empty()) {
            skip("msvc", "cl is not on the PATH (a Visual Studio developer prompt puts it there)");
        } else {
            const fs::path dir = root / "msvc";
            Write(dir / "hello.cpp", kGoodCpp);
            Write(dir / "bad.cpp", kBadCpp);
            std::string printed;
            int code = Run({"cl", "/nologo", "/EHsc", "/Fe" + U8(dir / "hello.exe"), U8(dir / "hello.cpp")}, dir, printed);
            if (code != 0) {
                c->Fail("the program did not build: " + printed);
            } else {
                std::string ran;
                code = Run({U8(dir / "hello.exe")}, dir, ran);
                if (code != 0 || ran.find("hello from c++") == std::string::npos) c->Fail("running it printed <" + ran + ">");
                else std::cout << "    ran: hello from c++\n";
            }
            printed.clear();
            code = Run({"cl", "/nologo", "/c", "/W4", "/EHsc", U8(dir / "bad.cpp")}, dir, printed);
            if (code == 0) c->Fail("the file with an error built");
            ExpectErrors(*c, ReadLines(CompilerType::GPlusPlus, printed), 1, dir / "bad.cpp", 3, printed);

            // A warning is read as one, and not as an error
            Write(dir / "warn.cpp", kWarnCpp);
            printed.clear();
            code = Run({"cl", "/nologo", "/c", "/W4", "/EHsc", "/Fo" + U8(dir / "warn.obj"), U8(dir / "warn.cpp")}, dir, printed);
            const Reading warned = ReadLines(CompilerType::GPlusPlus, printed);
            const CompilerMessage* warning = nullptr;
            for (const auto& m : warned.messages) {
                if (m.type == CompilerMessageType::Warning && !warning) warning = &m;
            }
            if (code != 0 || warned.errors != 0 || warned.warnings != 1 || !warning || warning->line != 2) {
                c->Fail("the unused variable (C4101): exit " + std::to_string(code) + ", " + std::to_string(warned.errors) +
                        " errors and " + std::to_string(warned.warnings) + " warnings read, not 0 and 1 on line 2; cl printed:\n" + printed);
            } else {
                std::cout << "    warning read: " << warning->Format() << "\n";
            }
        }
    }

    // ---- A CMake build: make's or MSBuild's lines around the compiler's ----
    if (Case* c = start("cmake")) {
        if (!CommandExists("cmake")) {
            skip("cmake", "cmake is not on the PATH");
        } else {
            const fs::path dir = root / "cmake project";
            Write(dir / "CMakeLists.txt", "cmake_minimum_required(VERSION 3.16)\nproject(Probe CXX)\nadd_executable(bad bad.cpp)\n");
            Write(dir / "bad.cpp", kBadCpp);
            std::string configured;
            int code = Run({"cmake", "-S", U8(dir), "-B", U8(dir / "build")}, dir, configured);
            if (code != 0) {
                c->Fail("cmake did not configure: " + configured);
            } else {
                std::string printed;
                code = Run({"cmake", "--build", U8(dir / "build")}, dir, printed);
                if (code == 0) c->Fail("the file with an error built");
                const bool msbuild = printed.find("Build FAILED") != std::string::npos ||
                                     printed.find(".vcxproj") != std::string::npos;
                std::cout << "    built with " << (msbuild ? "MSBuild" : "the generator's tool") << "\n";
                ExpectErrors(*c, ReadLines(CompilerType::GPlusPlus, printed), 1, dir / "bad.cpp", 3, printed);
            }
        }
    }

    // A required name no case has: a typo in CI would test nothing
    for (const auto& name : required) {
        if (name != "all" && !known.count(name)) results.push_back({name, {"required, but there is no such case"}});
    }

    int failed = 0;
    std::cout << "\n";
    for (const auto& r : results) {
        std::cout << (r.problems.empty() ? "  ok    " : "  FAIL  ") << r.name << "\n";
        for (const auto& p : r.problems) std::cout << "          " << p << "\n";
        if (!r.problems.empty()) ++failed;
    }
    for (const auto& s : skipped) std::cout << "  skip  " << s << "\n";
    std::cout << (results.size() - failed) << " passed, " << failed << " failed, " << skipped.size() << " skipped\n";
    fs::remove_all(root.parent_path(), ec);
    return failed ? 1 : 0;
}
