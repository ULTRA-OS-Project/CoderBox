// Apps/CoderBox/main.cpp
// CoderBox Application Entry Point
// Version: 2.0.0
// Last Modified: 2025-12-30
// Author: UltraCanvas Framework / CoderBox

#include "CoderBox.h"                // Business logic layer
#include "UI/UCCoderBox_Core.h"      // UI layer
#include "Build/UCPathUtf8.h"
#include "Build/UCProcess.h"
#ifdef CODERBOX_DEBUGGER_ENABLED
#include "Debug/Core/UCDebugManager.h"   // GDB debugger backend
#endif
#include <iostream>
#include <string>
#include <filesystem>

using namespace UltraCanvas;
using namespace UltraCanvas::CoderBox;

/**
 * @brief Print usage information
 */
void PrintUsage(const char* programName) {
    std::cout << "CoderBox - Integrated Development Environment\n";
    std::cout << "Built on UltraCanvas Framework\n\n";
    std::cout << "Usage: " << programName << " [options] [project.ucproj]\n\n";
    std::cout << "Options:\n";
    std::cout << "  --help, -h       Show this help message\n";
    std::cout << "  --version, -v    Show version information\n";
    std::cout << "  --light          Use the light theme for this run\n";
    std::cout << "  --dark           Use the dark theme for this run\n";
    std::cout << "  --highcontrast   Use the high-contrast theme for this run (dark unless --light)\n";
    std::cout << "                   Without these: the View > Theme choice (default: follow the desktop)\n";
    std::cout << "  --width <n>      Set window width (default: 1220)\n";
    std::cout << "  --height <n>     Set window height (default: 720)\n";
    std::cout << std::endl;
}

/**
 * @brief Print version information
 */
void PrintVersion() {
    std::cout << "CoderBox v" << CODERBOX_VERSION << "\n";
    std::cout << "Built on UltraCanvas Framework\n";
    std::cout << "Copyright (c) 2025 UltraCanvas Framework\n";
    std::cout << std::endl;
}

/**
 * @brief Parse command line arguments
 */
CoderBoxConfiguration ParseArguments(int argc, char* argv[], std::string& projectPath) {
    CoderBoxConfiguration config;
    // As UTF-8: a folder named in any script is opened as it is named
    const std::vector<std::string> arguments = UltraCanvas::CoderBox::CommandLineArgumentsUtf8(argc, argv);
    argc = static_cast<int>(arguments.size());
    
    for (int i = 1; i < argc; i++) {
        std::string arg = arguments[i];
        
        if (arg == "--help" || arg == "-h") {
            PrintUsage(argv[0]);
            exit(0);
        }
        else if (arg == "--version" || arg == "-v") {
            PrintVersion();
            exit(0);
        }
        else if (arg == "--light") {
            config.lookOverride = "light";
        }
        else if (arg == "--dark") {
            config.lookOverride = "dark";
        }
        else if (arg == "--highcontrast") {
            config.highContrast = true;
        }
        else if (arg == "--width" && i + 1 < argc) {
            config.windowWidth = std::stoi(arguments[++i]);
        }
        else if (arg == "--height" && i + 1 < argc) {
            config.windowHeight = std::stoi(arguments[++i]);
        }
        else if (arg[0] != '-') {
            // Assume it's a project file
            projectPath = arg;
        }
        else {
            std::cerr << "Unknown option: " << arg << std::endl;
            PrintUsage(argv[0]);
            exit(1);
        }
    }
    
    return config;
}

/**
 * @brief Main entry point
 */
int main(int argc, char* argv[]) {
    std::cout << "========================================\n";
    std::cout << "         CoderBox Starting...\n";
    std::cout << "========================================\n\n";
    
    // Parse command line arguments
    UltraCanvas::SetResourcesDir("CoderBox");
    UltraCanvas::SetDefaultIcon("media/icons/CoderBox.png");

    std::string projectPath;
    CoderBoxConfiguration uiConfig = ParseArguments(argc, argv, projectPath);
    
    // Step 1: Initialize business logic layer
    CoderBoxConfig businessConfig = CoderBoxConfig::Default();
    if (!GetCoderBox().Initialize(businessConfig)) {
        std::cerr << "Failed to initialize CoderBox business logic" << std::endl;
        return -1;
    }
    
    // Step 2: Create and initialize UI layer
    auto app = CreateCoderBox(uiConfig);
    if (!app) {
        std::cerr << "Failed to create CoderBox UI application" << std::endl;
        GetCoderBox().Shutdown();
        return -1;
    }
    
    // Step 3: Connect UI layer to business logic layer.
    // Build callbacks fire on UCBuildManager's worker thread, so each one
    // posts a lambda back to the UI thread (where touching widgets is safe
    // and the main event loop is already awake to repaint).
    auto* ui = app.get();

    // What the build worker is doing, for the status line when it finishes:
    // "Build succeeded", "CMake configure failed", ... Set on the UI thread
    // before each job and read back there.
    static std::string jobName = "Build";

    GetCoderBox().onBuildOutput = [ui](const std::string& line) {
        ui->PostToUIThread([ui, line] {
            ui->WriteBuildOutput(line + "\n");
        });
    };

    GetCoderBox().onCompilerMessage = [ui](const CompilerMessage& msg) {
        ui->PostToUIThread([ui, msg] {
            if (msg.IsError()) {
                ui->WriteError(msg.filePath, msg.line, msg.column, msg.message);
            } else if (msg.IsWarning()) {
                ui->WriteWarning(msg.filePath, msg.line, msg.column, msg.message);
            }
        });
    };

    GetCoderBox().onBuildComplete = [ui](const BuildResult& result) {
        ui->PostToUIThread([ui, result] {
            ui->SetErrorCounts(result.errorCount, result.warningCount);
            ui->SetStatus(jobName + (result.success ? " succeeded" : " failed"));
            jobName = "Build";
        });
    };

    GetCoderBox().onStateChange = [ui](CoderBoxState state) {
        ui->PostToUIThread([ui, state] {
            ui->SetStatus(CoderBoxStateToString(state));
        });
    };

    // Running program's stdout/stderr → Application tab (auto-switched to).
    GetCoderBox().onRunOutput = [ui](const std::string& line) {
        ui->PostToUIThread([ui, line] {
            ui->WriteApplicationOutput(line);
            ui->SetActiveOutputTab(OutputTabType::Application);
        });
    };

    GetCoderBox().onRunComplete = [ui](int exitCode) {
        ui->PostToUIThread([ui, exitCode] {
            ui->WriteApplicationOutput("\n[Exited " + std::to_string(exitCode) + "]\n");
        });
    };

    // Business-layer fatal errors (e.g. no active project to build/run, project
    // load/save failures) → modal alert instead of console-only. Compiler
    // diagnostics stay on the non-alert onCompilerMessage path above — those are
    // per-line build feedback, not fatal. ShowErrorAlert marshals to the UI thread.
    GetCoderBox().onError = [ui](const std::string& s) {
        ui->ShowErrorAlert("Error", s);
    };

#ifdef CODERBOX_DEBUGGER_ENABLED
    // Initialize the GDB debugger backend and marshal all of its callbacks onto
    // the UI thread (the GDB plugin fires them from its own worker thread, so
    // touching widgets directly would be unsafe).
    GetDebugManager().Initialize(DebugManagerConfig::Default());

    auto& dbg = GetDebugManager();
    dbg.onStateChange = [ui](DebugSessionState /*oldS*/, DebugSessionState newS) {
        ui->PostToUIThread([ui, newS] { ui->OnDebugStateChanged(newS); });
    };
    dbg.onTargetStop = [ui](StopReason reason, const SourceLocation& loc) {
        ui->PostToUIThread([ui, reason, loc] { ui->OnDebugStopped(reason, loc); });
    };
    dbg.onTargetContinue = [ui] {
        ui->PostToUIThread([ui] { ui->OnDebugContinued(); });
    };
    dbg.onOutput = [ui](const std::string& s) {
        ui->PostToUIThread([ui, s] { ui->WriteDebugConsole(s); });
    };
    // Inferior (debugged program) stdout → Application tab. Don't steal the
    // active tab on every line (it would fight the Debug tab during a session);
    // the output accumulates in Application for the user to view.
    dbg.onProgramOutput = [ui](const std::string& s) {
        ui->PostToUIThread([ui, s] { ui->WriteApplicationOutput(s); });
    };
    dbg.onError = [ui](const std::string& s) {
        ui->PostToUIThread([ui, s] { ui->WriteDebugConsole("[debug] " + s + "\n"); });
    };
    // Session-fatal failures (launch failed, no debugger) → modal alert. Unlike
    // onError above this fires once per failure, not per stderr line, so harmless
    // noise (e.g. the fontconfig warning) never pops a dialog. ShowErrorAlert
    // marshals onto the UI thread internally.
    dbg.onFatalError = [ui](const std::string& title, const std::string& msg) {
        ui->ShowErrorAlert(title, msg);
    };

    // BuildDebug builds first; this flag makes the build-complete handler launch
    // the debug session on success. Captured by reference into both lambdas below.
    static bool debugRequested = false;
    GetCoderBox().onBuildComplete = [ui](const BuildResult& result) {
        ui->PostToUIThread([ui, result] {
            ui->SetErrorCounts(result.errorCount, result.warningCount);
            ui->SetStatus(jobName + (result.success ? " succeeded" : " failed"));
            jobName = "Build";
            if (debugRequested) {
                debugRequested = false;
                if (result.success) ui->StartDebugSession();
            }
        });
    };
#endif

    // Connect UI commands to business logic
    app->onCommand = [ui](CoderBoxCommand cmd) {
        switch (cmd) {
            case CoderBoxCommand::BuildCMakeConfigure:
                ui->ClearOutput();
                ui->SetActiveOutputTab(OutputTabType::Build);
                if (GetCoderBox().CMakeConfigure()) jobName = "CMake configure";
                break;
            case CoderBoxCommand::BuildCMakeBuild:
                ui->SaveAllFiles();
                ui->ClearOutput();
                ui->SetActiveOutputTab(OutputTabType::Build);
                if (GetCoderBox().CMakeBuildAll()) jobName = "Build of all targets";
                break;
            case CoderBoxCommand::BuildBuild:
                ui->SaveAllFiles();
                ui->ClearOutput();
                GetCoderBox().Build();
                break;
            case CoderBoxCommand::BuildRebuild:
                ui->SaveAllFiles();
                ui->ClearOutput();
                GetCoderBox().Rebuild();
                break;
            case CoderBoxCommand::BuildClean:
                GetCoderBox().Clean();
                break;
            case CoderBoxCommand::BuildRun:
                ui->SaveAllFiles();
                ui->ClearOutput();
                GetCoderBox().BuildAndRun();   // build (if needed) then run
                break;
            case CoderBoxCommand::BuildRunOnly:
                // Run what was built last; build output stays visible.
                GetCoderBox().Run();
                break;
            case CoderBoxCommand::BuildStop:
                GetCoderBox().CancelBuild();
                GetCoderBox().Stop();
#ifdef CODERBOX_DEBUGGER_ENABLED
                if (GetDebugManager().IsDebugging()) GetDebugManager().StopDebugging();
#endif
                break;
            case CoderBoxCommand::BuildDebug:
#ifdef CODERBOX_DEBUGGER_ENABLED
                // The Debug button is a toggle: stop a live session, otherwise
                // build then launch the debugger.
                if (GetDebugManager().IsDebugging()) {
                    GetDebugManager().StopDebugging();
                } else {
                    ui->SaveAllFiles();
                    ui->ClearOutput();
                    debugRequested = true;
                    GetCoderBox().Build();   // StartDebugSession() runs in onBuildComplete on success
                }
#else
                ui->SetStatus("Debugger not available in this build");
#endif
                break;
            default:
                // Other commands handled by UI layer
                break;
        }
    };
    
    // Step 4: Open project if specified — otherwise restore the last session.
    if (!projectPath.empty()) {
        std::cout << "Opening project: " << projectPath << std::endl;
        namespace fs = std::filesystem;
        std::error_code ec;
        if (fs::is_directory(UltraCanvas::CoderBox::PathFromUtf8(projectPath), ec)) {
            // Folder path: hand its CMake project or .ucproj to the business
            // layer, then populate the UI tree. Mirrors the File>Open Folder
            // menu flow.
            app->ImportProjectFolder(projectPath);
            app->OpenProject(projectPath);
        } else {
            // Existing .ucproj-style flow.
            auto project = GetCoderBox().OpenProject(projectPath);
            if (project) {
                app->OpenProject(projectPath);
            }
        }
    } else {
        // No CLI path — try to restore last folder + open tabs.
        app->LoadSession();
    }

    std::cout << "\nCoderBox is ready.\n";
    std::cout << "Press Ctrl+N for new file, Ctrl+O to open file.\n\n";

    // Step 5: Run the application main loop
    int result = app->Run();

    // Step 6: Shutdown — persist session before the UI object goes away.
    app->SaveSession();
#ifdef CODERBOX_DEBUGGER_ENABLED
    GetDebugManager().Shutdown();
#endif
    GetCoderBox().Shutdown();
    
    std::cout << "\nCoderBox terminated with code: " << result << std::endl;
    
    return result;
}
