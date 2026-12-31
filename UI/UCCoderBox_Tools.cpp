// UI/UCCoderBox_Tools.cpp
// CoderBox - the Test menu (the project's program as Google Test or Catch2
// tests, its results in the Tests tab) and Tools > Lua Console (a Lua session
// in its own tab, with a line to type in).
// Version: 1.0.0
// Last Modified: 2026-12-30
// Author: UltraCanvas Framework / CoderBox

#include "UCCoderBox_Core.h"
#include "../Build/UCPathUtf8.h"
#include "../CoderBox.h"
#include "../Project/UCCoderBoxProject.h"
#ifdef CODERBOX_DEBUGGER_ENABLED
#include "../Debug/Core/UCDebugManager.h"
#include "../Debug/Testing/UCTestDebugger.h"
#include "../Debug/Testing/UCGoogleTestAdapter.h"
#include "../Debug/Testing/UCCatch2Adapter.h"
#endif
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
#include "../Build/Plugins/UCLuaPlugin.h"
#endif

#include <filesystem>
#include <sstream>

namespace UltraCanvas {
namespace CoderBox {

namespace fs = std::filesystem;

void UCCoderBoxApplication::CreateToolTabs() {
    if (!outputConsole) return;
    // Tests: a run's results, one line a test; under a failure, its place
    // ("file.cpp:12:", which a click opens) and its message
    testsOutput = MakeOutputArea();
    testsTabIndex = outputConsole->GetTabCount();
    outputConsole->AddTab("Tests", testsOutput);

    // Lua: what the session says, above the line to type in
    luaConsole = std::make_shared<UltraCanvasContainer>("lua_console");
    luaConsole->layout.SetFlexColumn().SetFlexGap(4).SetFlexAlignItems(CSSLayout::AlignItems::Stretch);
    luaOutput = MakeOutputArea();
    luaOutput->layoutItem.SetFlexGrow(1).SetFlexShrink(1).SetAlignSelf(CSSLayout::AlignSelf::Stretch);
    luaConsole->AddChild(luaOutput);
    luaInput = std::make_shared<UltraCanvasTextInput>("lua_input", 0, 0, 400, 28);
    luaInput->SetPlaceholder("Lua: type a line, Enter runs it");
    luaInput->layoutItem.SetFlexGrow(0).SetFlexShrink(0).SetAlignSelf(CSSLayout::AlignSelf::Stretch);
    luaInput->onEnterPressed = [this](const std::string& line) {
        SendLuaLine(line);
        return true;
    };
    luaConsole->AddChild(luaInput);
    luaTabIndex = outputConsole->GetTabCount();
    outputConsole->AddTab("Lua", luaConsole);
}

// ===== TESTS =====

bool UCCoderBoxApplication::TestsRunning() const {
#ifdef CODERBOX_DEBUGGER_ENABLED
    return testDebugger_ && testDebugger_->IsRunning();
#else
    return false;
#endif
}

bool UCCoderBoxApplication::TestsFailedLastRun() const {
#ifdef CODERBOX_DEBUGGER_ENABLED
    if (!testDebugger_) return false;
    const TestRunResult last = testDebugger_->GetLastResult();
    return last.failedTests + last.errorTests > 0;
#else
    return false;
#endif
}

void UCCoderBoxApplication::RunProjectTests(CoderBoxCommand how) {
#ifdef CODERBOX_DEBUGGER_ENABLED
    auto& cb = GetCoderBox();
    auto project = cb.GetActiveProject();
    if (!project) {
        SetStatus("No active project to test");
        return;
    }
    if (TestsRunning()) return;
    // The program the last build made, else the project's (the toolbar's target)
    std::string exe = cb.GetLastBuildResult().outputFile;
    if (exe.empty()) exe = project->ResolveExecutablePath();
    std::error_code ec;
    if (exe.empty() || !fs::is_regular_file(PathFromUtf8(exe), ec)) {
        SetStatus(exe.empty() ? "No program to test: build the project first"
                              : "No program to test at " + exe + ": build it first");
        return;
    }

    if (!testDebugger_) {
        testDebugger_ = std::make_shared<UCTestDebugger>();
        testDebugger_->RegisterAdapter(std::make_shared<UCGoogleTestAdapter>());
        testDebugger_->RegisterAdapter(std::make_shared<UCCatch2Adapter>());
        // After the app's own handlers, which it keeps calling
        testDebugger_->SetDebugManager(&GetDebugManager());
        // From the run's thread: shown on the UI thread
        testDebugger_->onTestFinished = [this](const TestCase& test) {
            std::ostringstream line;
            const char* state = test.state == TestState::Passed    ? "PASSED "
                              : test.state == TestState::Failed    ? "FAILED "
                              : test.state == TestState::Skipped   ? "SKIPPED"
                              : test.state == TestState::Disabled  ? "SKIPPED"
                              : test.state == TestState::Timeout   ? "TIMEOUT"
                              : test.state == TestState::Error     ? "ERROR  "
                                                                   : "-      ";
            line << state << "  " << (test.fullName.empty() ? test.name : test.fullName);
            if (test.duration.count() > 0) line << "  (" << test.duration.count() << " ms)";
            line << "\n";
            if (test.state == TestState::Failed || test.state == TestState::Error ||
                test.state == TestState::Timeout) {
                // Where, then what: "file:line:", which a click opens
                if (!test.sourceFile.empty() && test.sourceLine > 0) {
                    line << test.sourceFile << ":" << test.sourceLine << ": failed here\n";
                }
                if (!test.errorMessage.empty()) {
                    line << test.errorMessage;
                    if (test.errorMessage.back() != '\n') line << "\n";
                }
            }
            const std::string text = line.str();
            PostToUIThread([this, text] {
                if (testsOutput) testsOutput->AppendText(text);
            });
        };
        testDebugger_->onError = [this](const std::string& message) {
            PostToUIThread([this, message] {
                if (testsOutput) testsOutput->AppendText("Error: " + message + "\n");
                SetStatus("Tests: " + message);
            });
        };
        testDebugger_->onRunFinished = [this](const TestRunResult& result) {
            std::ostringstream summary;
            summary << "\n" << result.passedTests << " passed, " << result.failedTests << " failed";
            if (result.skippedTests > 0) summary << ", " << result.skippedTests << " skipped";
            if (result.errorTests > 0) summary << ", " << result.errorTests << " with errors";
            summary << " - " << result.totalTests << " tests, " << result.totalDuration.count() << " ms\n";
            const std::string text = summary.str();
            const bool passed = result.failedTests + result.errorTests == 0 && result.totalTests > 0;
            PostToUIThread([this, text, passed] {
                if (testsOutput) testsOutput->AppendText(text);
                SetStatus(passed ? "Tests passed" : "Tests: " + text.substr(1, text.size() - 2));
            });
        };
    }

    TestDebugConfig config;
    config.executablePath = exe;
    config.workingDirectory = PathToUtf8(PathFromUtf8(exe).parent_path());

    if (testsOutput) {
        testsOutput->Clear();
        testsOutput->AppendText((how == CoderBoxCommand::TestDebug ? "Debugging tests: " : "Running tests: ") + exe + "\n\n");
    }
    if (!IsShown(CoderBoxCommand::ViewOutputConsole)) SetShown(CoderBoxCommand::ViewOutputConsole, true);
    if (outputConsole && testsTabIndex >= 0) outputConsole->SetActiveTab(testsTabIndex);

    bool started = false;
    switch (how) {
        case CoderBoxCommand::TestRunFailed: started = testDebugger_->RunFailedTests(config); break;
        case CoderBoxCommand::TestDebug:
            // Under the debugger File > Configuration names; stops at a
            // failure, in the debug view
            config.breakOnFailure = true;
            started = testDebugger_->DebugAllTests(config);
            if (started && outputConsole && debugTabIndex >= 0) outputConsole->SetActiveTab(debugTabIndex);
            break;
        default: started = testDebugger_->RunAllTests(config); break;
    }
    if (!started) {
        if (testsOutput) testsOutput->AppendText("Not started: not a Google Test or Catch2 program, or a run is on\n");
        SetStatus("Tests not started");
        return;
    }
    SetStatus(how == CoderBoxCommand::TestDebug ? "Debugging tests..." : "Running tests...");
#else
    (void)how;
    SetStatus("Tests need the debugger, which this build leaves out");
#endif
}

void UCCoderBoxApplication::StopProjectTests() {
#ifdef CODERBOX_DEBUGGER_ENABLED
    if (!testDebugger_ || !testDebugger_->IsRunning()) return;
    testDebugger_->StopTestRun();
    if (testsOutput) testsOutput->AppendText("\nStopped\n");
    SetStatus("Tests stopped");
#endif
}

// ===== LUA CONSOLE =====

#ifdef CODERBOX_PLUGIN_LUA_ENABLED
namespace {
// The Lua the project's compiler settings name (the plugin the builds use)
std::shared_ptr<UCLuaPlugin> LuaPlugin() {
    return std::dynamic_pointer_cast<UCLuaPlugin>(UCCompilerPluginRegistry::Instance().GetPlugin(CompilerType::Lua));
}
}
#endif

void UCCoderBoxApplication::ShowLuaConsole() {
    if (!IsShown(CoderBoxCommand::ViewOutputConsole)) SetShown(CoderBoxCommand::ViewOutputConsole, true);
    if (outputConsole && luaTabIndex >= 0) outputConsole->SetActiveTab(luaTabIndex);
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
    auto lua = LuaPlugin();
    if (!lua || !lua->IsAvailable()) {
        if (luaOutput) luaOutput->AppendText("Lua was not found: install it, or name it in the project's properties\n");
        SetStatus("Lua not found");
        return;
    }
    if (!lua->IsReplRunning()) {
        // What it says - its answers, its errors - from its reader thread
        const bool started = lua->StartRepl([this](const std::string& text) {
            PostToUIThread([this, text] {
                if (luaOutput) luaOutput->AppendText(text);
            });
        });
        if (luaOutput) {
            luaOutput->AppendText(started ? lua->GetCompilerPath() + "\n" : "Lua did not start\n");
        }
    }
    if (luaInput) luaInput->SetFocus(true);
    SetStatus("Lua console");
#else
    if (luaOutput) luaOutput->AppendText("This build of CoderBox has no Lua plugin\n");
#endif
}

void UCCoderBoxApplication::SendLuaLine(const std::string& line) {
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
    auto lua = LuaPlugin();
    // Ended by itself (os.exit), or not started: started now
    if (!lua || !lua->IsReplRunning()) ShowLuaConsole();
    if (!lua || !lua->IsReplRunning()) return;
    // Not repeated here: lua -i prints its prompt, and the plugin the line
    // (lua itself does, built with readline)
    lua->SendReplInput(line);
    if (luaInput) luaInput->SetText("");
#else
    (void)line;
#endif
}

} // namespace CoderBox
} // namespace UltraCanvas
