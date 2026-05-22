// UI/UCCoderBox_Core.cpp
// CoderBox - UI shell implementation
#include "UCCoderBox_Core.h"
#include "UltraCanvasNativeDialogs.h"
#include "../Project/UCCoderBoxProject.h"
#include "../CoderBox.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <iostream>
#include <regex>
#include <algorithm>

namespace fs = std::filesystem;

namespace UltraCanvas {
namespace CoderBox {

// ===== THEME =====
CoderBoxTheme CoderBoxTheme::Dark() {
    return CoderBoxTheme{};
}

CoderBoxTheme CoderBoxTheme::Light() {
    CoderBoxTheme t;
    t.windowBackground   = Color(245, 245, 245);
    t.panelBackground    = Color(255, 255, 255);
    t.editorBackground   = Color(255, 255, 255);
    t.menuBarBackground  = Color(238, 238, 238);
    t.toolbarBackground  = Color(238, 238, 238);
    t.tabBarBackground   = Color(228, 228, 228);
    t.textColor          = Color(40, 40, 40);
    t.activeTextColor    = Color(0, 0, 0);
    t.dividerColor       = Color(200, 200, 200);
    return t;
}

// ===== CONSTRUCTION =====
UCCoderBoxApplication::UCCoderBoxApplication() = default;
UCCoderBoxApplication::~UCCoderBoxApplication() = default;

bool UCCoderBoxApplication::Initialize(const CoderBoxConfiguration& config) {
    configuration = config;
    currentTheme = config.darkTheme ? CoderBoxTheme::Dark() : CoderBoxTheme::Light();

    if (!app.Initialize("CoderBox")) {
        std::cerr << "CoderBox: failed to initialize UltraCanvas application\n";
        return false;
    }

    // Drain pending UI tasks once per main-loop iteration. PostToUIThread
    // appends to uiTaskQueue and wakes the loop via PushEvent — this
    // callback runs the tasks on the main thread.
    app.RegisterEventLoopRunCallback([this]{ DrainUITasks(); });

    CreateMainWindow();
    if (!mainWindow) {
        std::cerr << "CoderBox: failed to create main window\n";
        return false;
    }

    CreateMenuBar();
    CreateToolbar();
    CreateLayout();

    mainWindow->Show();
    SetStatus("Ready");
    return true;
}

int UCCoderBoxApplication::Run() {
    app.Run();
    return 0;
}

void UCCoderBoxApplication::Shutdown() {
    // UltraCanvasApplication takes care of teardown in its destructor
}

// ===== MAIN WINDOW =====
void UCCoderBoxApplication::CreateMainWindow() {
    WindowConfig wc;
    wc.title  = configuration.windowTitle;
    wc.width  = configuration.windowWidth;
    wc.height = configuration.windowHeight;

    mainWindow = std::make_shared<UltraCanvasWindow>();
    if (!mainWindow->Create(wc)) {
        mainWindow.reset();
        return;
    }
    mainWindow->SetBackgroundColor(currentTheme.windowBackground);
}

// ===== MENU BAR =====
void UCCoderBoxApplication::CreateMenuBar() {
    if (!mainWindow) return;

    const int menuH = 28;
    const long winW = mainWindow->GetWidth();
    menuBar = UltraCanvas::CreateMenuBar("menubar", 0, 0, winW);
    menuBar->SetHeight(menuH);

    auto cmd = [this](CoderBoxCommand c) { return [this, c]() { DispatchCommand(c); }; };

    // File
    menuBar->AddItem(MenuItemData::Submenu("File", {
        MenuItemData::ActionWithShortcut("New File",        "Ctrl+N",       NormalizePath(GetResourcesDir() + "media/icons/add-document.svg"),
                                         cmd(CoderBoxCommand::FileNewFile)),
        MenuItemData::ActionWithShortcut("New Project...",  "Ctrl+Shift+N", NormalizePath(GetResourcesDir() + "media/icons/add-document.svg"),
                                         cmd(CoderBoxCommand::FileNewProject)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Open File...",    "Ctrl+O",       NormalizePath(GetResourcesDir() + "media/icons/folder-open.svg"),
                                         cmd(CoderBoxCommand::FileOpen)),
        MenuItemData::ActionWithShortcut("Open Folder...",  "Ctrl+K Ctrl+O",NormalizePath(GetResourcesDir() + "media/icons/folder-open.svg"),
                                         cmd(CoderBoxCommand::FileOpenProject)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Save",            "Ctrl+S",       NormalizePath(GetResourcesDir() + "media/icons/save.svg"),
                                         cmd(CoderBoxCommand::FileSave)),
        MenuItemData::ActionWithShortcut("Save As...",      "Ctrl+Shift+S", NormalizePath(GetResourcesDir() + "media/icons/save.svg"),
                                         cmd(CoderBoxCommand::FileSaveAs)),
        MenuItemData::Action            ("Save All", NormalizePath(GetResourcesDir() + "media/icons/save.svg"),
                                         cmd(CoderBoxCommand::FileSaveAll)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Close File",      "Ctrl+W",       NormalizePath(GetResourcesDir() + "media/icons/close_tab.svg"),
                                         cmd(CoderBoxCommand::FileCloseFile)),
        MenuItemData::Action            ("Close Project",                   cmd(CoderBoxCommand::FileCloseProject)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Exit",            "Ctrl+Q",       NormalizePath(GetResourcesDir() + "media/icons/exit.svg"),
                                         cmd(CoderBoxCommand::FileExit)),
    }));

    // Edit
    menuBar->AddItem(MenuItemData::Submenu("Edit", {
        MenuItemData::ActionWithShortcut("Undo",  "Ctrl+Z",       NormalizePath(GetResourcesDir() + "media/icons/undo.svg"), cmd(CoderBoxCommand::EditUndo)),
        MenuItemData::ActionWithShortcut("Redo",  "Ctrl+Y",       NormalizePath(GetResourcesDir() + "media/icons/redo.svg"), cmd(CoderBoxCommand::EditRedo)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Cut",   "Ctrl+X",       NormalizePath(GetResourcesDir() + "media/icons/scissors.svg"), cmd(CoderBoxCommand::EditCut)),
        MenuItemData::ActionWithShortcut("Copy",  "Ctrl+C",       NormalizePath(GetResourcesDir() + "media/icons/copy.svg"), cmd(CoderBoxCommand::EditCopy)),
        MenuItemData::ActionWithShortcut("Paste", "Ctrl+V",       NormalizePath(GetResourcesDir() + "media/icons/paste.svg"), cmd(CoderBoxCommand::EditPaste)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Find...",       "Ctrl+F", NormalizePath(GetResourcesDir() + "media/icons/search.svg"), cmd(CoderBoxCommand::EditFind)),
        MenuItemData::ActionWithShortcut("Replace...",    "Ctrl+H", NormalizePath(GetResourcesDir() + "media/icons/replace.svg"), cmd(CoderBoxCommand::EditReplace)),
        MenuItemData::ActionWithShortcut("Go to Line...", "Ctrl+G", NormalizePath(GetResourcesDir() + "media/icons/gotoline.svg"), cmd(CoderBoxCommand::EditGoToLine)),
    }));

    // View
    menuBar->AddItem(MenuItemData::Submenu("View", {
        MenuItemData::Action("Project Tree",   cmd(CoderBoxCommand::ViewProjectTree)),
        MenuItemData::Action("Output Console", cmd(CoderBoxCommand::ViewOutputConsole)),
        MenuItemData::Action("Toolbar",        cmd(CoderBoxCommand::ViewToolbar)),
        MenuItemData::Action("Status Bar",     cmd(CoderBoxCommand::ViewStatusBar)),
    }));

    // Build
    menuBar->AddItem(MenuItemData::Submenu("Build", {
        MenuItemData::ActionWithShortcut("Build",         "Ctrl+B",       cmd(CoderBoxCommand::BuildBuild)),
        MenuItemData::ActionWithShortcut("Rebuild",       "Ctrl+Shift+B", cmd(CoderBoxCommand::BuildRebuild)),
        MenuItemData::Action            ("Clean",                         cmd(CoderBoxCommand::BuildClean)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Run",           "Ctrl+F5",      cmd(CoderBoxCommand::BuildRun)),
        MenuItemData::ActionWithShortcut("Stop",          "Shift+F5",     cmd(CoderBoxCommand::BuildStop)),
        MenuItemData::Separator(),
        MenuItemData::ActionWithShortcut("Next Error",     "F8",          cmd(CoderBoxCommand::BuildNextError)),
        MenuItemData::ActionWithShortcut("Previous Error", "Shift+F8",    cmd(CoderBoxCommand::BuildPreviousError)),
        MenuItemData::Separator(),
        MenuItemData::Action("CMake Configure", cmd(CoderBoxCommand::BuildCMakeConfigure)),
        MenuItemData::Action("CMake Build",     cmd(CoderBoxCommand::BuildCMakeBuild)),
    }));

    // Project
    menuBar->AddItem(MenuItemData::Submenu("Project", {
        MenuItemData::Action("Add File...",   cmd(CoderBoxCommand::ProjectAddFile)),
        MenuItemData::Action("Add Folder...", cmd(CoderBoxCommand::ProjectAddFolder)),
        MenuItemData::Action("Remove File",   cmd(CoderBoxCommand::ProjectRemoveFile)),
        MenuItemData::Separator(),
        MenuItemData::Action("Refresh", cmd(CoderBoxCommand::ProjectRefresh)),
        MenuItemData::Action("Properties...", cmd(CoderBoxCommand::ProjectProperties)),
    }));

    // Help
    menuBar->AddItem(MenuItemData::Submenu("Help", {
        MenuItemData::Action("About CoderBox", cmd(CoderBoxCommand::HelpAbout)),
    }));

    mainWindow->AddChild(menuBar);
}

// ===== TOOLBAR =====
// Mirrors the VSCode-style toolbar from the design mockup:
// New, Open, Save | Undo, Redo | Build & Run, Stop, Debug | Config dropdown,
// Platform dropdown | (stretch) | Find. The two dropdowns are visual stubs.
void UCCoderBoxApplication::CreateToolbar() {
    if (!mainWindow) return;

    const int menuH    = menuBar ? menuBar->GetHeight() : 28;
    const int toolbarH = 36;
    const long winW    = mainWindow->GetWidth();

    auto cmd = [this](CoderBoxCommand c) { return [this, c] { DispatchCommand(c); }; };

    toolbar = UltraCanvasToolbarBuilder("toolbar")
        .SetDimensions(0, menuH, winW, toolbarH)
        .AddButton("new",    "New",         NormalizePath(GetResourcesDir() + "media/icons/add-document.svg"), cmd(CoderBoxCommand::FileNewFile))
        .AddButton("open",   "Open",        NormalizePath(GetResourcesDir() + "media/icons/folder-open.svg"), cmd(CoderBoxCommand::FileOpenProject))
        .AddButton("save",   "Save",        NormalizePath(GetResourcesDir() + "media/icons/save.svg"), cmd(CoderBoxCommand::FileSave))
        .AddSeparator()
        .AddButton("undo",   "Undo",        NormalizePath(GetResourcesDir() + "media/icons/undo.svg"), cmd(CoderBoxCommand::EditUndo))
        .AddButton("redo",   "Redo",        NormalizePath(GetResourcesDir() + "media/icons/redo.svg"), cmd(CoderBoxCommand::EditRedo))
        .AddSeparator()
        .AddButton("build", "Build", "", cmd(CoderBoxCommand::BuildBuild))
        .AddButton("buildrun", "Build & Run", "", cmd(CoderBoxCommand::BuildRun))
        .AddButton("stop",   "Stop",        "", cmd(CoderBoxCommand::BuildStop))
        .AddButton("debug",  "Debug",       "", cmd(CoderBoxCommand::BuildDebug))
        .AddSeparator()
        .AddDropdownButton("config",   "Debug",         {"Debug", "Release"}, nullptr)
        .AddDropdownButton("platform", "x86_64-linux",  {"x86_64-linux"},     nullptr)
        .AddStretch()
        .AddButton("find",   "Find",        NormalizePath(GetResourcesDir() + "media/icons/search.svg"), cmd(CoderBoxCommand::EditFind))
        .Build();

    mainWindow->AddChild(toolbar);
}

// ===== LAYOUT =====
void UCCoderBoxApplication::CreateLayout() {
    if (!mainWindow) return;

    const int menuH    = menuBar ? menuBar->GetHeight() : 28;
    const int toolbarH = toolbar ? toolbar->GetHeight() : 0;
    const int statusH  = 24;
    const long winW = mainWindow->GetWidth();
    const long winH = mainWindow->GetHeight();
    const long contentY = menuH + toolbarH;
    const long contentH = winH - menuH - toolbarH - statusH;

    // ----- Horizontal split: tree (left) | editor area (right) -----
    mainHorizontalSplit = CreateHorizontalSplitPane("main_hsplit", 0, contentY, winW, contentH);

    auto leftPane  = mainHorizontalSplit->AddPane(0.25);
    auto rightPane = mainHorizontalSplit->AddPane(0.75);

    // Project tree on the left
    projectTree = std::make_shared<UltraCanvasTreeView>("project_tree", 0, 0, 270, contentH);
    projectTree->SetBackgroundColor(currentTheme.panelBackground);
    projectTree->SetTextColor(currentTheme.textColor);
    projectTree->SetRootNode(TreeNodeData("__root__", "Explorer"));
    projectTree->onNodeDoubleClicked = [this](TreeNode* node) {
        if (!node || !node->data.userData) return;
        const std::string* path = static_cast<std::string*>(node->data.userData);
        OpenFile(*path);
    };
    leftPane->AddChild(projectTree);

    // ----- Vertical split inside the right pane: editor tabs (top) | output (bottom) -----
    editorVerticalSplit = CreateVerticalSplitPane("editor_vsplit", 0, 0, 900, contentH);
    auto editorPane = editorVerticalSplit->AddPane(0.65);
    auto outputPane = editorVerticalSplit->AddPane(0.35);

    editorTabs = CreateTabbedContainer("editor_tabs", 0, 0, 900, 400);
    editorTabs->SetBackgroundColor(currentTheme.editorBackground);
    // Show the X close button on every editor tab. Output console tabs stay
    // non-closable (default NoClose).
    editorTabs->SetCloseMode(TabCloseMode::Closable);
    // Keep activeFilePath in sync with the visible tab so Save targets the
    // right file.
    editorTabs->onTabChange = [this](int /*oldIdx*/, int newIdx) {
        if (newIdx < 0 || newIdx >= (int)tabFilePaths.size()) {
            activeFilePath.clear();
            return;
        }
        activeFilePath = tabFilePaths[newIdx];
    };
    // Auto-save the file before removing its tab, then clean our parallel
    // tabFilePaths / openEditors structures. Return true so the container
    // removes the tab from its own state.
    editorTabs->onTabClose = [this](int idx) -> bool {
        if (idx < 0 || idx >= (int)tabFilePaths.size()) return true;
        const std::string path = tabFilePaths[idx];

        auto it = openEditors.find(path);
        if (it != openEditors.end() && it->second.editor) {
            std::ofstream out(path);
            if (out) {
                out << it->second.editor->GetText();
                SetStatus("Saved & closed: " + path);
            } else {
                SetStatus("Closed (save failed): " + path);
            }
        }

        openEditors.erase(path);
        tabFilePaths.erase(tabFilePaths.begin() + idx);
        if (activeFilePath == path) activeFilePath.clear();
        return true;
    };
    editorPane->AddChild(editorTabs);

    outputConsole = CreateTabbedContainer("output_console", 0, 0, 900, 200);
    outputConsole->SetBackgroundColor(currentTheme.panelBackground);

    buildOutput       = MakeOutputArea();
    errorsOutput      = MakeOutputArea();
    warningsOutput    = MakeOutputArea();
    messagesOutput    = MakeOutputArea();
    applicationOutput = MakeOutputArea();
    debugTabOutput       = MakeOutputArea();

    outputConsole->AddTab("Build",       buildOutput);
    outputConsole->AddTab("Errors",      errorsOutput);
    outputConsole->AddTab("Warnings",    warningsOutput);
    outputConsole->AddTab("Messages",    messagesOutput);
    outputConsole->AddTab("Application", applicationOutput);
    outputConsole->AddTab("Debug",       debugTabOutput);
    outputConsole->SetActiveTab(0);

    // Click a line in the Errors or Warnings tab → jump to file:line in editor.
    // These text areas are read-only, so onCursorPositionChanged effectively
    // fires only on user clicks (caret placement), not on typing.
    auto attachClickToNavigate = [this](std::shared_ptr<UltraCanvasTextArea> area) {
        std::weak_ptr<UltraCanvasTextArea> wk = area;
        area->SetOnCursorPositionChanged([this, wk](const LineColumnIndex& pos) {
            auto sp = wk.lock();
            if (!sp || pos.lineIndex < 0) return;
            std::string line = sp->GetLine(pos.lineIndex);
            std::string file; int ln = 0, col = 0;
            if (ParseErrorLocation(line, file, ln, col)) {
                NavigateToLocation(file, ln, col);
            }
        });
    };
    attachClickToNavigate(errorsOutput);
    attachClickToNavigate(warningsOutput);

    outputPane->AddChild(outputConsole);

    rightPane->AddChild(editorVerticalSplit);
    mainWindow->AddChild(mainHorizontalSplit);

    // ----- Status bar -----
    statusLabel = std::make_shared<UltraCanvasLabel>("status_label",
        4, winH - statusH, winW - 240, statusH);
    statusLabel->SetText("Ready");
    statusLabel->SetBackgroundColor(currentTheme.statusBarBackground);
    statusLabel->SetTextColor(currentTheme.activeTextColor);
    mainWindow->AddChild(statusLabel);

    positionLabel = std::make_shared<UltraCanvasLabel>("status_pos",
        winW - 240, winH - statusH, 120, statusH);
    positionLabel->SetText("Ln 1, Col 1");
    positionLabel->SetBackgroundColor(currentTheme.statusBarBackground);
    positionLabel->SetTextColor(currentTheme.activeTextColor);
    mainWindow->AddChild(positionLabel);

    errorCountLabel = std::make_shared<UltraCanvasLabel>("status_errs",
        winW - 120, winH - statusH, 120, statusH);
    errorCountLabel->SetText("0 errors, 0 warnings");
    errorCountLabel->SetBackgroundColor(currentTheme.statusBarBackground);
    errorCountLabel->SetTextColor(currentTheme.activeTextColor);
    mainWindow->AddChild(errorCountLabel);
}

std::shared_ptr<UltraCanvasTextArea> UCCoderBoxApplication::MakeOutputArea() {
    auto area = std::make_shared<UltraCanvasTextArea>("output_area", 0, 0, 600, 200);
    area->SetReadOnly(true);
    area->SetBackgroundColor(currentTheme.panelBackground);
    area->SetTextColor(currentTheme.textColor);
    area->SetHighlightCurrentLine(true);
    return area;
}

// ===== PROJECT / FILES =====
void UCCoderBoxApplication::OpenProject(const std::string& projectPath) {
    fs::path p(projectPath);
    if (p.empty()) return;

    // Treat the path as a folder root for now (CMake or .ucproj will populate
    // semantically later; we just need a file tree to navigate).
    fs::path folder = fs::is_directory(p) ? p : p.parent_path();
    projectRootPath = folder.string();
    if (mainWindow) mainWindow->SetWindowTitle(configuration.windowTitle + " — " + folder.filename().string());
    PopulateProjectTreeFromFolder(folder.string());
}

void UCCoderBoxApplication::PopulateProjectTreeFromFolder(const std::string& folderPath) {
    if (!projectTree) return;

    projectTree->SetRootNode(TreeNodeData("__root__", fs::path(folderPath).filename().string()));
    TreeNode* root = projectTree->SetRootNode(
        TreeNodeData("__root__", fs::path(folderPath).filename().string()));
    if (!root) return;

    std::function<void(TreeNode*, const fs::path&)> walk =
        [&](TreeNode* parent, const fs::path& dir) {
            std::error_code ec;
            std::vector<fs::directory_entry> entries;
            for (auto& e : fs::directory_iterator(dir, ec)) entries.push_back(e);
            std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
                bool da = a.is_directory(), db = b.is_directory();
                if (da != db) return da > db;
                return a.path().filename() < b.path().filename();
            });

            for (auto& entry : entries) {
                std::string name = entry.path().filename().string();
                if (!name.empty() && name[0] == '.') continue;  // skip hidden
                if (name == "build" || name == "cmake-build-debug" || name == "cmake-build-release") continue;

                TreeNodeData d(entry.path().string(), name);
                d.userData = new std::string(entry.path().string());  // leaked: tied to tree lifetime
                TreeNode* child = parent->AddChild(d);
                if (entry.is_directory(ec) && child) walk(child, entry.path());
            }
        };

    walk(root, folderPath);
    if (root) root->Expand();
}

void UCCoderBoxApplication::OpenFile(const std::string& filePath) {
    fs::path p(filePath);
    if (!fs::is_regular_file(p)) return;

    // Already open → just activate its tab.
    if (openEditors.find(filePath) != openEditors.end()) {
        auto it = std::find(tabFilePaths.begin(), tabFilePaths.end(), filePath);
        if (it != tabFilePaths.end() && editorTabs) {
            int idx = static_cast<int>(std::distance(tabFilePaths.begin(), it));
            editorTabs->SetActiveTab(idx);
        }
        activeFilePath = filePath;
        return;
    }

    std::ifstream in(filePath);
    std::stringstream ss; ss << in.rdbuf();
    const std::string content = ss.str();

    auto editor = std::make_shared<UltraCanvasTextArea>("editor_" + p.filename().string(),
                                                        0, 0, 600, 400);
    editor->SetText(content);
    editor->SetBackgroundColor(currentTheme.editorBackground);
    editor->SetHighlightCurrentLine(true);
    editor->SetTextColor(currentTheme.textColor);
    editor->SetShowLineNumbers(true);
    // Syntax highlighting is always on for the code editor; the tokenizer
    // auto-detects the language by filename and falls back to plain text
    // when the extension is unknown.
    editor->SetProgrammingLanguageByFilename(p.filename().string());
    editor->SetHighlightSyntax(true);
    // Mirror caret position into the status bar (1-based for display).
    editor->SetOnCursorPositionChanged([this](const LineColumnIndex& pos) {
        SetCursorPosition(pos.lineIndex + 1, pos.columnIndex + 1);
    });

    if (editorTabs) {
        editorTabs->AddTab(p.filename().string(), editor);
        tabFilePaths.push_back(filePath);
        editorTabs->SetActiveTab(editorTabs->GetTabCount() - 1);
    }

    EditorTabInfo info;
    info.filePath = filePath;
    info.fileName = p.filename().string();
    info.editor   = editor;
    openEditors[filePath] = info;
    activeFilePath = filePath;

    if (onFileOpened) onFileOpened(filePath);
}

static void SaveEditorToDisk(const std::string& path,
                             UltraCanvasTextArea* editor) {
    if (!editor || path.empty()) return;
    std::ofstream out(path);
    out << editor->GetText();
}

void UCCoderBoxApplication::SaveCurrentFile() {
    if (activeFilePath.empty()) return;
    auto it = openEditors.find(activeFilePath);
    if (it == openEditors.end() || !it->second.editor) return;
    SaveEditorToDisk(activeFilePath, it->second.editor.get());
    SetStatus("Saved: " + activeFilePath);
}

void UCCoderBoxApplication::SaveAllFiles() {
    int saved = 0;
    for (auto& [path, info] : openEditors) {
        if (!info.editor) continue;
        SaveEditorToDisk(path, info.editor.get());
        ++saved;
    }
    SetStatus("Saved " + std::to_string(saved) + " file(s)");
}

// ===== OUTPUT CONSOLE =====
void UCCoderBoxApplication::WriteBuildOutput(const std::string& text) {
    if (!buildOutput) return;
    buildOutput->InsertText(text);
}

void UCCoderBoxApplication::WriteError(const std::string& filePath, int line, int column, const std::string& message) {
    if (!errorsOutput) return;
    std::ostringstream s;
    s << filePath << ":" << line << ":" << column << ": error: " << message << "\n";
    errorsOutput->SetText(errorsOutput->GetText() + s.str());
    SetActiveOutputTab(OutputTabType::Errors);
}

void UCCoderBoxApplication::WriteWarning(const std::string& filePath, int line, int column, const std::string& message) {
    if (!warningsOutput) return;
    std::ostringstream s;
    s << filePath << ":" << line << ":" << column << ": warning: " << message << "\n";
    warningsOutput->InsertText(s.str());
}

void UCCoderBoxApplication::WriteApplicationOutput(const std::string& text) {
    if (!applicationOutput) return;
    applicationOutput->InsertText(text);
}

void UCCoderBoxApplication::ClearOutput() {
    if (buildOutput) buildOutput->Clear();
    if (errorsOutput) errorsOutput->Clear();
    if (warningsOutput) warningsOutput->Clear();
    if (messagesOutput) messagesOutput->Clear();
    if (applicationOutput) applicationOutput->Clear();
    if (debugTabOutput) debugTabOutput->Clear();
}

void UCCoderBoxApplication::SetActiveOutputTab(OutputTabType type) {
    if (outputConsole) outputConsole->SetActiveTab(static_cast<int>(type));
}

// ===== STATUS BAR =====
void UCCoderBoxApplication::SetStatus(const std::string& message) {
    if (statusLabel) statusLabel->SetText(message);
}

void UCCoderBoxApplication::SetCursorPosition(int line, int column) {
    if (!positionLabel) return;
    std::ostringstream s; s << "Ln " << line << ", Col " << column;
    positionLabel->SetText(s.str());
}

void UCCoderBoxApplication::SetErrorCounts(int errors, int warnings) {
    if (!errorCountLabel) return;
    std::ostringstream s; s << errors << " errors, " << warnings << " warnings";
    errorCountLabel->SetText(s.str());
}

// ===== THEME =====
// ===== CROSS-THREAD UI MARSHALING =====
void UCCoderBoxApplication::PostToUIThread(std::function<void()> task) {
    if (!task) return;
    {
        std::lock_guard<std::mutex> lk(uiTaskMutex);
        uiTaskQueue.push_back(std::move(task));
    }
    // PushEvent is thread-safe and calls WakeUpEventLoop() internally,
    // breaking the X11 select/poll so DrainUITasks fires promptly.
    UCEvent wake{};
    wake.type = UCEventType::Custom;
    app.PushEvent(wake);
}

void UCCoderBoxApplication::DrainUITasks() {
    std::vector<std::function<void()>> local;
    {
        std::lock_guard<std::mutex> lk(uiTaskMutex);
        if (uiTaskQueue.empty()) return;
        local.swap(uiTaskQueue);
    }
    for (auto& t : local) t();
}

void UCCoderBoxApplication::ApplyTheme(const CoderBoxTheme& theme) {
    currentTheme = theme;
    if (mainWindow) mainWindow->SetBackgroundColor(theme.windowBackground);
}

// ===== COMMANDS =====
void UCCoderBoxApplication::DispatchCommand(CoderBoxCommand cmd) {
    // UI-side handling first
    switch (cmd) {
        case CoderBoxCommand::FileOpenProject: {
            std::string folder = UltraCanvasNativeDialogs::SelectFolder("Open Folder", "", mainWindow.get());
            if (!folder.empty()) {
                // If the folder has a CMakeLists.txt, hand it to the business
                // layer as a CMake import; otherwise just open it as a folder
                fs::path cmakeFile = fs::path(folder) / "CMakeLists.txt";
                if (fs::is_regular_file(cmakeFile)) {
                    CoderBox::Instance().ImportCMakeProject(cmakeFile.string());
                }
                OpenProject(folder);
                SetStatus("Opened: " + folder);
            }
            return;
        }
        case CoderBoxCommand::FileOpen: {
            std::string file = UltraCanvasNativeDialogs::OpenFile("Open File", {}, "", mainWindow.get());
            if (!file.empty()) OpenFile(file);
            return;
        }
        case CoderBoxCommand::FileSave:
            SaveCurrentFile();
            return;
        case CoderBoxCommand::FileSaveAll:
            SaveAllFiles();
            return;
        case CoderBoxCommand::FileExit:
            app.RequestExit();
            return;
        default:
            break;
    }

    if (onCommand) onCommand(cmd);
}

std::string UCCoderBoxApplication::DetectLanguageFromPath(const std::string& path) const {
    fs::path p(path);
    const std::string ext = p.extension().string();
    if (ext == ".c") return "C";
    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".h" || ext == ".hpp") return "C++";
    if (ext == ".pas" || ext == ".pp" || ext == ".lpr") return "Pascal";
    if (ext == ".py") return "Python";
    if (ext == ".rs") return "Rust";
    if (ext == ".go") return "Go";
    if (ext == ".java") return "Java";
    if (ext == ".cs") return "C#";
    if (ext == ".lua") return "Lua";
    return "Plain";
}

// ===== CLICK-TO-NAVIGATE =====
bool UCCoderBoxApplication::ParseErrorLocation(const std::string& line,
                                                std::string& file,
                                                int& ln, int& col) const {
    // GCC / clang: "path/to/file.cpp:12:34: error: ..."
    static const std::regex gccRe(R"(^([^:\s][^:]*):(\d+)(?::(\d+))?:)");
    // FreePascal: "path/to/file.pas(12,34) Error: ..."
    static const std::regex fpcRe(R"(^([^\(\s][^\(]*)\((\d+),(\d+)\))");
    std::smatch m;
    if (std::regex_search(line, m, gccRe)) {
        file = m[1].str();
        ln   = std::stoi(m[2].str());
        col  = m[3].matched ? std::stoi(m[3].str()) : 1;
        return true;
    }
    if (std::regex_search(line, m, fpcRe)) {
        file = m[1].str();
        ln   = std::stoi(m[2].str());
        col  = std::stoi(m[3].str());
        return true;
    }
    return false;
}

void UCCoderBoxApplication::NavigateToLocation(const std::string& file, int ln, int col) {
    fs::path p(file);
    if (!p.is_absolute() && !projectRootPath.empty()) {
        p = fs::path(projectRootPath) / p;
    }
    std::string abs = p.string();

    OpenFile(abs);   // activates existing tab, or opens fresh

    auto it = openEditors.find(abs);
    if (it == openEditors.end() || !it->second.editor) return;
    auto& e = it->second.editor;
    e->GoToLine(ln);
    e->SetCursorPosition(LineColumnIndex{ln - 1, std::max(0, col - 1)});
    e->EnsureCursorVisible();
}

// ===== FACTORY =====
std::shared_ptr<UCCoderBoxApplication> CreateCoderBox(const CoderBoxConfiguration& config) {
    auto app = std::make_shared<UCCoderBoxApplication>();
    if (!app->Initialize(config)) return nullptr;
    return app;
}

} // namespace CoderBox
} // namespace UltraCanvas
