// Apps/CoderBox/CoderBox.cpp
// CoderBox - Main Application Business Logic Implementation
// Version: 2.0.0
// Last Modified: 2025-12-30
// Author: UltraCanvas Framework / CoderBox

#include "CoderBox.h"
#include "Build/UCPathUtf8.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <chrono>
#include <iomanip>
#include <algorithm>
#include <thread>
#include <filesystem>

// Platform-specific
#ifdef _WIN32
    #include <windows.h>
    #include <shlobj.h>
#else
    #include <unistd.h>
    #include <sys/stat.h>
    #include <pwd.h>
#endif

namespace UltraCanvas {
namespace CoderBox {

// ============================================================================
// CODERBOXCONFIG IMPLEMENTATION
// ============================================================================

CoderBoxConfig CoderBoxConfig::Default() {
    CoderBoxConfig config;
    
    // Set default project path to user's home directory
#ifdef _WIN32
    // The W function, as UTF-8: the A one gave the Documents folder of a user
    // named in another script than the ANSI code page's with '?' in it
    wchar_t path[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_MYDOCUMENTS, NULL, 0, path))) {
        config.defaultProjectPath = PathToUtf8(std::filesystem::path(path)) + "\\CoderBox\\Projects";
    } else {
        config.defaultProjectPath = "C:\\Users\\Public\\CoderBox\\Projects";
    }
#else
    const char* homeDir = getenv("HOME");
    if (!homeDir) {
        struct passwd* pw = getpwuid(getuid());
        homeDir = pw ? pw->pw_dir : "/tmp";
    }
    config.defaultProjectPath = std::string(homeDir) + "/CoderBox/Projects";
#endif
    
    return config;
}

bool CoderBoxConfig::LoadFromFile(const std::string& path) {
    std::ifstream file(PathFromUtf8(path));
    if (!file.is_open()) {
        return false;
    }
    
    // Simple key=value parsing
    std::string line;
    while (std::getline(file, line)) {
        // Skip comments and empty lines
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }
        
        size_t pos = line.find('=');
        if (pos == std::string::npos) {
            continue;
        }
        
        std::string key = line.substr(0, pos);
        std::string value = line.substr(pos + 1);
        
        // Trim whitespace
        key.erase(0, key.find_first_not_of(" \t"));
        key.erase(key.find_last_not_of(" \t") + 1);
        value.erase(0, value.find_first_not_of(" \t"));
        value.erase(value.find_last_not_of(" \t") + 1);
        
        // Parse known keys
        if (key == "autoBuildOnSave") autoBuildOnSave = (value == "true" || value == "1");
        else if (key == "showBuildNotifications") showBuildNotifications = (value == "true" || value == "1");
        else if (key == "clearOutputBeforeBuild") clearOutputBeforeBuild = (value == "true" || value == "1");
        else if (key == "maxParallelBuilds") maxParallelBuilds = std::stoi(value);
        else if (key == "defaultProjectPath") defaultProjectPath = value;
        else if (key == "maxRecentProjects") maxRecentProjects = std::stoi(value);
        else if (key == "autoDetectCompilers") autoDetectCompilers = (value == "true" || value == "1");
        else if (key == "editorFontSize") {
            try { editorFontSize = std::stof(value); } catch (...) {}
        }
        else if (key == "editorFontFamily") editorFontFamily = value;
        else if (key == "debuggerVariablesDisplay") {
            try { debuggerVariablesDisplay = std::stoi(value); } catch (...) {}
        }
        else if (key == "debuggerVariablesGrouping") {
            try { debuggerVariablesGrouping = std::stoi(value); } catch (...) {}
        }
        else if (key == "debugger") {
            if (value == "auto" || value == "gdb" || value == "lldb" || value == "adapter") debugger = value;
        }
        else if (key == "debugAdapter") debugAdapter = value;
        else if (key == "showProjectTree")   showProjectTree   = (value == "true" || value == "1");
        else if (key == "showOutputConsole") showOutputConsole = (value == "true" || value == "1");
        else if (key == "showToolbar")       showToolbar       = (value == "true" || value == "1");
        else if (key == "showStatusBar")     showStatusBar     = (value == "true" || value == "1");
        else if (key == "theme") {
            if (value == "system" || value == "light" || value == "dark") uiTheme = value;
        }
    }

    return true;
}

bool CoderBoxConfig::SaveToFile(const std::string& path) const {
    std::ofstream file(PathFromUtf8(path));
    if (!file.is_open()) {
        return false;
    }
    
    file << "# CoderBox Configuration\n";
    file << "# Generated: " << __DATE__ << " " << __TIME__ << "\n\n";
    
    file << "[Build]\n";
    file << "autoBuildOnSave=" << (autoBuildOnSave ? "true" : "false") << "\n";
    file << "showBuildNotifications=" << (showBuildNotifications ? "true" : "false") << "\n";
    file << "clearOutputBeforeBuild=" << (clearOutputBeforeBuild ? "true" : "false") << "\n";
    file << "maxParallelBuilds=" << maxParallelBuilds << "\n\n";
    
    file << "[Project]\n";
    file << "defaultProjectPath=" << defaultProjectPath << "\n";
    file << "maxRecentProjects=" << maxRecentProjects << "\n\n";
    
    file << "[Plugins]\n";
    file << "autoDetectCompilers=" << (autoDetectCompilers ? "true" : "false") << "\n\n";

    file << "[Editor]\n";
    file << "editorFontSize=" << editorFontSize << "\n";
    file << "editorFontFamily=" << editorFontFamily << "\n\n";

    file << "[Debugger]\n";
    file << "debuggerVariablesDisplay=" << debuggerVariablesDisplay << "\n";
    file << "debuggerVariablesGrouping=" << debuggerVariablesGrouping << "\n";
    file << "debugger=" << debugger << "\n";
    file << "debugAdapter=" << debugAdapter << "\n\n";

    file << "[View]\n";
    file << "showProjectTree=" << (showProjectTree ? "true" : "false") << "\n";
    file << "showOutputConsole=" << (showOutputConsole ? "true" : "false") << "\n";
    file << "showToolbar=" << (showToolbar ? "true" : "false") << "\n";
    file << "showStatusBar=" << (showStatusBar ? "true" : "false") << "\n\n";

    file << "[Appearance]\n";
    file << "theme=" << uiTheme << "\n";

    return true;
}

// ============================================================================
// CODERBOX SINGLETON
// ============================================================================

CoderBox& CoderBox::Instance() {
    static CoderBox instance;
    return instance;
}

CoderBox::CoderBox() {
    // Default constructor
}

CoderBox::~CoderBox() {
    if (initialized) {
        Shutdown();
    }
    WaitForCompilerDetection();
}

// ============================================================================
// LIFECYCLE
// ============================================================================

bool CoderBox::Initialize(const CoderBoxConfig& cfg) {
    if (initialized) {
        std::cerr << "[CoderBox] Already initialized" << std::endl;
        return true;
    }
    
    std::cout << "\n";
    PrintWelcome();
    
    config = cfg;
    SetState(CoderBoxState::Initializing);
    
    std::cout << "[CoderBox] Initializing business logic layer..." << std::endl;
    
    // The compiler plugins find their toolchains in the background: the window
    // opens without waiting for "javac -version" and the like, and a build
    // waits for them only if it starts before they are done
    std::cout << "[CoderBox] Detecting compilers in the background..." << std::endl;
    StartCompilerDetection();
    
    // Initialize build system
    std::cout << "[CoderBox] Initializing build system..." << std::endl;
    if (!InitializeBuildSystem()) {
        std::cerr << "[CoderBox] ERROR: Failed to initialize build system" << std::endl;
        return false;
    }
    
    // Initialize project system
    std::cout << "[CoderBox] Initializing project system..." << std::endl;
    if (!InitializeProjectSystem()) {
        std::cerr << "[CoderBox] ERROR: Failed to initialize project system" << std::endl;
        return false;
    }
    
    // Load configuration
    LoadConfig();
    
    initialized = true;
    SetState(CoderBoxState::Ready);
    
    std::cout << "[CoderBox] Business logic initialization complete" << std::endl;
    std::cout << "\n";
    
    return true;
}

void CoderBox::Shutdown() {
    if (!initialized) {
        return;
    }
    
    std::cout << "[CoderBox] Shutting down business logic layer..." << std::endl;
    SetState(CoderBoxState::ShuttingDown);
    
    // Cancel any ongoing builds
    if (IsBuildInProgress()) {
        CancelBuild();
    }
    
    // Stop any running program
    Stop();
    
    // Close project
    CloseProject();
    
    // Save configuration
    SaveConfig();
    
    // Shutdown build manager
    UCBuildManager::Instance().Shutdown();
    WaitForCompilerDetection();
    
    initialized = false;
    std::cout << "[CoderBox] Business logic shutdown complete" << std::endl;
}

// ============================================================================
// PLUGIN MANAGEMENT
// ============================================================================

std::vector<std::shared_ptr<IUCCompilerPlugin>> CoderBox::CreateBuiltInPlugins() {
    std::vector<std::shared_ptr<IUCCompilerPlugin>> plugins;
    // Each built-in plugin is guarded by its CMake feature flag
#ifdef CODERBOX_PLUGIN_GCC_ENABLED
    plugins.push_back(std::make_shared<UCGCCPlugin>(true));    // C++ (g++)
    plugins.push_back(std::make_shared<UCGCCPlugin>(false));   // C (gcc): a project may name either
#endif
#ifdef CODERBOX_PLUGIN_FREEPASCAL_ENABLED
    plugins.push_back(std::make_shared<UCFreePascalPlugin>());
#endif
#ifdef CODERBOX_PLUGIN_RUST_ENABLED
    plugins.push_back(std::make_shared<UCRustPlugin>());
#endif
#ifdef CODERBOX_PLUGIN_PYTHON_ENABLED
    plugins.push_back(std::make_shared<UCPythonPlugin>());
#endif
#ifdef CODERBOX_PLUGIN_JAVA_ENABLED
    plugins.push_back(std::make_shared<UCJavaPlugin>());
#endif
#ifdef CODERBOX_PLUGIN_GO_ENABLED
    plugins.push_back(std::make_shared<UCGoPlugin>());
#endif
#ifdef CODERBOX_PLUGIN_CSHARP_ENABLED
    plugins.push_back(std::make_shared<UCCSharpPlugin>());
#endif
#ifdef CODERBOX_PLUGIN_FORTRAN_ENABLED
    plugins.push_back(std::make_shared<UCFortranPlugin>());
#endif
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
    plugins.push_back(std::make_shared<UCLuaPlugin>());
#endif
    return plugins;
}

void CoderBox::RegisterBuiltInPlugins() {
    auto& registry = UCCompilerPluginRegistry::Instance();
    for (auto& plugin : CreateBuiltInPlugins()) {
        registry.RegisterPlugin(plugin);
    }
    std::cout << "[CoderBox] Registered " << registry.GetAllPlugins().size()
              << " compiler plugins" << std::endl;
}

void CoderBox::StartCompilerDetection() {
    if (compilerDetection.joinable()) return;   // already started
    auto& registry = UCCompilerPluginRegistry::Instance();
    registry.BeginDetection();
    compilerDetection = std::thread([this] {
        auto& registry = UCCompilerPluginRegistry::Instance();
        const auto start = std::chrono::steady_clock::now();
        std::vector<std::shared_ptr<IUCCompilerPlugin>> plugins;
        try {
            // A plugin is registered once it has looked for its toolchain,
            // so the registry never holds one that is still looking
            plugins = CreateBuiltInPlugins();
            for (auto& plugin : plugins) plugin->IsAvailable();
            for (auto& plugin : plugins) registry.RegisterPlugin(plugin);
        } catch (const std::exception& e) {
            std::cerr << "[CoderBox] Compiler detection failed: " << e.what() << std::endl;
        } catch (...) {
            std::cerr << "[CoderBox] Compiler detection failed" << std::endl;
        }
        registry.FinishDetection();   // whatever happened: lookups stop waiting
        const double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        std::cout << "[CoderBox] Registered " << plugins.size() << " compiler plugins in "
                  << static_cast<int>(ms) << " ms (in the background)" << std::endl;
        PrintPluginStatus();
    });
}

void CoderBox::WaitForCompilerDetection() {
    if (compilerDetection.joinable() && compilerDetection.get_id() != std::this_thread::get_id()) {
        compilerDetection.join();
    }
}

void CoderBox::RegisterPlugin(std::shared_ptr<IUCCompilerPlugin> plugin) {
    if (plugin) {
        UCCompilerPluginRegistry::Instance().RegisterPlugin(plugin);
        std::cout << "[CoderBox] Registered plugin: " << plugin->GetPluginName() << std::endl;
    }
}

void CoderBox::UnregisterPlugin(CompilerType type) {
    UCCompilerPluginRegistry::Instance().UnregisterPlugin(type);
}

std::vector<std::shared_ptr<IUCCompilerPlugin>> CoderBox::GetRegisteredPlugins() const {
    return UCCompilerPluginRegistry::Instance().GetAllPlugins();
}

std::vector<std::shared_ptr<IUCCompilerPlugin>> CoderBox::GetAvailablePlugins() const {
    return UCCompilerPluginRegistry::Instance().GetAvailablePlugins();
}

void CoderBox::DetectCompilers() {
    auto plugins = UCCompilerPluginRegistry::Instance().GetAllPlugins();
    for (auto& plugin : plugins) {
        plugin->IsAvailable();  // probes installation, caches result
    }
}

void CoderBox::PrintPluginStatus() const {
    std::cout << "\n";
    std::cout << "╔══════════════════════════════════════════════════════════════╗" << std::endl;
    std::cout << "║                   Compiler Plugin Status                     ║" << std::endl;
    std::cout << "╠══════════════════════════════════════════════════════════════╣" << std::endl;
    
    auto plugins = UCCompilerPluginRegistry::Instance().GetAllPlugins();
    for (const auto& plugin : plugins) {
        std::string status = plugin->IsAvailable() ? "✓ Available" : "✗ Not Found";
        std::string name = plugin->GetPluginName();
        std::string version = plugin->IsAvailable() ? plugin->GetCompilerVersion() : "-";
        
        std::cout << "║ " << std::left << std::setw(20) << name 
                  << std::setw(15) << status
                  << std::setw(25) << version << " ║" << std::endl;
    }
    
    std::cout << "╚══════════════════════════════════════════════════════════════╝" << std::endl;
    std::cout << "\n";
}

// ============================================================================
// PROJECT MANAGEMENT
// ============================================================================

std::shared_ptr<UCCoderBoxProject> CoderBox::NewProject(
    const std::string& name,
    const std::string& path,
    CompilerType compiler)
{
    auto project = UCCoderBoxProject::Create(name, path, compiler);
    if (project) {
        SetActiveProject(project);
        AddToRecentProjects(project->projectFilePath);
        
        if (onProjectOpen) {
            onProjectOpen(project);
        }
    }
    return project;
}

std::shared_ptr<UCCoderBoxProject> CoderBox::OpenProject(const std::string& projectPath) {
    auto project = UCCoderBoxProjectManager::Instance().OpenProject(projectPath);
    if (project) {
        SetActiveProject(project);
        AddToRecentProjects(projectPath);
        
        if (onProjectOpen) {
            onProjectOpen(project);
        }
    }
    return project;
}

std::shared_ptr<UCCoderBoxProject> CoderBox::ImportCMakeProject(const std::string& cmakeListsPath) {
    auto project = UCCoderBoxProject::CreateFromCMake(cmakeListsPath);
    if (project) {
        SetActiveProject(project);
        AddToRecentProjects(project->projectFilePath);
        
        if (onProjectOpen) {
            onProjectOpen(project);
        }
    }
    return project;
}

bool CoderBox::SaveProject() {
    if (!activeProject) {
        return false;
    }
    return UCCoderBoxProjectManager::Instance().SaveProject(activeProject);
}

bool CoderBox::CloseProject() {
    if (!activeProject) {
        return true;
    }
    
    auto project = activeProject;
    activeProject = nullptr;
    
    if (onProjectClose) {
        onProjectClose(project);
    }
    
    return UCCoderBoxProjectManager::Instance().CloseProject(project);
}

std::shared_ptr<UCCoderBoxProject> CoderBox::GetActiveProject() const {
    return activeProject;
}

void CoderBox::SetActiveProject(std::shared_ptr<UCCoderBoxProject> project) {
    activeProject = project;
    UCCoderBoxProjectManager::Instance().SetActiveProject(project);
}

std::vector<std::string> CoderBox::GetRecentProjects() const {
    return config.recentProjects;
}

void CoderBox::AddToRecentProjects(const std::string& projectPath) {
    // Remove if already exists
    auto it = std::find(config.recentProjects.begin(), config.recentProjects.end(), projectPath);
    if (it != config.recentProjects.end()) {
        config.recentProjects.erase(it);
    }
    
    // Add to front
    config.recentProjects.insert(config.recentProjects.begin(), projectPath);
    
    // Trim to max size
    if (static_cast<int>(config.recentProjects.size()) > config.maxRecentProjects) {
        config.recentProjects.resize(config.maxRecentProjects);
    }
}

// ============================================================================
// BUILD OPERATIONS
// ============================================================================

void CoderBox::Build() {
    if (!activeProject) {
        std::cerr << "[CoderBox] No active project to build" << std::endl;
        if (onError) {
            onError("No active project to build");
        }
        return;
    }
    
    SetState(CoderBoxState::Building);
    UCBuildManager::Instance().BuildProject(activeProject);
}

void CoderBox::Rebuild() {
    Clean();
    Build();
}

void CoderBox::Clean() {
    if (!activeProject) {
        std::cerr << "[CoderBox] No active project to clean" << std::endl;
        return;
    }
    
    UCBuildManager::Instance().CleanProject(activeProject);
}

bool CoderBox::CMakeConfigure() {
    if (!activeProject || !activeProject->cmake.enabled) {
        if (onError) onError("CMake Configure needs a CMake project: open a folder with a CMakeLists.txt.");
        return false;
    }
    SetState(CoderBoxState::Building);
    UCBuildManager::Instance().QueueCMakeConfigure(activeProject);
    return true;
}

bool CoderBox::CMakeBuildAll() {
    if (!activeProject || !activeProject->cmake.enabled) {
        if (onError) onError("CMake Build needs a CMake project: open a folder with a CMakeLists.txt.");
        return false;
    }
    SetState(CoderBoxState::Building);
    UCBuildManager::Instance().QueueCMakeBuildAll(activeProject);
    return true;
}

void CoderBox::BuildAndRun() {
    if (!activeProject) {
        std::cerr << "[CoderBox] No active project to build and run" << std::endl;
        return;
    }
    // Picked up by SetupBuildCallbacks's onBuildComplete handler — runs once
    // the build finishes successfully, then is cleared so subsequent plain
    // Build invocations don't auto-run.
    pendingRunAfterBuild = true;
    Build();
}

void CoderBox::Run() {
    if (!activeProject) {
        std::cerr << "[CoderBox] No active project to run" << std::endl;
        return;
    }

    // A project in a language a plugin builds (no CMake) asks the plugin how
    // its program runs: an interpreter with the main script (Python, Lua), a
    // runtime with the classes (Java) or the program the build wrote. Such a
    // program runs in the project's folder, where it finds its own files
    std::vector<std::string> runCommand;
    std::string workDir;
    ProcessEnvironment runEnvironment;   // the plugin's, for its run command
    if (!activeProject->cmake.enabled) {
        // Run is pressed on the window's thread, which does not wait for the
        // compiler search a moment after startup (a build does)
        if (UCCompilerPluginRegistry::Instance().IsDetecting()) {
            if (onError) onError("CoderBox is still looking for the compilers on this computer.\n\n"
                                 "Run again in a moment.");
            return;
        }
        auto plugin = UCCompilerPluginRegistry::Instance().GetPlugin(activeProject->primaryCompiler);
        if (plugin) {
            // The interpreter or runtime that goes with the project's compiler
            if (const std::string problem = UCBuildManager::UseProjectCompiler(*plugin, *activeProject);
                !problem.empty()) {
                if (onError) onError(problem);
                return;
            }
            std::vector<std::string> sources;
            for (const auto* file : activeProject->GetSourceFiles()) sources.push_back(file->absolutePath);
            sources = UCBuildManager::SourcesForPlugin(*plugin, sources);
            runCommand = plugin->GetRunCommand(
                sources, activeProject->ResolveBuildConfiguration(activeProject->GetActiveConfiguration()),
                lastBuildResult);
            runEnvironment = plugin->GetRunEnvironment();
            workDir = activeProject->rootDirectory;
        }
    }

    // Otherwise the program the build wrote: prefer the path the build system
    // actually wrote (set by CMakeBuild after a successful build), else the
    // project's configured output path
    std::string outputPath;
    if (runCommand.empty()) {
        if (!lastBuildResult.outputFile.empty()) {
            outputPath = lastBuildResult.outputFile;
        } else {
            // Config-aware fallback shared with the debug launcher: for CMake
            // projects this resolves under cmake-build-debug / cmake-build-release.
            outputPath = activeProject->ResolveExecutablePath();
        }
        runCommand = {outputPath};
    } else if (runCommand.size() == 1) {
        outputPath = runCommand.front();   // a program of its own, which has to be built
    }

    // Run (without Build) can be pressed before anything was built.
    std::error_code ec;
    const std::filesystem::path binFile = PathFromUtf8(outputPath);
    if (runCommand.size() == 1 && (outputPath.empty() || !std::filesystem::is_regular_file(binFile, ec))) {
        if (onError) onError("There is no built program to run yet" +
                             (outputPath.empty() ? std::string(".") : ":\n" + outputPath) +
                             "\n\nUse Build & Run to build it first.");
        return;
    }

    std::string shown;
    for (const auto& part : runCommand) shown += (shown.empty() ? "" : " ") + part;
    std::cout << "[CoderBox] Running: " << shown << std::endl;
    SetState(CoderBoxState::Running);

    // Run on a worker thread so the UI stays responsive and stdout streams
    // through onRunOutput.
    std::string binPath = runCommand.front();
    std::vector<std::string> runArgs(runCommand.begin() + 1, runCommand.end());
    if (workDir.empty()) {
        size_t slash = binPath.find_last_of("/\\");
        workDir = (slash == std::string::npos) ? std::string(".") : binPath.substr(0, slash);
    }

    auto stopper = std::make_shared<ProcessStopper>();
    runStopper = stopper;
    std::thread([this, binPath, runArgs, workDir, stopper, runEnvironment]() {
        auto lineCb = [this](const std::string& line) {
            if (onRunOutput) onRunOutput(line + "\n");
        };
        int exitCode = ExecuteProcess(binPath, runArgs, workDir, lineCb, lineCb, stopper.get(), runEnvironment);
        if (stopper->StopRequested() && onRunOutput) onRunOutput("\n[Stopped]");
        if (onRunComplete) onRunComplete(exitCode);
        SetState(CoderBoxState::Ready);
    }).detach();
}

void CoderBox::Stop() {
    // Ends the program; its run thread reports the exit (onRunComplete) and
    // sets the state back to Ready once it has gone.
    if (runStopper) runStopper->Stop();
}

void CoderBox::CancelBuild() {
    UCBuildManager::Instance().CancelBuild();
    SetState(CoderBoxState::Ready);
}

bool CoderBox::IsBuildInProgress() const {
    return UCBuildManager::Instance().IsBuildInProgress();
}

const BuildResult& CoderBox::GetLastBuildResult() const {
    return UCBuildManager::Instance().GetLastBuildResult();
}

// ============================================================================
// CONFIGURATION
// ============================================================================

bool CoderBox::SaveConfig() {
    return config.SaveToFile(GetConfigFilePath());
}

bool CoderBox::LoadConfig() {
    return config.LoadFromFile(GetConfigFilePath());
}

std::string CoderBox::GetConfigFilePath() const {
#ifdef _WIN32
    wchar_t path[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, path))) {
        return PathToUtf8(std::filesystem::path(path)) + "\\CoderBox\\config.ini";
    }
    return "coderbox.ini";
#else
    const char* homeDir = getenv("HOME");
    if (homeDir) {
        return std::string(homeDir) + "/.config/coderbox/config.ini";
    }
    return "coderbox.ini";
#endif
}

// ============================================================================
// UTILITIES
// ============================================================================

std::string CoderBox::GetVersionString() const {
    return std::string(CODERBOX_VERSION);
}

std::string CoderBox::GetBuildInfo() const {
    std::stringstream ss;
    ss << CODERBOX_NAME << " v" << CODERBOX_VERSION;
    ss << " (Built: " << CODERBOX_BUILD_DATE << ")";
    return ss.str();
}

void CoderBox::PrintWelcome() const {
    std::cout << "╔══════════════════════════════════════════════════════════════╗" << std::endl;
    std::cout << "║                                                              ║" << std::endl;
    std::cout << "║    ██████╗ ██████╗ ██████╗ ███████╗██████╗ ██████╗  ██████╗ ██╗  ██╗    ║" << std::endl;
    std::cout << "║   ██╔════╝██╔═══██╗██╔══██╗██╔════╝██╔══██╗██╔══██╗██╔═══██╗╚██╗██╔╝    ║" << std::endl;
    std::cout << "║   ██║     ██║   ██║██║  ██║█████╗  ██████╔╝██████╔╝██║   ██║ ╚███╔╝     ║" << std::endl;
    std::cout << "║   ██║     ██║   ██║██║  ██║██╔══╝  ██╔══██╗██╔══██╗██║   ██║ ██╔██╗     ║" << std::endl;
    std::cout << "║   ╚██████╗╚██████╔╝██████╔╝███████╗██║  ██║██████╔╝╚██████╔╝██╔╝ ██╗    ║" << std::endl;
    std::cout << "║    ╚═════╝ ╚═════╝ ╚═════╝ ╚══════╝╚═╝  ╚═╝╚═════╝  ╚═════╝ ╚═╝  ╚═╝    ║" << std::endl;
    std::cout << "║                                                              ║" << std::endl;
    std::cout << "║              Integrated Development Environment              ║" << std::endl;
    std::cout << "║                     for ULTRA OS                             ║" << std::endl;
    std::cout << "║                                                              ║" << std::endl;
    std::cout << "║  Version: " << std::left << std::setw(50) << GetBuildInfo() << "║" << std::endl;
    std::cout << "║                                                              ║" << std::endl;
    std::cout << "╚══════════════════════════════════════════════════════════════╝" << std::endl;
}

// ============================================================================
// INTERNAL METHODS
// ============================================================================

void CoderBox::SetState(CoderBoxState state) {
    if (currentState != state) {
        currentState = state;
        if (onStateChange) {
            onStateChange(state);
        }
    }
}

void CoderBox::SetupBuildCallbacks() {
    auto& buildMgr = UCBuildManager::Instance();
    
    buildMgr.onBuildStart = [this](const std::string& projectName) {
        std::cout << "[Build] Starting: " << projectName << std::endl;
    };
    
    buildMgr.onBuildComplete = [this](const BuildResult& result) {
        lastBuildResult = result;
        SetState(CoderBoxState::Ready);

        std::cout << "[Build] " << result.GetSummary() << std::endl;

        if (onBuildComplete) {
            onBuildComplete(result);
        }

        // BuildAndRun chain: if a run was requested and the build succeeded,
        // launch the binary now. Always clear the flag — even on failure —
        // so a plain Build click later doesn't unexpectedly run.
        bool runNow = pendingRunAfterBuild && result.success;
        pendingRunAfterBuild = false;
        if (runNow) Run();
    };
    
    buildMgr.onOutputLine = [this](const std::string& line) {
        if (onBuildOutput) {
            onBuildOutput(line);
        }
    };
    
    buildMgr.onCompilerMessage = [this](const CompilerMessage& msg) {
        if (onCompilerMessage) {
            onCompilerMessage(msg);
        }
    };
    
    buildMgr.onBuildCancel = [this]() {
        SetState(CoderBoxState::Ready);
        std::cout << "[Build] Cancelled" << std::endl;
    };
}

void CoderBox::SetupProjectCallbacks() {
    auto& projectMgr = UCCoderBoxProjectManager::Instance();
    
    projectMgr.onProjectOpen = [this](std::shared_ptr<UCCoderBoxProject> project) {
        std::cout << "[Project] Opened: " << project->name << std::endl;
    };
    
    projectMgr.onProjectClose = [this](std::shared_ptr<UCCoderBoxProject> project) {
        std::cout << "[Project] Closed: " << project->name << std::endl;
    };
    
    projectMgr.onProjectSave = [this](std::shared_ptr<UCCoderBoxProject> project) {
        std::cout << "[Project] Saved: " << project->name << std::endl;
    };
    
    projectMgr.onProjectError = [this](const std::string& error) {
        std::cerr << "[Project] Error: " << error << std::endl;
        if (onError) {
            onError(error);
        }
    };
}

bool CoderBox::InitializeBuildSystem() {
    if (!UCBuildManager::Instance().Initialize()) {
        return false;
    }
    
    SetupBuildCallbacks();
    return true;
}

bool CoderBox::InitializeProjectSystem() {
    SetupProjectCallbacks();
    UCCoderBoxProjectManager::Instance().LoadRecentProjects();
    return true;
}

// ============================================================================
// GLOBAL FUNCTIONS
// ============================================================================

void RegisterAllCompilerPlugins() {
    CoderBox::Instance().RegisterBuiltInPlugins();
}

void DetectAndPrintCompilers() {
    CoderBox::Instance().DetectCompilers();
    CoderBox::Instance().PrintPluginStatus();
}

} // namespace CoderBox
} // namespace UltraCanvas
