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
    SaveSession();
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
    menuBar = UltraCanvas::CreateMenuBar("menubar");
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

    auto cmd = [this](CoderBoxCommand c) { return [this, c] { DispatchCommand(c); }; };

    toolbar = UltraCanvasToolbarBuilder("toolbar")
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
        .AddButton("find",   "Find",        NormalizePath(GetResourcesDir() + "media/icons/search.svg"), cmd(CoderBoxCommand::EditFindInEditor))
        .Build();

    mainWindow->AddChild(toolbar);
}

// ===== LAYOUT =====
void UCCoderBoxApplication::CreateLayout() {
    if (!mainWindow) return;

    using namespace CSSLayout;

    // ----- Window root: vertical flex column -----
    // menubar (0) / toolbar (1) / split area (2, grows) / status bar (3).
    // The CSS engine re-arranges these on every window resize, so no absolute
    // coordinates are needed anywhere below.
    mainWindow->layout.SetFlexColumn().SetFlexGap(0)
        .SetFlexAlignItems(AlignItems::Stretch);

    if (menuBar) {
        menuBar->layoutItem.SetFlexGrow(0).SetFlexShrink(0).SetFlexOrder(0)
            .SetAlignSelf(AlignSelf::Stretch);
    }
    if (toolbar) {
        toolbar->layoutItem.SetFlexGrow(0).SetFlexShrink(0).SetFlexOrder(1)
            .SetAlignSelf(AlignSelf::Stretch);
    }

    // ----- Horizontal split: tree (left) | editor area (right) -----
    // Built without coordinates so it is an in-flow flex child that grows to
    // fill the space between the toolbar and the status bar.
    mainHorizontalSplit = std::make_shared<UltraCanvasSplitPane>(
        "main_hsplit", SplitOrientation::Horizontal);
    mainHorizontalSplit->layoutItem.SetFlexGrow(1).SetFlexShrink(1).SetFlexOrder(2)
        .SetAlignSelf(AlignSelf::Stretch);

    auto leftPane  = mainHorizontalSplit->AddPane(0.25);
    auto rightPane = mainHorizontalSplit->AddPane(0.75);
    mainHorizontalSplit->SetPaneMinSize(0, 150);
    mainHorizontalSplit->SetPaneMinSize(1, 300);

    // Project tree fills the left pane
    projectTree = std::make_shared<UltraCanvasTreeView>("project_tree");
    projectTree->SetBackgroundColor(currentTheme.panelBackground);
    projectTree->SetTextColor(currentTheme.textColor);
    projectTree->SetRootNode(TreeNodeData("__root__", "Explorer"));
    projectTree->onNodeDoubleClicked = [this](TreeNode* node) {
        if (!node || !node->data.userData) return;
        const std::string* path = static_cast<std::string*>(node->data.userData);
        OpenFile(*path);
    };
    leftPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    projectTree->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    leftPane->AddChild(projectTree);

    // ----- Vertical split inside the right pane: editor tabs (top) | output (bottom) -----
    editorVerticalSplit = std::make_shared<UltraCanvasSplitPane>(
        "editor_vsplit", SplitOrientation::Vertical);
    auto editorPane = editorVerticalSplit->AddPane(0.65);
    auto outputPane = editorVerticalSplit->AddPane(0.35);
    editorVerticalSplit->SetPaneMinSize(0, 120);
    editorVerticalSplit->SetPaneMinSize(1, 80);

    editorTabs = std::make_shared<UltraCanvasTabbedContainer>("editor_tabs");
    editorTabs->SetBackgroundColor(currentTheme.editorBackground);
    // Show the X close button on every editor tab. Output console tabs stay
    // non-closable (default NoClose).
    editorTabs->SetCloseMode(TabCloseMode::Closable);
    // Keep activeFilePath in sync with the visible tab so Save targets the
    // right file.
    editorTabs->onTabChange = [this](int /*oldIdx*/, int newIdx) {
        if (newIdx < 0 || newIdx >= (int)tabFilePaths.size()) {
            activeFilePath.clear();
            SaveSession();
            return;
        }
        activeFilePath = tabFilePaths[newIdx];
        SaveSession();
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
        SaveSession();
        return true;
    };
    editorPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);

    // Host = flex column [ searchBar (order 0, hidden) | editorTabs (order 1, grows) ].
    // The TabbedContainer cannot host the bar (its Render paints only the active
    // tab), so the bar lives here as a sibling above the tabs. Showing/hiding it via
    // display=Block/NoDisplay lets the flex engine shift editorTabs down/up.
    editorHost = std::make_shared<UltraCanvasContainer>("editor_host");
    editorHost->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    editorHost->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    editorTabs->layoutItem.SetFlexGrow(1).SetFlexShrink(1).SetFlexOrder(1)
        .SetAlignSelf(AlignSelf::Stretch);
    editorHost->AddChild(editorTabs);
    editorPane->AddChild(editorHost);

    outputConsole = std::make_shared<UltraCanvasTabbedContainer>("output_console");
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

    outputPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);

    outputHost = std::make_shared<UltraCanvasContainer>("output_host");
    outputHost->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    outputHost->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    outputConsole->layoutItem.SetFlexGrow(1).SetFlexShrink(1).SetFlexOrder(1)
        .SetAlignSelf(AlignSelf::Stretch);
    outputHost->AddChild(outputConsole);
    outputPane->AddChild(outputHost);

    // Right pane hosts the vertical split, stretched to fill.
    rightPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    editorVerticalSplit->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    rightPane->AddChild(editorVerticalSplit);

    mainWindow->AddChild(mainHorizontalSplit);

    // ----- Status bar: flex row [status (grows) | position | errors] -----
    statusBarContainer = std::make_shared<UltraCanvasContainer>("statusbar");
    statusBarContainer->layout.SetFlexRow().SetFlexGap(8)
        .SetFlexAlignItems(AlignItems::Center);
    statusBarContainer->SetBackgroundColor(currentTheme.statusBarBackground);
    statusBarContainer->layoutItem.SetFlexGrow(0).SetFlexShrink(0).SetFlexOrder(3)
        .SetAlignSelf(AlignSelf::Stretch);
    statusBarContainer->SetPadding(3,7,3,7);

    statusLabel = std::make_shared<UltraCanvasLabel>("status_label");
    statusLabel->SetText("Ready");
    statusLabel->SetBackgroundColor(currentTheme.statusBarBackground);
    statusLabel->SetTextColor(currentTheme.activeTextColor);
    statusLabel->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Center);
    statusBarContainer->AddChild(statusLabel);

    positionLabel = std::make_shared<UltraCanvasLabel>("status_pos");
    positionLabel->SetText("Ln 1, Col 1");
    positionLabel->SetBackgroundColor(currentTheme.statusBarBackground);
    positionLabel->SetTextColor(currentTheme.activeTextColor);
    positionLabel->layoutItem.SetFlexShrink(0).SetAlignSelf(AlignSelf::Center);
    statusBarContainer->AddChild(positionLabel);

    errorCountLabel = std::make_shared<UltraCanvasLabel>("status_errs");
    errorCountLabel->SetText("0 errors, 0 warnings");
    errorCountLabel->SetBackgroundColor(currentTheme.statusBarBackground);
    errorCountLabel->SetTextColor(currentTheme.activeTextColor);
    errorCountLabel->layoutItem.SetFlexShrink(0).SetAlignSelf(AlignSelf::Center);
    statusBarContainer->AddChild(errorCountLabel);

    mainWindow->AddChild(statusBarContainer);

    // Find/Replace: load persisted history, then build the two overlay bars — the
    // main editor bar (Find+Replace over editorTabs) and the output bar (Find only
    // over the read-only outputConsole). Each is added to its host AFTER the tabbed
    // container so it paints over the reserved content-top gap. Both start hidden.
    LoadSearchHistory();
    editorSearchBar = BuildSearchBar("editor_searchbar", editorTabs,    /*allowReplace*/true);
    outputSearchBar = BuildSearchBar("output_searchbar", outputConsole, /*allowReplace*/false);
    editorSearchBar->SetSearchHistory(searchHistory);  editorSearchBar->SetReplaceHistory(replaceHistory);
    outputSearchBar->SetSearchHistory(searchHistory);  outputSearchBar->SetReplaceHistory(replaceHistory);
    editorHost->AddChild(editorSearchBar);
    outputHost->AddChild(outputSearchBar);

    mainWindow->InvalidateLayout();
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
    SaveSession();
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
    // Detect user edits — flip the tab marker to "modified" (red). Installed
    // *after* SetText above so the initial load doesn't trip it.
    editor->SetOnTextChanged([this, filePath](const std::string&) {
        MarkFileModified(filePath);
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

    // Initial visuals: green Saved dot + full-path tooltip.
    RefreshTabVisuals(filePath);

    if (onFileOpened) onFileOpened(filePath);
    SaveSession();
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
    MarkFileSaved(activeFilePath);
    SetStatus("Saved: " + activeFilePath);
}

void UCCoderBoxApplication::SaveAllFiles() {
    int saved = 0;
    // Snapshot the paths first — MarkFileSaved mutates entries while
    // refreshing visuals, and ranged-for over a std::map mutated by
    // value-edits is fine, but we want stable iteration regardless.
    std::vector<std::string> paths;
    paths.reserve(openEditors.size());
    for (const auto& [path, info] : openEditors) {
        if (info.editor) paths.push_back(path);
    }
    for (const auto& path : paths) {
        auto it = openEditors.find(path);
        if (it == openEditors.end() || !it->second.editor) continue;
        SaveEditorToDisk(path, it->second.editor.get());
        MarkFileSaved(path);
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
        case CoderBoxCommand::EditFindInEditor:
            // Toolbar Find button — always the main editor bar, regardless of focus.
            ShowSearchBar(editorSearchBar, editorTabs, SearchBarMode::Find);
            return;
        case CoderBoxCommand::EditFind: {
            // Menu "Find..." / Ctrl+F — focus-aware: the output console (read-only)
            // gets the output bar; everything else gets the editor bar.
            UltraCanvasUIElement* focused =
                mainWindow ? mainWindow->GetFocusedElement() : nullptr;
            bool outputFocused = focused &&
                (focused == buildOutput.get()       ||
                 focused == errorsOutput.get()      ||
                 focused == warningsOutput.get()    ||
                 focused == messagesOutput.get()    ||
                 focused == applicationOutput.get() ||
                 focused == debugTabOutput.get());
            if (outputFocused)
                ShowSearchBar(outputSearchBar, outputConsole, SearchBarMode::Find);
            else
                ShowSearchBar(editorSearchBar, editorTabs, SearchBarMode::Find);
            return;
        }
        case CoderBoxCommand::EditReplace:
            // Replace always targets the editor (output console is read-only).
            ShowSearchBar(editorSearchBar, editorTabs, SearchBarMode::Replace);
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

// ===== PER-TAB STATE VISUALS =====
// Mirrors Texter's FormatFullTabTooltip / UpdateTabBadge: each editor tab
// shows its full path + state in a tooltip, and a small marker dot whose
// colour reflects whether the file is Saved (green), Unsaved (red) or a
// brand-new buffer (orange).

int UCCoderBoxApplication::IndexOfTab(const std::string& filePath) const {
    auto it = std::find(tabFilePaths.begin(), tabFilePaths.end(), filePath);
    return (it == tabFilePaths.end())
        ? -1
        : static_cast<int>(std::distance(tabFilePaths.begin(), it));
}

std::string UCCoderBoxApplication::FormatTabTooltip(const std::string& filePath) const {
    auto it = openEditors.find(filePath);
    if (it == openEditors.end()) return filePath;
    const auto& info = it->second;

    // Pango-markup state line (same wording as Texter).
    std::string out;
    if (info.isNew)            out = "<span weight=\"900\">Never saved</span>";
    else if (info.isModified)  out = "<span weight=\"900\">Unsaved</span>";
    else if (info.isSaved)     out = "<span>Saved</span>";

    if (!filePath.empty()) {
        if (!out.empty()) out += "\n";
        out += filePath;
    } else {
        out += info.fileName;
    }
    return out;
}

void UCCoderBoxApplication::UpdateTabBadge(const std::string& filePath) {
    int idx = IndexOfTab(filePath);
    if (idx < 0 || !editorTabs) return;
    auto it = openEditors.find(filePath);
    if (it == openEditors.end()) return;
    const auto& info = it->second;

    bool show = true;
    if (info.isNew)            editorTabs->SetTabMarkerColor(idx, Color(255, 165,   0, 255)); // orange
    else if (info.isModified)  editorTabs->SetTabMarkerColor(idx, Color(195,  30,   3, 255)); // red
    else if (info.isSaved)     editorTabs->SetTabMarkerColor(idx, Color( 40, 167,  69, 255)); // green
    else                       show = false;
    editorTabs->SetTabShowMarker(idx, show);
}

void UCCoderBoxApplication::RefreshTabVisuals(const std::string& filePath) {
    int idx = IndexOfTab(filePath);
    if (idx < 0 || !editorTabs) return;
    editorTabs->SetTabTooltip(idx, FormatTabTooltip(filePath));
    UpdateTabBadge(filePath);
}

void UCCoderBoxApplication::MarkFileModified(const std::string& filePath) {
    auto it = openEditors.find(filePath);
    if (it == openEditors.end()) return;
    if (it->second.isModified) return;     // already red — no-op
    it->second.isModified = true;
    it->second.isSaved    = false;
    RefreshTabVisuals(filePath);
}

void UCCoderBoxApplication::MarkFileSaved(const std::string& filePath) {
    auto it = openEditors.find(filePath);
    if (it == openEditors.end()) return;
    it->second.isModified = false;
    it->second.isSaved    = true;
    it->second.isNew      = false;
    RefreshTabVisuals(filePath);
}

// ===== FIND / REPLACE SEARCH BARS =====
// Two independent overlay bars, each fixed to its own host: the main editor bar
// (Find+Replace over editorTabs) and the output bar (Find only over the read-only
// outputConsole). Each bar's callbacks resolve its container's active TextArea
// live, so switching tabs within that container retargets automatically. Both
// bars share one persisted history (see SyncHistoryFrom).

std::shared_ptr<UltraCanvasTextArea> UCCoderBoxApplication::ActiveTextAreaOf(
        const std::shared_ptr<UltraCanvasTabbedContainer>& tabs) const {
    if (!tabs) return nullptr;
    int idx = tabs->GetActiveTab();
    if (idx < 0) return nullptr;
    return std::dynamic_pointer_cast<UltraCanvasTextArea>(tabs->GetTabContent(idx));
}

void UCCoderBoxApplication::RefreshMatchCount(
        UltraCanvasSearchBar* bar,
        const std::shared_ptr<UltraCanvasTabbedContainer>& tabs) {
    if (!bar) return;
    auto ta = ActiveTextAreaOf(tabs);
    const std::string text = bar->GetSearchText();
    if (!ta || text.empty()) { bar->UpdateMatchCount(0, 0); return; }
    bool cs = bar->IsCaseSensitive();
    int total   = ta->CountMatches(text, cs);
    int current = ta->GetCurrentMatchIndex(text, cs);   // 1-based, 0 = none
    bar->UpdateMatchCount(current, total);
}

// Pull the latest history out of the bar that just changed, mirror it into the
// other bar so both stay in sync, and persist.
void UCCoderBoxApplication::SyncHistoryFrom(UltraCanvasSearchBar* source) {
    if (!source) return;
    searchHistory  = source->GetSearchHistory();
    replaceHistory = source->GetReplaceHistory();
    if (editorSearchBar && editorSearchBar.get() != source) {
        editorSearchBar->SetSearchHistory(searchHistory);
        editorSearchBar->SetReplaceHistory(replaceHistory);
    }
    if (outputSearchBar && outputSearchBar.get() != source) {
        outputSearchBar->SetSearchHistory(searchHistory);
        outputSearchBar->SetReplaceHistory(replaceHistory);
    }
    SaveSearchHistory();
}

std::shared_ptr<UltraCanvasSearchBar> UCCoderBoxApplication::BuildSearchBar(
        const std::string& id,
        std::shared_ptr<UltraCanvasTabbedContainer> tabs,
        bool allowReplace) {
    auto bar = std::make_shared<UltraCanvasSearchBar>(id);
    bar->Initialize();
    UltraCanvasSearchBar* self = bar.get();   // raw: lambdas owned by bar, no cycle

    bar->onFindNext = [this, self, tabs](const std::string& text, bool cs, bool /*ww*/) {
        auto ta = ActiveTextAreaOf(tabs);
        if (!ta) return;
        ta->SetTextToFind(text, cs);
        ta->HighlightMatches(text);
        ta->FindNext();
        RefreshMatchCount(self, tabs);
    };
    bar->onFindPrevious = [this, self, tabs](const std::string& text, bool cs, bool /*ww*/) {
        auto ta = ActiveTextAreaOf(tabs);
        if (!ta) return;
        ta->SetTextToFind(text, cs);
        ta->HighlightMatches(text);
        ta->FindPrevious();
        RefreshMatchCount(self, tabs);
    };
    bar->onFindFirst = [this, self, tabs](const std::string& text, bool cs, bool /*ww*/) {
        auto ta = ActiveTextAreaOf(tabs);
        if (!ta) return;
        ta->SetTextToFind(text, cs);
        ta->HighlightMatches(text);
        ta->FindFirst();
        RefreshMatchCount(self, tabs);
    };
    // Live/refine search: anchor to the caret captured in ShowSearchBar, select the
    // first match at/after it without advancing as the user keeps typing.
    bar->onIncrementalFind = [this, self, tabs](const std::string& text, bool cs, bool /*ww*/) {
        auto ta = ActiveTextAreaOf(tabs);
        if (!ta) return;
        ta->HighlightMatches(text);
        ta->IncrementalFind(text, cs);
        RefreshMatchCount(self, tabs);
    };
    // Re-anchor when the search input regains focus, so resuming typing after the
    // user moved the caret in the text content searches from the new position.
    bar->onSearchInputFocused = [this, tabs]() {
        if (auto ta = ActiveTextAreaOf(tabs)) ta->BeginIncrementalSearch();
    };
    if (allowReplace) {
        bar->onReplace = [this, self, tabs](const std::string& find, const std::string& replace,
                                            bool cs, bool /*ww*/) {
            auto ta = ActiveTextAreaOf(tabs);
            if (!ta || ta->IsReadOnly()) return;
            ta->SetTextToFind(find, cs);
            ta->ReplaceText(find, replace, false);
            ta->HighlightMatches(find);
            MarkFileModified(activeFilePath);
            RefreshMatchCount(self, tabs);
        };
        bar->onReplaceAll = [this, self, tabs](const std::string& find, const std::string& replace,
                                               bool cs, bool /*ww*/) {
            auto ta = ActiveTextAreaOf(tabs);
            if (!ta || ta->IsReadOnly()) return;
            ta->SetTextToFind(find, cs);
            ta->ReplaceText(find, replace, true);
            ta->HighlightMatches(find);
            MarkFileModified(activeFilePath);
            RefreshMatchCount(self, tabs);
        };
    }
    bar->onSearchTextChanged = [this, self, tabs](const std::string& text) {
        if (text.empty()) {
            if (auto ta = ActiveTextAreaOf(tabs)) ta->ClearHighlights();
            self->UpdateMatchCount(0, 0);
        }
    };
    bar->onHistoryChanged = [this, self]() { SyncHistoryFrom(self); };
    bar->onClose = [this, self, tabs]() {
        SyncHistoryFrom(self);
        HideSearchBar(self == editorSearchBar.get() ? editorSearchBar : outputSearchBar, tabs);
    };

    // Absolute overlay inside the target's content area (below the tab strip,
    // above the TextArea). Exact insets/size are applied per show in ShowSearchBar.
    bar->layoutItem.SetPositionType(CSSLayout::PositionType::AbsoluteUI);
    bar->SetVisible(false);
    bar->layout.display = CSSLayout::DisplayType::NoDisplay;
    return bar;
}

void UCCoderBoxApplication::ShowSearchBar(
        const std::shared_ptr<UltraCanvasSearchBar>& bar,
        const std::shared_ptr<UltraCanvasTabbedContainer>& tabs,
        SearchBarMode mode) {
    if (!bar || !tabs) return;

    // Refresh the bar's history from the shared store before showing.
    bar->SetSearchHistory(searchHistory);
    bar->SetReplaceHistory(replaceHistory);

    bar->SetMode(mode);

    // Full-width overlay flush under the tab strip; reserve the height in the
    // tabbed container so the active TextArea shifts down by the bar height.
    const int barH = bar->GetBarHeight();          // 32 Find / 66 Replace
    const int tabH = tabs->GetTabHeight();         // tab strip height (32)
    bar->layoutItem.SetPositionType(CSSLayout::PositionType::AbsoluteUI);
    bar->layoutItem.SetPositionInsets({
        CSSLayout::Dimension::Px((float)tabH),   // top
        CSSLayout::Dimension::Px(0.f),           // right
        CSSLayout::Dimension::Auto(),            // bottom
        CSSLayout::Dimension::Px(0.f) });        // left
    bar->size.width  = CSSLayout::Dimension::Auto();        // stretched by left+right
    bar->size.height = CSSLayout::Dimension::Px((float)barH);
    tabs->SetContentTopPadding(barH);

    bar->layout.display = CSSLayout::DisplayType::Block;
    bar->SetVisible(true);

    if (configuration.darkTheme) bar->ApplyDarkTheme();
    else                         bar->ApplyLightTheme();

    // Capture the caret as the incremental-search anchor (before any pre-fill
    // triggers a live search), then pre-fill from a single-line selection.
    if (auto ta = ActiveTextAreaOf(tabs)) {
        ta->BeginIncrementalSearch();
        if (ta->HasSelection()) {
            std::string sel = ta->GetSelectedText();
            if (!sel.empty() && sel.find('\n') == std::string::npos)
                bar->SetSearchText(sel);
        }
    }

    bar->FocusSearchInput();
    if (mainWindow) mainWindow->InvalidateLayout();
}

void UCCoderBoxApplication::HideSearchBar(
        const std::shared_ptr<UltraCanvasSearchBar>& bar,
        const std::shared_ptr<UltraCanvasTabbedContainer>& tabs) {
    if (!bar) return;
    bar->SetVisible(false);
    bar->layout.display = CSSLayout::DisplayType::NoDisplay;

    // Release the reserved gap so the TextArea reclaims the full content area.
    if (tabs) tabs->SetContentTopPadding(0);

    if (auto ta = ActiveTextAreaOf(tabs)) {
        ta->ClearHighlights();
        ta->SetFocus(true);
    }
    if (mainWindow) mainWindow->InvalidateLayout();
}

// ----- Search/replace history persistence (~/.config/coderbox/search_history.txt) -----

std::string UCCoderBoxApplication::GetSearchHistoryFilePath() const {
#ifdef _WIN32
    const char* appData = std::getenv("APPDATA");
    std::string dir = appData ? std::string(appData) + "\\CoderBox"
                              : std::string(".");
#else
    const char* home = std::getenv("HOME");
    std::string dir = home ? std::string(home) + "/.config/coderbox"
                           : std::string(".");
#endif
    std::error_code ec;
    fs::create_directories(dir, ec);   // best-effort
    return dir + "/search_history.txt";
}

void UCCoderBoxApplication::SaveSearchHistory() {
    std::ofstream out(GetSearchHistoryFilePath());
    if (!out) return;
    out << "[find]\n";
    for (const auto& s : searchHistory)  out << s << "\n";
    out << "[replace]\n";
    for (const auto& s : replaceHistory) out << s << "\n";
}

void UCCoderBoxApplication::LoadSearchHistory() {
    searchHistory.clear();
    replaceHistory.clear();
    std::ifstream in(GetSearchHistoryFilePath());
    if (!in) return;
    std::string line, section;
    while (std::getline(in, line)) {
        if (line == "[find]")    { section = "find";    continue; }
        if (line == "[replace]") { section = "replace"; continue; }
        if (line.empty()) continue;
        if (section == "find")         searchHistory.push_back(line);
        else if (section == "replace") replaceHistory.push_back(line);
    }
}

// ===== SESSION PERSISTENCE =====
// Last opened folder + ordered list of open editor tabs + active tab index,
// written to ~/.config/coderbox/session.json on every state change and on
// shutdown. Restored at startup when no CLI path was given.

std::string UCCoderBoxApplication::GetSessionFilePath() const {
#ifdef _WIN32
    const char* appData = std::getenv("APPDATA");
    std::string dir = appData ? std::string(appData) + "\\CoderBox"
                              : std::string(".");
#else
    const char* home = std::getenv("HOME");
    std::string dir = home ? std::string(home) + "/.config/coderbox"
                           : std::string(".");
#endif
    std::error_code ec;
    fs::create_directories(dir, ec);  // best-effort
    return dir + "/session.json";
}

void UCCoderBoxApplication::SaveSession() {
    if (sessionRestoring) return;

    std::ofstream f(GetSessionFilePath());
    if (!f) return;

    auto esc = [](const std::string& s) {
        std::string out;
        out.reserve(s.size() + 8);
        for (char c : s) {
            switch (c) {
                case '\\': out += "\\\\"; break;
                case '"':  out += "\\\""; break;
                case '\n': out += "\\n";  break;
                case '\r': out += "\\r";  break;
                case '\t': out += "\\t";  break;
                default:   out += c;      break;
            }
        }
        return out;
    };

    int activeIdx = editorTabs ? editorTabs->GetActiveTab() : -1;

    f << "{\n";
    f << "  \"projectRoot\": \"" << esc(projectRootPath) << "\",\n";
    f << "  \"openFiles\": [";
    for (size_t i = 0; i < tabFilePaths.size(); ++i) {
        if (i) f << ", ";
        f << "\"" << esc(tabFilePaths[i]) << "\"";
    }
    f << "],\n";
    f << "  \"activeTabIndex\": " << activeIdx << "\n";
    f << "}\n";
}

bool UCCoderBoxApplication::LoadSession() {
    std::ifstream f(GetSessionFilePath());
    if (!f) return false;

    std::stringstream ss; ss << f.rdbuf();
    const std::string blob = ss.str();
    if (blob.empty()) return false;

    auto unesc = [](const std::string& s) {
        std::string out; out.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                char n = s[++i];
                switch (n) {
                    case 'n':  out += '\n'; break;
                    case 'r':  out += '\r'; break;
                    case 't':  out += '\t'; break;
                    case '"':  out += '"';  break;
                    case '\\': out += '\\'; break;
                    default:   out += n;    break;
                }
            } else {
                out += s[i];
            }
        }
        return out;
    };

    // Tiny tolerant extractor: finds "key" : "value" (string) or "key" : N (int)
    // or "key" : [ "a", "b" ] (string array). Reads until matching quote/bracket;
    // tolerant of whitespace and missing fields.
    auto findKey = [&](const std::string& key) -> size_t {
        std::string needle = "\"" + key + "\"";
        size_t p = blob.find(needle);
        if (p == std::string::npos) return std::string::npos;
        size_t c = blob.find(':', p + needle.size());
        if (c == std::string::npos) return std::string::npos;
        size_t v = c + 1;
        while (v < blob.size() && std::isspace((unsigned char)blob[v])) ++v;
        return v;
    };

    auto extractString = [&](const std::string& key, std::string& out) -> bool {
        size_t v = findKey(key);
        if (v == std::string::npos || v >= blob.size() || blob[v] != '"') return false;
        size_t end = v + 1;
        while (end < blob.size()) {
            if (blob[end] == '\\' && end + 1 < blob.size()) { end += 2; continue; }
            if (blob[end] == '"') break;
            ++end;
        }
        if (end >= blob.size()) return false;
        out = unesc(blob.substr(v + 1, end - v - 1));
        return true;
    };

    auto extractInt = [&](const std::string& key, int& out) -> bool {
        size_t v = findKey(key);
        if (v == std::string::npos) return false;
        try { out = std::stoi(blob.substr(v)); return true; }
        catch (...) { return false; }
    };

    auto extractStringArray = [&](const std::string& key, std::vector<std::string>& out) -> bool {
        size_t v = findKey(key);
        if (v == std::string::npos || v >= blob.size() || blob[v] != '[') return false;
        size_t end = blob.find(']', v);
        if (end == std::string::npos) return false;
        size_t i = v + 1;
        while (i < end) {
            while (i < end && blob[i] != '"') ++i;
            if (i >= end) break;
            size_t s = i + 1;
            while (s < end) {
                if (blob[s] == '\\' && s + 1 < end) { s += 2; continue; }
                if (blob[s] == '"') break;
                ++s;
            }
            if (s >= end) break;
            out.push_back(unesc(blob.substr(i + 1, s - i - 1)));
            i = s + 1;
        }
        return true;
    };

    std::string root;
    std::vector<std::string> files;
    int activeIdx = -1;
    extractString("projectRoot", root);
    extractStringArray("openFiles", files);
    extractInt("activeTabIndex", activeIdx);

    if (root.empty() || !fs::is_directory(root)) return false;

    sessionRestoring = true;

    // Mirror the File>Open Folder flow: if there's a CMakeLists, hand it to
    // the business layer so Build/Run work.
    fs::path cmakeFile = fs::path(root) / "CMakeLists.txt";
    if (fs::is_regular_file(cmakeFile)) {
        GetCoderBox().ImportCMakeProject(cmakeFile.string());
    }
    OpenProject(root);

    for (const auto& path : files) {
        if (fs::is_regular_file(path)) {
            OpenFile(path);
        }
    }

    if (editorTabs && activeIdx >= 0 && activeIdx < (int)tabFilePaths.size()) {
        editorTabs->SetActiveTab(activeIdx);
        activeFilePath = tabFilePaths[activeIdx];
    }

    sessionRestoring = false;
    return true;
}

// ===== FACTORY =====
std::shared_ptr<UCCoderBoxApplication> CreateCoderBox(const CoderBoxConfiguration& config) {
    auto app = std::make_shared<UCCoderBoxApplication>();
    if (!app->Initialize(config)) return nullptr;
    return app;
}

} // namespace CoderBox
} // namespace UltraCanvas
