// UI/UCCoderBox_Core.cpp
// CoderBox - UI shell implementation
#include "UCCoderBox_Core.h"
#include "UCCoderBoxTextArea.h"
#include "../Build/UCPathUtf8.h"
#include "../Build/UCProcess.h"
#include "UCConfigDialog.h"
#include "UCMarkupText.h"
#include "UltraCanvasEvent.h"   // UCEvent, UCKeys, UCEventType (for debug hotkeys)
#include "UltraCanvasNativeDialogs.h"
#include "../Project/UCCoderBoxProject.h"
#include "../CoderBox.h"
#ifdef CODERBOX_DEBUGGER_ENABLED
#include "UCDebugView.h"
#include "../Debug/Core/UCDebugManager.h"
#include "../Debug/DAP/UCDAPDebuggerPlugin.h"   // SplitCommandLine
#endif

#include <filesystem>
#include <fstream>
#include <sstream>
#include <iostream>
#include <regex>
#include <algorithm>
#include <set>

namespace fs = std::filesystem;

namespace UltraCanvas {
namespace CoderBox {

// Under a dark theme icons come from media/icons/dark/ when a copy is there
// (scripts/make_dark_icons.py makes them: the black line art redrawn in light
// grey, so it stays visible on dark menus and toolbars). Set from the theme
// (ApplyCoderBoxColors); the menus and toolbar icons are set again on a change.
static bool darkIcons = false;

// The keyboard shortcuts of the menu commands. The menus show these
// (KeysFor) and InstallMenuShortcuts makes them keys, so what a menu shows is
// what a key does. `focusedKeeps`: the focused text area or console handles
// the key itself (copy from the output, undo in the editor), so the window
// leaves it alone. Shift+F9 and, while debugging, F8 / Shift+F8 are taken
// first by the debugger's keys (InstallDebugHotkeys).
struct MenuShortcut {
    CoderBoxCommand command;
    const char* keys;
    bool focusedKeeps;
};

static const MenuShortcut kMenuShortcuts[] = {
    {CoderBoxCommand::FileNewFile,        "Ctrl+N",        false},
    {CoderBoxCommand::FileNewProject,     "Ctrl+Shift+N",  false},
    {CoderBoxCommand::FileOpen,           "Ctrl+O",        false},
    {CoderBoxCommand::FileOpenProject,    "Ctrl+K Ctrl+O", false},
    {CoderBoxCommand::FileSave,           "Ctrl+S",        false},
    {CoderBoxCommand::FileSaveAs,         "Ctrl+Shift+S",  false},
    {CoderBoxCommand::FileCloseFile,      "Ctrl+W",        false},
    {CoderBoxCommand::FileExit,           "Ctrl+Q",        false},
    {CoderBoxCommand::EditUndo,           "Ctrl+Z",        true},
    {CoderBoxCommand::EditRedo,           "Ctrl+Y",        true},
    {CoderBoxCommand::EditCut,            "Ctrl+X",        true},
    {CoderBoxCommand::EditCopy,           "Ctrl+C",        true},
    {CoderBoxCommand::EditPaste,          "Ctrl+V",        true},
    {CoderBoxCommand::EditFind,           "Ctrl+F",        false},
    {CoderBoxCommand::EditReplace,        "Ctrl+H",        false},
    {CoderBoxCommand::EditGoToLine,       "Ctrl+G",        false},
    {CoderBoxCommand::BuildBuild,         "Ctrl+B",        false},
    {CoderBoxCommand::BuildRebuild,       "Ctrl+Shift+B",  false},
    {CoderBoxCommand::BuildRun,           "Ctrl+F5",       false},
    {CoderBoxCommand::BuildDebug,         "Shift+F9",      false},
    {CoderBoxCommand::BuildStop,          "Shift+F5",      false},
    {CoderBoxCommand::BuildNextError,     "F8",            false},
    {CoderBoxCommand::BuildPreviousError, "Shift+F8",      false},
};

// The shortcut a menu shows for a command ("" for none).
static const char* KeysFor(CoderBoxCommand command) {
    for (const auto& s : kMenuShortcuts)
        if (s.command == command) return s.keys;
    return "";
}

// A key press spelt as the table spells it: "Ctrl+Shift+B", "F8"; "" for a
// key no shortcut uses.
static std::string KeysOf(const UCEvent& e) {
    std::string key;
    if (e.virtualKey >= UCKeys::A && e.virtualKey <= UCKeys::Z)
        key = std::string(1, static_cast<char>('A' + (e.virtualKey - UCKeys::A)));
    else if (e.virtualKey >= UCKeys::F1 && e.virtualKey <= UCKeys::F12)
        key = "F" + std::to_string(1 + (e.virtualKey - UCKeys::F1));
    else
        return "";
    if (e.alt || e.meta) return "";
    return std::string(e.ctrl ? "Ctrl+" : "") + (e.shift ? "Shift+" : "") + key;
}

// Full path of an icon under Resources/media/icons.
static std::string IconPath(const std::string& file) {
    if (darkIcons) {
        const std::string dark = NormalizePath(GetResourcesDir() + "media/icons/dark/" + file);
        std::error_code ec;
        if (fs::is_regular_file(fs::path(std::u8string(dark.begin(), dark.end())), ec)) return dark;
    }
    return NormalizePath(GetResourcesDir() + "media/icons/" + file);
}

// ===== CONSTRUCTION =====
UCCoderBoxApplication::UCCoderBoxApplication() = default;
UCCoderBoxApplication::~UCCoderBoxApplication() {
    if (themeHandlerId_) UltraCanvasTheme::RemoveChangeHandler(themeHandlerId_);
}

bool UCCoderBoxApplication::Initialize(const CoderBoxConfiguration& config) {
    configuration = config;

    // The look: the saved View > Theme choice, or this run's --light / --dark;
    // --highcontrast is the high-contrast look, dark unless --light.
    look_ = LookFromName(GetCoderBox().GetConfig().uiTheme);
    if (config.lookOverride == "light") look_ = CoderBoxLook::Light;
    else if (config.lookOverride == "dark") look_ = CoderBoxLook::Dark;
    highContrast_ = config.highContrast;
    if (highContrast_ && config.lookOverride.empty()) look_ = CoderBoxLook::Dark;

    // CoderBox's theme (UCCoderBoxTheme.h), built at start and on every change
    // of the desktop or of the look; every element follows it.
    app.SetThemePolicy(ThemePolicy::Own);
    app.SetThemeProvider([this](const HostAppearance& host) {
        return MakeCoderBoxTheme(look_, highContrast_, host);
    });
    UltraCanvasUIElement::SetFollowThemeByDefault(true);

    if (!app.Initialize("CoderBox")) {
        std::cerr << "CoderBox: failed to initialize UltraCanvas application\n";
        return false;
    }
    darkIcons = UltraCanvasTheme::Current().dark;   // the icons the window is built with

    // The toolbar's Undo / Redo grey out as the Edit menu's do. What they act
    // on changes with every edit, Undo, focus move and tab switch, so they
    // are checked once per pass of the loop rather than at each of those.
    app.RegisterEventLoopRunCallback([this] { RefreshUndoRedoButtons(); });

    CreateMainWindow();
    if (!mainWindow) {
        std::cerr << "CoderBox: failed to create main window\n";
        return false;
    }

    // Quitting - File > Exit, the window's close box, a signal - asks first
    // about untitled buffers with text, which would otherwise be lost.
    app.onApplicationExitRequest = [this] { return ConfirmUntitledBeforeExit(); };
    mainWindow->onWindowClosing = [this] { return ConfirmUntitledBeforeExit(); };

    CreateMenuBar();
    CreateToolbar();
    CreateLayout();
    ApplyViewSettings();

    // After the application's own handler, which re-styles every element.
    ApplyCoderBoxColors(UltraCanvasTheme::Current());
    themeHandlerId_ = UltraCanvasTheme::AddChangeHandler([this](const UltraCanvasTheme& theme) {
        ApplyCoderBoxColors(theme);
    });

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
#ifdef CODERBOX_DEBUGGER_ENABLED
    InstallDebugHotkeys();
#endif
    InstallMenuShortcuts();
}

// ===== MENU BAR =====
void UCCoderBoxApplication::CreateMenuBar() {
    if (!mainWindow) return;

    const int menuH = 28;
    menuBar = UltraCanvas::CreateMenuBar("menubar");
    menuBar->SetHeight(menuH);
    PopulateMenuBar();
    mainWindow->AddChild(menuBar);
}

// The menu bar's menus. Each is built as it opens, so what can't apply then
// is greyed out (CanRun), View's ticks are current and the icons are the
// look's; built again here when the look changes.
void UCCoderBoxApplication::PopulateMenuBar() {
    if (!menuBar) return;
    menuBar->Clear();

    // A command's entry: its shortcut from kMenuShortcuts, greyed out when it
    // can't apply. It runs once the menu has closed: a command that opens a
    // dialog would otherwise show it over the still-open menu.
    auto item = [this](const char* label, CoderBoxCommand c, const char* icon) {
        MenuItemData d = MenuItemData::ActionWithShortcut(label, KeysFor(c), IconPath(icon),
            [this, c]() { PostToUIThread([this, c] { DispatchCommand(c); }); });
        d.enabled = CanRun(c);
        return d;
    };
    // A part of the window that View shows or hides, ticked while it shows.
    auto viewToggle = [this](const char* label, const char* icon, CoderBoxCommand c) {
        MenuItemData d = MenuItemData::Checkbox(label, IsShown(c), [this, c](bool on) { SetShown(c, on); });
        d.iconPath = IconPath(icon);
        d.closesMenu = true;
        return d;
    };
    using C = CoderBoxCommand;

    menuBar->AddItem(MenuItemData::Submenu("File", [item]() -> std::vector<MenuItemData> { return {
        item("New File",         C::FileNewFile,       "add-document.svg"),
        item("New Project...",   C::FileNewProject,    "new-project.svg"),
        MenuItemData::Separator(),
        item("Open File...",     C::FileOpen,          "folder-open.svg"),
        item("Open Folder...",   C::FileOpenProject,   "folder-open.svg"),
        MenuItemData::Separator(),
        item("Save",             C::FileSave,          "save.svg"),
        item("Save As...",       C::FileSaveAs,        "save.svg"),
        item("Save All",         C::FileSaveAll,       "save.svg"),
        MenuItemData::Separator(),
        item("Close File",       C::FileCloseFile,     "close_tab.svg"),
        item("Close Project",    C::FileCloseProject,  "close-folder.svg"),
        MenuItemData::Separator(),
        item("Configuration...", C::FileConfiguration, "settings-sliders.svg"),
        MenuItemData::Separator(),
        item("Exit",             C::FileExit,          "exit.svg"),
    }; }));

    menuBar->AddItem(MenuItemData::Submenu("Edit", [item]() -> std::vector<MenuItemData> { return {
        item("Undo",          C::EditUndo,     "undo.svg"),
        item("Redo",          C::EditRedo,     "redo.svg"),
        MenuItemData::Separator(),
        item("Cut",           C::EditCut,      "scissors.svg"),
        item("Copy",          C::EditCopy,     "copy.svg"),
        item("Paste",         C::EditPaste,    "paste.svg"),
        MenuItemData::Separator(),
        item("Find...",       C::EditFind,     "search.svg"),
        item("Replace...",    C::EditReplace,  "replace.svg"),
        item("Go to Line...", C::EditGoToLine, "gotoline.svg"),
    }; }));

    menuBar->AddItem(MenuItemData::Submenu("View", [this, viewToggle]() -> std::vector<MenuItemData> { return {
        viewToggle("Project Tree",   "list-tree.svg", C::ViewProjectTree),
        viewToggle("Output Console", "console.svg",   C::ViewOutputConsole),
        viewToggle("Toolbar",        "toolbar.svg",   C::ViewToolbar),
        viewToggle("Status Bar",     "statusbar.svg", C::ViewStatusBar),
        MenuItemData::Separator(),
        MenuItemData::Submenu("Theme", {
            MenuItemData::Radio("Follow System", 1, look_ == CoderBoxLook::System,
                                [this] { SetLook(CoderBoxLook::System); }),
            MenuItemData::Radio("Light",         1, look_ == CoderBoxLook::Light,
                                [this] { SetLook(CoderBoxLook::Light); }),
            MenuItemData::Radio("Dark",          1, look_ == CoderBoxLook::Dark,
                                [this] { SetLook(CoderBoxLook::Dark); }),
        }),
    }; }));

    menuBar->AddItem(MenuItemData::Submenu("Build", [item]() -> std::vector<MenuItemData> { return {
        item("Build",           C::BuildBuild,          "build.svg"),
        item("Rebuild",         C::BuildRebuild,        "rebuild.svg"),
        item("Clean",           C::BuildClean,          "clean.svg"),
        MenuItemData::Separator(),
        item("Run",             C::BuildRunOnly,        "run.svg"),
        item("Build & Run",     C::BuildRun,            "build-run.svg"),
        item("Debug",           C::BuildDebug,          "debug.svg"),
        item("Stop",            C::BuildStop,           "stop.svg"),
        MenuItemData::Separator(),
        item("Next Error",      C::BuildNextError,      "error-next.svg"),
        item("Previous Error",  C::BuildPreviousError,  "error-previous.svg"),
        MenuItemData::Separator(),
        item("CMake Configure", C::BuildCMakeConfigure, "cog.svg"),
        item("CMake Build",     C::BuildCMakeBuild,     "build.svg"),
    }; }));

    menuBar->AddItem(MenuItemData::Submenu("Project", [item]() -> std::vector<MenuItemData> { return {
        item("Add File...",   C::ProjectAddFile,    "add-document.svg"),
        item("Add Folder...", C::ProjectAddFolder,  "add-folder.svg"),
        item("Remove File",   C::ProjectRemoveFile, "remove-document.svg"),
        MenuItemData::Separator(),
        item("Refresh",       C::ProjectRefresh,    "refresh.svg"),
        item("Properties...", C::ProjectProperties, "properties.svg"),
    }; }));

#ifdef CODERBOX_DEBUGGER_ENABLED
    // The program the project builds - the target chosen in the toolbar - as
    // Google Test or Catch2 tests
    menuBar->AddItem(MenuItemData::Submenu("Test", [item]() -> std::vector<MenuItemData> { return {
        item("Run Tests",        C::TestRunAll,    "play.svg"),
        item("Run Failed Tests", C::TestRunFailed, "refresh.svg"),
        item("Debug Tests",      C::TestDebug,     "bug-play.svg"),
        MenuItemData::Separator(),
        item("Stop Tests",       C::TestStop,      "stop.svg"),
    }; }));
#endif

    menuBar->AddItem(MenuItemData::Submenu("Tools", [item]() -> std::vector<MenuItemData> { return {
        item("Lua Console", C::ToolsLuaConsole, "console.svg"),
    }; }));

    menuBar->AddItem(MenuItemData::Submenu("Help", [item]() -> std::vector<MenuItemData> { return {
        item("About CoderBox", C::HelpAbout, "info.svg"),
    }; }));
}

// ===== TOOLBAR =====
// Mirrors the VSCode-style toolbar from the design mockup:
// New, Open, Save | Undo, Redo | Build & Run, Stop, Debug | Config dropdown,
// Target dropdown | (stretch) | Find. The Config (Debug/Release) and Target
// (CMake target) dropdowns drive the build; their state is restored per-project
// once a project opens (see RefreshBuildConfigUI).
void UCCoderBoxApplication::CreateToolbar() {
    if (!mainWindow) return;

    auto cmd = [this](CoderBoxCommand c) { return [this, c] { DispatchCommand(c); }; };

    // Icon-only buttons: what each does, with its shortcut, is the tooltip.
    toolbar = UltraCanvasToolbarBuilder("toolbar")
        .AddButton("new",    "", NormalizePath(GetResourcesDir() + "media/icons/add-document.svg"), cmd(CoderBoxCommand::FileNewFile))
        .AddButton("open",   "", NormalizePath(GetResourcesDir() + "media/icons/folder-open.svg"), cmd(CoderBoxCommand::FileOpenProject))
        .AddButton("save",   "", NormalizePath(GetResourcesDir() + "media/icons/save.svg"), cmd(CoderBoxCommand::FileSave))
        .AddSeparator()
        .AddButton("undo",   "", NormalizePath(GetResourcesDir() + "media/icons/undo.svg"), cmd(CoderBoxCommand::EditUndo))
        .AddButton("redo",   "", NormalizePath(GetResourcesDir() + "media/icons/redo.svg"), cmd(CoderBoxCommand::EditRedo))
        .AddSeparator()
        .AddButton("build",    "", IconPath("build.svg"),     cmd(CoderBoxCommand::BuildBuild))
        .AddButton("run",      "", IconPath("run.svg"),       cmd(CoderBoxCommand::BuildRunOnly))
        .AddButton("buildrun", "", IconPath("build-run.svg"), cmd(CoderBoxCommand::BuildRun))
        // No standalone Stop button: the Debug button doubles as start/stop for a
        // debug session (icon and tooltip toggle Debug<->Stop). Build/run cancel
        // stays on the Build ▸ Stop menu item (Shift+F5).
        .AddButton("debug",    "", IconPath("debug.svg"),     cmd(CoderBoxCommand::BuildDebug))
        .AddSeparator()
        // Config: static Debug/Release choice — items never change, so the
        // builder's string mapping is safe here. Target items are populated
        // per-project (empty until a CMake project opens); its caption says
        // what the list is.
        .AddDropdownButton("config", "Debug", {"Debug", "Release"},
                           [this](const std::string& c) { ApplyBuildConfig(c, /*persist*/true); })
        .AddLabel("target_caption", "Target:")
        .AddDropdownButton("target", "", {}, nullptr)
        .AddStretch()
        .AddButton("find",   "", NormalizePath(GetResourcesDir() + "media/icons/search.svg"), cmd(CoderBoxCommand::EditFindInEditor))
        .Build();
    // A button's tooltip names it and, from the menu's table, its shortcut.
    auto withKeys = [](const std::string& name, CoderBoxCommand command) {
        const std::string keys = KeysFor(command);
        return keys.empty() ? name : name + " (" + keys + ")";
    };
    const std::string targetTip = "The CMake target that Build, Run and Debug use";
    for (const auto& [id, tip] : std::initializer_list<std::pair<const char*, std::string>>{
             {"new",      withKeys("New File", CoderBoxCommand::FileNewFile)},
             {"open",     withKeys("Open Folder", CoderBoxCommand::FileOpenProject)},
             {"save",     withKeys("Save", CoderBoxCommand::FileSave)},
             {"undo",     withKeys("Undo", CoderBoxCommand::EditUndo)},
             {"redo",     withKeys("Redo", CoderBoxCommand::EditRedo)},
             {"build",    withKeys("Build", CoderBoxCommand::BuildBuild)},
             {"run",      "Run"},
             {"buildrun", withKeys("Build & Run", CoderBoxCommand::BuildRun)},
             {"debug",    withKeys("Debug", CoderBoxCommand::BuildDebug)},
             {"config",   "Build configuration"},
             {"target_caption", targetTip},
             {"target",   targetTip},
             {"find",     withKeys("Find in File", CoderBoxCommand::EditFind)}}) {
        if (auto w = toolbar->GetWidget(id)) w->SetTooltip(tip);
    }
    // Right-click on Undo / Redo lists the steps they would take.
    for (const auto& [id, redo] : {std::pair<const char*, bool>{"undo", false}, {"redo", true}}) {
        if (auto button = std::dynamic_pointer_cast<UltraCanvasButton>(toolbar->GetWidget(id))) {
            std::weak_ptr<UltraCanvasUIElement> weak = button;
            const bool isRedo = redo;
            button->onContextMenu = [this, weak, isRedo](int, int) {
                if (auto b = weak.lock()) ShowUndoHistoryMenu(isRedo, b);
            };
        }
    }
    if (auto caption = std::dynamic_pointer_cast<UltraCanvasLabel>(toolbar->GetWidget("target_caption")))
        caption->SetThemeVariant(LabelVariant::Muted);
    ApplyCoderBoxToolbarLook(*toolbar);

    // The toolbar draws icons as one-colour silhouettes in the text colour;
    // the build/run/debug icons (and the red Stop the Debug button switches
    // to) are drawn in colour, so show them as they are.
    for (const char* id : {"build", "run", "buildrun", "debug"}) {
        if (auto b = std::dynamic_pointer_cast<UltraCanvasButton>(toolbar->GetWidget(id)))
            b->SetUseIconAsMask(false);
    }

    // Keep a handle to the Debug button so its label can toggle Debug<->Stop.
    debugButton_ = std::dynamic_pointer_cast<UltraCanvasButton>(toolbar->GetWidget("debug"));
    undoButton_ = std::dynamic_pointer_cast<UltraCanvasButton>(toolbar->GetWidget("undo"));
    redoButton_ = std::dynamic_pointer_cast<UltraCanvasButton>(toolbar->GetWidget("redo"));
    RefreshUndoRedoButtons();

    // Grab the two build-config dropdowns for programmatic restore. The target
    // dropdown's onSelectionChanged is wired in PopulateTargetDropdown (it must
    // read the live item text, since the list is rebuilt per project).
    configDropdown_ = std::dynamic_pointer_cast<UltraCanvasDropdown>(toolbar->GetWidget("config"));
    targetDropdown_ = std::dynamic_pointer_cast<UltraCanvasDropdown>(toolbar->GetWidget("target"));
    // Without a CMake project there is no target: the box reads "(none)", not
    // a second "Target" after the "Target:" caption.
    if (targetDropdown_) targetDropdown_->SetPlaceholderText("(none)");
    if (configDropdown_) configDropdown_->SetSelectedIndex(0, /*runNotifications*/false);  // show "Debug"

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

    // ----- Outer vertical split: [tree | editor] on top, full-width output on bottom -----
    // CLion-style: the bottom output/build/debug console spans the FULL window width,
    // and the project tree is confined to the upper-left (above the console). This is
    // an in-flow flex child that grows to fill the space between toolbar and status bar.
    mainVerticalSplit = std::make_shared<UltraCanvasSplitPane>(
        "main_vsplit", SplitOrientation::Vertical);
    mainVerticalSplit->layoutItem.SetFlexGrow(1).SetFlexShrink(1).SetFlexOrder(2)
        .SetAlignSelf(AlignSelf::Stretch);
    auto topPane    = mainVerticalSplit->AddPane(0.70);
    auto bottomPane = mainVerticalSplit->AddPane(0.30);
    mainVerticalSplit->SetPaneMinSize(0, 150);   // tree + editor area
    mainVerticalSplit->SetPaneMinSize(1, 100);   // output console

    // ----- Inner horizontal split (top pane): tree (left) | editor area (right) -----
    mainHorizontalSplit = std::make_shared<UltraCanvasSplitPane>(
        "main_hsplit", SplitOrientation::Horizontal);

    auto leftPane  = mainHorizontalSplit->AddPane(0.25);
    auto rightPane = mainHorizontalSplit->AddPane(0.75);
    mainHorizontalSplit->SetPaneMinSize(0, 150);
    mainHorizontalSplit->SetPaneMinSize(1, 300);

    // Project tree fills the left pane
    projectTree = std::make_shared<UltraCanvasTreeView>("project_tree");
    ApplyCoderBoxTreeLook(*projectTree);
    projectTree->SetRootNode(TreeNodeData("__root__", "Explorer"));
    projectTree->onNodeDoubleClicked = [this](TreeNode* node) {
        if (!node || !node->data.userData) return;
        const std::string* path = static_cast<std::string*>(node->data.userData);
        OpenFile(*path);
    };
    leftPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    projectTree->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    leftPane->AddChild(projectTree);

    // ----- Editor tabs fill the right pane of the top split -----
    editorTabs = std::make_shared<UltraCanvasTabbedContainer>("editor_tabs");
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
    // Closing a tab saves its file first (an untitled buffer asks), then
    // forgets it; false keeps the tab (OnEditorTabClose).
    editorTabs->onTabClose = [this](int idx) -> bool { return OnEditorTabClose(idx); };
    rightPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);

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
    rightPane->AddChild(editorHost);

    outputConsole = std::make_shared<UltraCanvasTabbedContainer>("output_console");

    buildOutput       = MakeOutputArea();
    errorsOutput      = MakeOutputArea();
    warningsOutput    = MakeOutputArea();
    messagesOutput    = MakeOutputArea();
    applicationOutput = MakeOutputArea();

    outputConsole->AddTab("Build",       buildOutput);
    outputConsole->AddTab("Errors",      errorsOutput);
    outputConsole->AddTab("Warnings",    warningsOutput);
    outputConsole->AddTab("Messages",    messagesOutput);
    outputConsole->AddTab("Application", applicationOutput);

    // The "Debug" tab hosts the CLion-style debug view (toolbar + call stack +
    // variables). Remember its index so a session start can activate it.
    debugTabIndex = outputConsole->GetTabCount();
#ifdef CODERBOX_DEBUGGER_ENABLED
    debugView = std::make_shared<UCDebugView>("debug_view");
    // Pass the icons dir with its trailing slash intact (NormalizePath would strip
    // it, yielding paths like ".../iconsplay.svg").
    debugView->Initialize(GetResourcesDir() + "media/icons/");
    // Apply the persisted "Display variables" (Columns/Classic) setting.
    debugView->SetVariablesDisplayMode(
        static_cast<TreeDisplayMode>(GetCoderBox().GetConfig().debuggerVariablesDisplay));
    // Apply the persisted "Variables grouping" (Flat / Variable Groups) setting.
    debugView->SetVariablesGroupingMode(
        GetCoderBox().GetConfig().debuggerVariablesGrouping == 1
            ? UCDebugView::VariableGroupingMode::Groups
            : UCDebugView::VariableGroupingMode::Flat);
    outputConsole->AddTab("Debug", debugView);
    WireDebugView();
#else
    debugTabOutput = MakeOutputArea();
    outputConsole->AddTab("Debug", debugTabOutput);
#endif
    CreateToolTabs();   // Tests, Lua
    outputConsole->SetActiveTab(0);

    // Click a line in the Errors or Warnings tab → jump to file:line in editor.
    // These text areas are read-only, so onCursorPositionChanged effectively
    // fires only on user clicks (caret placement), not on typing.
    auto attachClickToNavigate = [this](std::shared_ptr<UltraCanvasTextArea> area) {
        std::weak_ptr<UltraCanvasTextArea> wk = area;
        area->SetOnCursorPositionChanged([this, wk](const LineColumnIndex& pos) {
            auto sp = wk.lock();
            if (!sp || pos.lineIndex < 0 || navigatingError_) return;
            // Next / Previous Error go on from the error clicked.
            if (sp == errorsOutput) errorLine_ = pos.lineIndex;
            std::string line = sp->GetLine(pos.lineIndex);
            std::string file; int ln = 0, col = 0;
            if (ParseErrorLocation(line, file, ln, col)) {
                NavigateToLocation(file, ln, col);
            }
        });
    };
    attachClickToNavigate(errorsOutput);
    attachClickToNavigate(warningsOutput);
    attachClickToNavigate(testsOutput);   // a failed test's file:line

    bottomPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);

    outputHost = std::make_shared<UltraCanvasContainer>("output_host");
    outputHost->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    outputHost->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    outputConsole->layoutItem.SetFlexGrow(1).SetFlexShrink(1).SetFlexOrder(1)
        .SetAlignSelf(AlignSelf::Stretch);
    outputHost->AddChild(outputConsole);
    bottomPane->AddChild(outputHost);

    // Top pane hosts the [tree | editor] horizontal split, stretched to fill.
    topPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    mainHorizontalSplit->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    topPane->AddChild(mainHorizontalSplit);

    mainWindow->AddChild(mainVerticalSplit);

    // ----- Status bar: flex row [status (grows) | position | errors] -----
    statusBarContainer = std::make_shared<UltraCanvasContainer>("statusbar");
    statusBarContainer->layout.SetFlexRow().SetFlexGap(8)
        .SetFlexAlignItems(AlignItems::Center);
    statusBarContainer->layoutItem.SetFlexGrow(0).SetFlexShrink(0).SetFlexOrder(3)
        .SetAlignSelf(AlignSelf::Stretch);
    statusBarContainer->SetPadding(3,7,3,7);

    statusLabel = std::make_shared<UltraCanvasLabel>("status_label");
    statusLabel->SetText("Ready");
    statusLabel->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Center);
    statusBarContainer->AddChild(statusLabel);

    positionLabel = std::make_shared<UltraCanvasLabel>("status_pos");
    positionLabel->SetText("Ln 1, Col 1");
    positionLabel->layoutItem.SetFlexShrink(0).SetAlignSelf(AlignSelf::Center);
    statusBarContainer->AddChild(positionLabel);

    errorCountLabel = std::make_shared<UltraCanvasLabel>("status_errs");
    errorCountLabel->SetText("0 errors, 0 warnings");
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
    area->SetHighlightCurrentLine(true);   // the wash: ApplyCoderBoxColors
    return area;
}

// ===== PROJECT / FILES =====
void UCCoderBoxApplication::OpenProject(const std::string& projectPath) {
    const fs::path p = PathFromUtf8(projectPath);
    if (p.empty()) return;

    // Treat the path as a folder root for now (CMake or .ucproj will populate
    // semantically later; we just need a file tree to navigate).
    std::error_code folderError;
    fs::path folder = fs::is_directory(p, folderError) ? p : p.parent_path();
    projectRootPath = PathToUtf8(folder);
    if (mainWindow) mainWindow->SetWindowTitle(configuration.windowTitle + " — " + PathToUtf8(folder.filename()));
    PopulateProjectTreeFromFolder(PathToUtf8(folder));
    // Refresh the toolbar's Config/Target dropdowns from the freshly-opened
    // project (business layer imports the CMake project just before this call)
    // and restore any saved selection from <root>/.CoderBox/settings.json.
    RefreshBuildConfigUI();
    SaveSession();
}

void UCCoderBoxApplication::PopulateProjectTreeFromFolder(const std::string& folderPath) {
    if (!projectTree) return;

    // Names as written ("R&D", "a<b>.txt"), escaped where the tree takes markup.
    const std::string rootName = TreeText(PathToUtf8(PathFromUtf8(folderPath).filename()));
    projectTree->SetRootNode(TreeNodeData("__root__", rootName));
    TreeNode* root = projectTree->SetRootNode(TreeNodeData("__root__", rootName));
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
                std::string name = PathToUtf8(entry.path().filename());
                if (!name.empty() && name[0] == '.') continue;  // skip hidden
                if (name == "build" || name == "cmake-build-debug" || name == "cmake-build-release") continue;

                TreeNodeData d(PathToUtf8(entry.path()), TreeText(name));
                d.userData = new std::string(PathToUtf8(entry.path()));  // leaked: tied to tree lifetime
                TreeNode* child = parent->AddChild(d);
                if (entry.is_directory(ec) && child) walk(child, entry.path());
            }
        };

    walk(root, folderPath);
    if (root) root->Expand();
}

std::shared_ptr<UCCoderBoxTextArea> UCCoderBoxApplication::OpenFile(const std::string& rawPath) {
    // Normalize to a canonical key so every reference to the same file (tree,
    // navigation, GDB stop location) resolves to the same editor/tab.
    const std::string filePath = ResolveSourcePath(rawPath);
    const fs::path p = PathFromUtf8(filePath);
    std::error_code fileError;
    if (!fs::is_regular_file(p, fileError)) return nullptr;

    // Already open → just activate its tab.
    if (auto existing = openEditors.find(filePath); existing != openEditors.end()) {
        auto it = std::find(tabFilePaths.begin(), tabFilePaths.end(), filePath);
        if (it != tabFilePaths.end() && editorTabs) {
            int idx = static_cast<int>(std::distance(tabFilePaths.begin(), it));
            editorTabs->SetActiveTab(idx);
        }
        activeFilePath = filePath;
        return existing->second.editor;
    }

    std::ifstream in(p);
    std::stringstream ss; ss << in.rdbuf();
    const std::string content = ss.str();

    auto editor = AddEditorTab(filePath, PathToUtf8(p.filename()), content);

#ifdef CODERBOX_DEBUGGER_ENABLED
    // Show any breakpoints already set for this file (e.g. set before it was open).
    RefreshEditorBreakpoints(filePath);
#endif

    if (onFileOpened) onFileOpened(filePath);
    SaveSession();
    return editor;
}

// Writes the editor's text to `path`; false when the file could not be
// written (the status bar says so).
static bool SaveEditorToDisk(const std::string& path, UltraCanvasTextArea* editor) {
    if (!editor || path.empty()) return false;
    std::ofstream out(PathFromUtf8(path), std::ios::binary);
    out << editor->GetText();
    return static_cast<bool>(out);
}

void UCCoderBoxApplication::SaveCurrentFile() {
    if (activeFilePath.empty()) return;
    auto it = openEditors.find(activeFilePath);
    if (it == openEditors.end() || !it->second.editor) return;
    if (it->second.isNew) { SaveFileAs(activeFilePath); return; }
    if (!SaveEditorToDisk(activeFilePath, it->second.editor.get())) {
        SetStatus("Could not save " + activeFilePath);
        return;
    }
    MarkFileSaved(activeFilePath);
    SetStatus("Saved: " + activeFilePath);
}

void UCCoderBoxApplication::SaveAllFiles(bool includeUntitled) {
    int saved = 0, failed = 0, untitled = 0;
    // Snapshot the keys first: Save As renames an untitled buffer's entry.
    std::vector<std::string> keys;
    keys.reserve(openEditors.size());
    for (const auto& [key, info] : openEditors) {
        if (info.editor) keys.push_back(key);
    }
    for (const auto& key : keys) {
        auto it = openEditors.find(key);
        if (it == openEditors.end() || !it->second.editor) continue;
        if (it->second.isNew) {
            if (includeUntitled && SaveFileAs(key)) ++saved; else ++untitled;
            continue;
        }
        if (SaveEditorToDisk(key, it->second.editor.get())) {
            MarkFileSaved(key);
            ++saved;
        } else {
            ++failed;
        }
    }
    std::string status = "Saved " + std::to_string(saved) + " file(s)";
    if (failed)   status += ", " + std::to_string(failed) + " could not be written";
    if (untitled) status += ", " + std::to_string(untitled) + " untitled not saved";
    SetStatus(status);
}

// ===== OUTPUT CONSOLE =====
void UCCoderBoxApplication::WriteBuildOutput(const std::string& text) {
    if (!buildOutput) return;
    buildOutput->AppendText(text);
}

// "file:line:col: " as far as it is known: a message about the build itself
// ("compiler not available") has no file, one about a file may have no column
static std::string MessageLocation(const std::string& filePath, int line, int column) {
    if (filePath.empty()) return {};
    std::string where = filePath;
    if (line > 0) {
        where += ":" + std::to_string(line);
        if (column > 0) where += ":" + std::to_string(column);
    }
    return where + ": ";
}

void UCCoderBoxApplication::WriteError(const std::string& filePath, int line, int column, const std::string& message) {
    if (!errorsOutput) return;
    std::ostringstream s;
    s << MessageLocation(filePath, line, column) << "error: " << message << "\n";
    errorsOutput->AppendText(s.str());
    SetActiveOutputTab(OutputTabType::Errors);
}

void UCCoderBoxApplication::WriteWarning(const std::string& filePath, int line, int column, const std::string& message) {
    if (!warningsOutput) return;
    std::ostringstream s;
    s << MessageLocation(filePath, line, column) << "warning: " << message << "\n";
    warningsOutput->AppendText(s.str());
}

void UCCoderBoxApplication::WriteApplicationOutput(const std::string& text) {
    if (!applicationOutput) return;
    applicationOutput->AppendText(text);
}

void UCCoderBoxApplication::ClearOutput() {
    if (buildOutput) buildOutput->Clear();
    if (errorsOutput) errorsOutput->Clear();
    if (warningsOutput) warningsOutput->Clear();
    if (messagesOutput) messagesOutput->Clear();
    if (applicationOutput) applicationOutput->Clear();
    if (debugTabOutput) debugTabOutput->Clear();
    errorLine_ = -1;
}

void UCCoderBoxApplication::SetActiveOutputTab(OutputTabType type) {
    if (outputConsole) outputConsole->SetActiveTab(static_cast<int>(type));
}

// The menu's shortcuts as keys, wherever the focus is (the editor, a tree, the
// search bar's field): UltraCanvas menus only show a shortcut. Runs after the
// debugger's keys, which take theirs first. A two-stroke shortcut
// ("Ctrl+K Ctrl+O") waits for its second key; any other key ends the wait.
void UCCoderBoxApplication::InstallMenuShortcuts() {
    if (!mainWindow) return;
    mainWindow->InstallEventFilter("coderbox_menu_shortcuts",
        [this](const UCEvent& e) -> bool {
            if (e.type != UCEventType::KeyDown) return false;
            const std::string keys = KeysOf(e);
            if (keys.empty()) return false;   // a modifier alone, a letter typed, ...
            const std::string pressed = pendingChord_.empty() ? keys : pendingChord_ + " " + keys;
            const bool waiting = !pendingChord_.empty();
            pendingChord_.clear();
            for (const auto& s : kMenuShortcuts) {
                const std::string_view bound = s.keys;
                if (bound == pressed) {
                    if (s.focusedKeeps) return false;
                    const CoderBoxCommand command = s.command;
                    // After this key reaches no one: a command may open a dialog.
                    PostToUIThread([this, command] { DispatchCommand(command); });
                    return true;
                }
                if (!waiting && bound.size() > pressed.size() && bound.compare(0, pressed.size() + 1, pressed + " ") == 0) {
                    pendingChord_ = keys;   // the first of two
                    return true;
                }
            }
            return waiting;   // the second key of no shortcut: swallowed with the first
        },
        { UCEventType::KeyDown });
}

#ifdef CODERBOX_DEBUGGER_ENABLED
// ===== DEBUGGER INTEGRATION =====

void UCCoderBoxApplication::WireDebugView() {
    if (!debugView) return;
    debugView->onContinue = [] { GetDebugManager().Continue(); };
    debugView->onPause    = [] { GetDebugManager().Pause(); };
    debugView->onStepOver = [] { GetDebugManager().StepOver(); };
    debugView->onStepInto = [] { GetDebugManager().StepInto(); };
    debugView->onStepOut  = [] { GetDebugManager().StepOut(); };
    debugView->onStop     = [] { GetDebugManager().StopDebugging(); };
    debugView->onExpandVariable = [](int ref) {
        return GetDebugManager().ExpandVariable(ref);
    };
    // Lexical-scope metadata for the "Variable Groups" view (empty on backends
    // without block introspection, which makes the view fall back to a flat list).
    debugView->onFetchVariableScopes = [] {
        return GetDebugManager().GetVariableScopes();
    };
    // Read the text of a source line so Groups mode can detect which variables are
    // *used* on the current line (in addition to those declared on it).
    debugView->onFetchLineText = [this](const std::string& file, int line) -> std::string {
        if (line <= 0) return "";
        std::ifstream in(PathFromUtf8(ResolveSourcePath(file)));
        if (!in) return "";
        std::string cur;
        int n = 0;
        while (std::getline(in, cur)) {
            if (++n == line) return cur;
        }
        return "";
    };
    // Watches tab: evaluate in the selected frame, ask for expressions with a
    // small dialog, and keep the list with the project.
    debugView->onEvaluateWatch = [](const std::string& expr) {
        return GetDebugManager().EvaluateWatch(expr);
    };
    debugView->onAskExpression = [this](const std::string& title, const std::string& initial) {
        NativeInputResult r = UltraCanvasNativeDialogs::InputText(
            "Expression to watch:", title, initial, mainWindow.get());
        return r.IsOK() ? r.value : std::string();
    };
    debugView->onWatchesChanged = [this](const std::vector<std::string>& exprs) {
        watchExpressions_ = exprs;
        SaveProjectSettings();
    };
    // Registers tab.
    debugView->onFetchRegisters = [] { return GetDebugManager().GetRegisters(); };
    debugView->onFetchFrameVariables = [](int /*level*/) {
        // Combined list (arguments first, then locals). Separate statements so
        // the two fetches run in a defined order (unlike function-argument eval).
        auto& dbg = GetDebugManager();
        std::vector<Variable> vars = dbg.GetArguments();
        std::vector<Variable> locals = dbg.GetLocals();
        vars.insert(vars.end(), locals.begin(), locals.end());
        return vars;
    };
    debugView->onFrameSelected = [this](int level) {
        auto& dbg = GetDebugManager();
        dbg.SwitchFrame(level);
        if (debugView) debugView->ShowFrame(level);
        // Move the execution-line marker to the selected frame's location (the
        // frame as listed: GDB's "current frame" query always answers frame 0).
        if (const StackFrame* f = debugView ? debugView->FindFrame(level) : nullptr)
            ShowFrameSource(*f);
    };
    // The user's own code: a source file that exists inside the project (with
    // no project open, any existing file outside the system's /usr tree).
    debugView->isUserFrame = [this](const StackFrame& f) {
        if (!f.location.IsValid()) return false;
        const std::string path = ResolveSourcePath(f.location.filePath);
        std::error_code ec;
        if (!fs::is_regular_file(PathFromUtf8(path), ec)) return false;
        if (projectRootPath.empty()) return path.rfind("/usr/", 0) != 0;
        const std::string root = ResolveSourcePath(projectRootPath);
        return path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
               (path[root.size()] == '/' || path[root.size()] == '\\');
    };
}

// Window-global debugging hotkeys. The filter runs before the focused element's
// OnEvent, so these work no matter what currently has focus.
//   F7 Step Into   F8 Step Over   Shift+F8 Step Out   F9 Continue
//   Shift+F9 Start/Restart debugging
void UCCoderBoxApplication::InstallDebugHotkeys() {
    if (!mainWindow) return;
    mainWindow->InstallEventFilter("coderbox_debug_hotkeys",
        [this](const UCEvent& e) -> bool {
            if (e.type != UCEventType::KeyDown) return false;
            const bool plain     = !e.ctrl && !e.alt && !e.meta && !e.shift;
            const bool shiftOnly =  e.shift && !e.ctrl && !e.alt && !e.meta;
            const bool ctrlOnly =  !e.shift && e.ctrl && !e.alt && !e.meta;
            auto& dbg = GetDebugManager();
            switch (e.virtualKey) {
                case UCKeys::F2:
                    if (ctrlOnly) { dbg.StopDebugging(); return true; }
                    break;
                case UCKeys::F7:
                    if (plain && dbg.IsDebugging()) { dbg.StepInto(); return true; }
                    break;
                case UCKeys::F8:
                    if (plain     && dbg.IsDebugging()) { dbg.StepOver(); return true; }
                    if (shiftOnly && dbg.IsDebugging()) { dbg.StepOut();  return true; }
                    break;
                case UCKeys::F9:
                    if (plain && dbg.IsDebugging()) { dbg.Continue(); return true; }
                    if (shiftOnly)                  { HotkeyStartOrRestartDebug(); return true; }
                    break;
                default:
                    break;
            }
            return false;   // not ours → let it reach the focused element
        },
        { UCEventType::KeyDown });
}

void UCCoderBoxApplication::HotkeyStartOrRestartDebug() {
    // Terminate any running session first, then (re)start via the normal Debug
    // flow (build + launch), which also picks up any edits.
    if (GetDebugManager().IsDebugging()) GetDebugManager().StopDebugging();
    DispatchCommand(CoderBoxCommand::BuildDebug);   // not debugging now → starts
}

void UCCoderBoxApplication::StartDebugSession() {
    auto& cb = GetCoderBox();
    auto project = cb.GetActiveProject();
    if (!project) { SetStatus("No active project to debug"); return; }

    // Resolve the executable + working dir, mirroring CoderBox::Run().
    std::string exe;
    const BuildResult& br = cb.GetLastBuildResult();
    if (!br.outputFile.empty()) {
        exe = br.outputFile;
    } else {
        // Config-aware fallback: for CMake projects this points into
        // cmake-build-debug / cmake-build-release, not the stale build/debug.
        exe = project->ResolveExecutablePath();
    }
    if (exe.empty()) { SetStatus("No executable to debug"); return; }

    std::string workDir;
    size_t slash = exe.find_last_of("/\\");
    workDir = (slash == std::string::npos) ? std::string(".") : exe.substr(0, slash);

    DebugLaunchConfig cfg;
    cfg.executablePath   = exe;
    cfg.workingDirectory = workDir;
    // The debugger File > Configuration names: automatic is the registry's
    // best (LLDB on macOS, gdb elsewhere); a debug adapter is a command line
    const std::string& debugger = cb.GetConfig().debugger;
    if (debugger == "gdb") {
        cfg.debuggerType = DebuggerType::GDB;
    } else if (debugger == "lldb") {
        cfg.debuggerType = DebuggerType::LLDB;
    } else if (debugger == "adapter") {
        auto words = SplitCommandLine(cb.GetConfig().debugAdapter);
        if (words.empty()) {
            SetStatus("No debug adapter: name one in File > Configuration > Debugger");
            return;
        }
        cfg.debuggerType = DebuggerType::CustomDebugger;
        cfg.debuggerPath = words.front();
        cfg.debuggerArgs.assign(words.begin() + 1, words.end());
    }
    cfg.stopOnEntry      = true;   // stop at main so the stack/variables populate
    if (!cfg.IsValid()) { SetStatus("Invalid debug configuration"); return; }

    if (debugView) debugView->SetState(DebugSessionState::Starting);
    // The debugger's stack and variables are in the output console.
    if (!IsShown(CoderBoxCommand::ViewOutputConsole)) SetShown(CoderBoxCommand::ViewOutputConsole, true);
    if (outputConsole && debugTabIndex >= 0) outputConsole->SetActiveTab(debugTabIndex);
    SetStatus("Starting debugger: " + cfg.GetDisplayName());

    if (!GetDebugManager().StartDebugging(cfg)) {
        SetStatus("Failed to start debugger");
        if (debugView) debugView->SetState(DebugSessionState::Inactive);
    }
}

void UCCoderBoxApplication::OnDebugStopped(StopReason reason, const SourceLocation& loc) {
    // A program-exit "stop" is not a pause — the session is ending. Let
    // OnDebugStateChanged(Terminated) reset the UI (clear panels, disable the
    // toolbar); don't re-enable the toolbar or read a call stack that's gone.
    if (reason == StopReason::ExitNormal || reason == StopReason::ExitError) return;

    auto& dbg = GetDebugManager();
    auto frames = dbg.GetCallStack(100);

    // Stop location: prefer call-stack frame 0 (from -stack-list-frames, which
    // reliably carries the absolute fullname) over the *stopped event's loc.
    const SourceLocation* where = nullptr;
    if (!frames.empty() && frames[0].location.IsValid()) where = &frames[0].location;
    else if (loc.IsValid())                              where = &loc;

    // ----- Step filtering (CLion/VSCode-style) -----
    // If a step landed in a frame whose source isn't available on disk (e.g. libc
    // internals), transparently step back out toward user code instead of leaving
    // the user stranded with no visible line.
    const bool isStep = (reason == StopReason::Step ||
                         reason == StopReason::FunctionFinished);
    if (isStep && where) {
        std::error_code sourceError;
        bool haveSource = fs::is_regular_file(PathFromUtf8(ResolveSourcePath(where->filePath)), sourceError);
        if (!haveSource && autoStepOutCount_ < 30) {
            autoStepOutCount_++;
            dbg.StepOut();   // the resulting *stopped re-enters this handler
            return;
        }
    }
    autoStepOutCount_ = 0;

    if (debugView) {
        debugView->SetCallStack(frames);
        dbg.ResetVariableObjects();   // new stop: drop the previous stop's varobjs
        dbg.SwitchFrame(0);
        debugView->ResetVariables();  // clear the per-frame expansion cache
        debugView->ShowFrame(0);      // build frame 0, one level expanded
        debugView->SetState(DebugSessionState::Paused);
    }
    if (outputConsole && debugTabIndex >= 0) outputConsole->SetActiveTab(debugTabIndex);

    // Bring the IDE to the foreground on every pause so the user can act on it —
    // the debugged program or its terminal may otherwise be holding focus.
    if (mainWindow) mainWindow->RaiseAndFocus();

    if (!frames.empty()) {
        ShowFrameSource(frames[0]);
    } else if (where) {
        auto ed = NavigateToLocation(where->filePath, where->line, where->column);
        if (ed) SetExecutionLineOn(ed, where->line);
        SetStatus("Paused");
    } else {
        ClearExecutionLine();
        SetStatus("Paused");
    }
}

// Show where a frame is: its line in the editor with the execution marker, and
// its full name and location in the status bar (the call stack shortens both).
// A frame whose source is not on disk (a system library) clears the marker - a
// stale one would point at the wrong code - and says the source is missing.
void UCCoderBoxApplication::ShowFrameSource(const StackFrame& f) {
    const std::string name = f.functionName.empty() ? std::string("??") : f.functionName;
    std::error_code ec;
    const bool haveSource = f.location.IsValid() &&
        fs::is_regular_file(PathFromUtf8(ResolveSourcePath(f.location.filePath)), ec);
    if (haveSource) {
        auto ed = NavigateToLocation(f.location.filePath, f.location.line, f.location.column);
        if (ed) SetExecutionLineOn(ed, f.location.line);
        else    ClearExecutionLine();
        SetStatus("Paused in " + name + " at " + f.location.ToShortString());
        return;
    }
    ClearExecutionLine();
    std::string where = f.location.IsValid() ? f.location.ToShortString() : f.moduleName;
    SetStatus("Paused in " + name + " — source not available" +
              (where.empty() ? std::string() : " (" + where + ")"));
}

void UCCoderBoxApplication::OnDebugContinued() {
    if (debugView) debugView->SetState(DebugSessionState::Running);
    ClearExecutionLine();
    SetStatus("Running");
}

void UCCoderBoxApplication::OnDebugStateChanged(DebugSessionState state) {
    if (debugView) debugView->SetState(state);

    // Toggle the main toolbar Debug button: it is Stop (icon and tooltip)
    // while a session is live and Debug once it has ended.
    const bool sessionLive = (state == DebugSessionState::Starting ||
                              state == DebugSessionState::Running   ||
                              state == DebugSessionState::Paused    ||
                              state == DebugSessionState::Stepping);
    debugSessionLive_ = sessionLive;
    if (debugButton_) {
        debugButton_->SetTooltip(sessionLive ? "Stop Debugging"
                                          : std::string("Debug (") + KeysFor(CoderBoxCommand::BuildDebug) + ")");
        debugButton_->SetIcon(IconPath(sessionLive ? "stop.svg" : "debug.svg"));
    }

    if (state == DebugSessionState::Terminated ||
        state == DebugSessionState::Inactive ||
        state == DebugSessionState::ErrorState) {
        if (debugView) debugView->Clear();
        ClearExecutionLine();
        SetStatus("Debug session ended");
    }
}

void UCCoderBoxApplication::WriteDebugConsole(const std::string& text) {
    // GDB's own console/log output → Messages tab (keeps Application for the
    // debugged program's stdout).
    if (messagesOutput) messagesOutput->AppendText(text);
}

void UCCoderBoxApplication::ToggleBreakpointAt(const std::string& filePath, int line) {
    std::string path = ResolveSourcePath(filePath);
    GetDebugManager().ToggleBreakpoint(path, line);
    RefreshEditorBreakpoints(path);
}

void UCCoderBoxApplication::RefreshEditorBreakpoints(const std::string& filePath) {
    std::string path = ResolveSourcePath(filePath);
    auto it = openEditors.find(path);
    if (it == openEditors.end() || !it->second.editor) return;
    std::set<int> lines = GetDebugManager().GetBreakpointLines(path);
    it->second.editor->SetBreakpointLines(lines);
}

void UCCoderBoxApplication::SetExecutionLineOn(const std::shared_ptr<UCCoderBoxTextArea>& ed, int line) {
    ClearExecutionLine();
    if (!ed) return;
    ed->SetCurrentExecutionLine(line);
    execMarkerEditor_ = ed;
}

void UCCoderBoxApplication::ClearExecutionLine() {
    if (auto ed = execMarkerEditor_.lock()) {
        ed->ClearCurrentExecutionLine();
    }
    execMarkerEditor_.reset();
}
#endif // CODERBOX_DEBUGGER_ENABLED

// ===== EDITOR CONTEXT MENU =====
void UCCoderBoxApplication::ShowEditorContextMenu(const std::shared_ptr<UCCoderBoxTextArea>& editor,
                                                  const std::string& filePath,
                                                  const UCCoderBoxTextArea::ContextClick& click) {
    if (!editor || !mainWindow) return;
    auto cmd = [this](CoderBoxCommand c) { return [this, c] { DispatchCommand(c); }; };

    editorMenu_ = std::make_shared<UltraCanvasMenu>("editor_context_menu", 0, 0, 240, 0);
    editorMenu_->SetMenuType(MenuType::PopupMenu);
    if (menuBar) editorMenu_->SetStyle(menuBar->GetStyle());   // same look, dark theme included

    const bool selection = editor->HasSelection();
    auto item = [](MenuItemData d, bool enabled) { d.enabled = enabled; return d; };
    editorMenu_->AddItem(item(MenuItemData::ActionWithShortcut("Cut",   KeysFor(CoderBoxCommand::EditCut), IconPath("scissors.svg"), cmd(CoderBoxCommand::EditCut)), selection));
    editorMenu_->AddItem(item(MenuItemData::ActionWithShortcut("Copy",  KeysFor(CoderBoxCommand::EditCopy), IconPath("copy.svg"),     cmd(CoderBoxCommand::EditCopy)), selection));
    editorMenu_->AddItem(MenuItemData::ActionWithShortcut("Paste", KeysFor(CoderBoxCommand::EditPaste), IconPath("paste.svg"), cmd(CoderBoxCommand::EditPaste)));
#ifdef CODERBOX_DEBUGGER_ENABLED
    const int line = click.line;
    const std::string expr = click.expression;
    if (line > 0) {
        editorMenu_->AddItem(MenuItemData::Separator());
        // "Add" or "Remove", from the marker the gutter shows on that line.
        const bool hasBp = GetDebugManager().GetBreakpointLines(ResolveSourcePath(filePath)).count(line) > 0;
        editorMenu_->AddItem(MenuItemData::Action(
            (hasBp ? "Remove Breakpoint on Line " : "Add Breakpoint on Line ") + std::to_string(line),
            IconPath("breakpoint.svg"), [this, filePath, line] { ToggleBreakpointAt(filePath, line); }));
        // Only a paused program can be run on to a line.
        const bool paused = GetDebugManager().GetSessionState() == DebugSessionState::Paused;
        editorMenu_->AddItem(item(MenuItemData::Action("Run to Line " + std::to_string(line),
            IconPath("run-to-cursor.svg"), [this, filePath, line] { RunToLine(filePath, line); }), paused));
    }
    editorMenu_->AddItem(MenuItemData::Separator());
    // Name the expression, shortened if long: "Add “a.price” to Watches".
    std::string shown = expr.size() > 32 ? expr.substr(0, 31) + "…" : expr;
    const std::string label = !expr.empty()            ? "Add “" + shown + "” to Watches"
                            : click.multiLineSelection ? std::string("Add to Watches (select one line)")
                                                       : std::string("Add to Watches");
    editorMenu_->AddItem(item(MenuItemData::Action(label, IconPath("add-watch.svg"),
        [this, expr] { AddWatchFromEditor(expr); }), !expr.empty()));
    // A selection over several lines is not an expression: say what is used instead.
    if (click.multiLineSelection && !expr.empty())
        SetStatus("The selection spans lines, so Add to Watches uses the name under the pointer: " + expr);
#endif

    PopupElementSettings settings;
    editorMenu_->OpenMenu(click.windowPos, *mainWindow, settings);
}

#ifdef CODERBOX_DEBUGGER_ENABLED
// Add an expression to the Watches tab and show it there. The value appears
// at once when the program is paused, else at the next stop.
void UCCoderBoxApplication::AddWatchFromEditor(const std::string& expr) {
    if (expr.empty() || !debugView) return;
    const auto& existing = debugView->GetWatchExpressions();
    const bool known = std::find(existing.begin(), existing.end(), expr) != existing.end();
    if (!known) debugView->AddWatch(expr);
    if (outputConsole && debugTabIndex >= 0) outputConsole->SetActiveTab(debugTabIndex);
    debugView->ShowWatchesTab();
    SetStatus(known ? expr + " is already in Watches" : "Added " + expr + " to Watches");
}

// Run the paused program on to a line (a one-shot breakpoint there). It can
// stop earlier, at a breakpoint on the way.
void UCCoderBoxApplication::RunToLine(const std::string& filePath, int line) {
    auto& dbg = GetDebugManager();
    if (dbg.GetSessionState() != DebugSessionState::Paused) return;
    const std::string path = ResolveSourcePath(filePath);
    const std::string name = path.substr(path.find_last_of("/\\") + 1);
    if (dbg.RunToCursor(path, line)) SetStatus("Running to " + name + ":" + std::to_string(line) + "…");
    else                             SetStatus("Cannot run to " + name + ":" + std::to_string(line));
}
#endif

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
    std::ostringstream s; s << errors << (errors == 1 ? " error, " : " errors, ")
                          << warnings << (warnings == 1 ? " warning" : " warnings");
    errorCountLabel->SetText(s.str());
}

// ===== THEME =====
// ===== CROSS-THREAD UI MARSHALING =====
void UCCoderBoxApplication::RefreshUndoRedoButtons() {
    bool changed = false;
    for (auto [button, command] : {std::pair{undoButton_.get(), CoderBoxCommand::EditUndo},
                                   std::pair{redoButton_.get(), CoderBoxCommand::EditRedo}}) {
        if (!button) continue;
        const bool disabled = !CanRun(command);
        if (button->IsDisabled() == disabled) continue;
        button->SetDisabled(disabled);
        changed = true;
    }
    // This runs after the pass has drawn the window: one more pass draws the
    // buttons now, not at whatever event comes next.
    if (changed) app.PostToUIThread([] {});
}

void UCCoderBoxApplication::PostToUIThread(std::function<void()> task) {
    // UltraCanvas's own queue: it wakes the loop and runs the task before the
    // windows are drawn in the same pass. A queue drained from the loop's
    // run callback ran after the drawing, so what a task changed - the
    // program's last output line, "[Exited 0]" - showed only once some other
    // event came along.
    if (task) app.PostToUIThread(std::move(task));
}

void UCCoderBoxApplication::ShowErrorAlert(const std::string& title,
                                           const std::string& message) {
    // Fatal-error callbacks (build/debug) fire on worker threads, so marshal
    // onto the UI thread: the native modal dialog runs its own event loop and
    // must not be entered from a background thread.
    PostToUIThread([this, title, message] {
        // Echo to the Messages tab (app-wide, not debugger-gated) so there is a
        // persistent record alongside the transient modal dialog.
        if (messagesOutput) messagesOutput->AppendText("[error] " + title + ": " + message + "\n");
        UltraCanvasNativeDialogs::ShowError(message, title, mainWindow.get());
    });
}

void UCCoderBoxApplication::SetLook(CoderBoxLook look) {
    if (look == look_ && !highContrast_) return;
    look_ = look;
    highContrast_ = false;
    auto& c = GetCoderBox().GetConfig();
    c.uiTheme = LookName(look);
    GetCoderBox().SaveConfig();
    // Not from inside the menu's own callback: the menu bar is rebuilt.
    PostToUIThread([this] { app.ApplyThemePolicy(); });
}

// The faces of a toolbar's buttons in the theme. UltraCanvas's toolbar styles
// its buttons itself, which stops them following the theme, and before
// UltraCanvasToolbar 1.16.0 a change left their faces, pressed fills and
// borders as they were: dark faces under dark text after Dark > Light. Only
// the colours the toolbar does not set; delete this once the submodule has
// that version.
static void ThemeToolbarButtonFaces(UltraCanvasToolbar& bar, const UltraCanvasTheme& theme) {
    for (int i = 0; i < bar.GetItemCount(); ++i) {
        auto b = std::dynamic_pointer_cast<UltraCanvasButton>(bar.GetWidgetAt(i));
        if (!b) continue;
        ButtonStyle s = b->GetStyle();
        const ButtonStyle themed = ButtonStyle::FromTheme(theme, s, b->GetThemeVariant());
        if (s.normalColor != Colors::Transparent) s.normalColor = themed.normalColor;   // a flat bar's stay flat
        s.pressedColor = themed.pressedColor;
        s.pressedTextColor = themed.pressedTextColor;
        s.borderColor = themed.borderColor;
        s.focusedColor = themed.focusedColor;
        b->SetStyle(s);
    }
}

void UCCoderBoxApplication::ApplyCoderBoxColors(const UltraCanvasTheme& theme) {
    const bool lookChanged = darkIcons != theme.dark;
    darkIcons = theme.dark;

    if (toolbar) {
        ThemeToolbarButtonFaces(*toolbar, theme);
        ApplyCoderBoxToolbarEdge(*toolbar, theme);
    }
#ifdef CODERBOX_DEBUGGER_ENABLED
    if (debugView && debugView->GetToolbar()) {
        ThemeToolbarButtonFaces(*debugView->GetToolbar(), theme);
        ApplyCoderBoxToolbarEdge(*debugView->GetToolbar(), theme);
    }
#endif

    // The status bar: CoderBox's blue band with white text.
    const Color band = theme.Role(Roles::StatusBar, theme.roles.accent);
    const Color onBand = theme.Role(Roles::OnStatusBar, theme.roles.onAccent);
    if (statusBarContainer) statusBarContainer->SetBackgroundColor(band);
    for (auto* label : { &statusLabel, &positionLabel, &errorCountLabel }) {
        if (!*label) continue;
        (*label)->SetBackgroundColor(band);
        (*label)->SetTextColor(onBand);
    }

    // The output panes' caret line, as the editors' (UCCoderBoxTextArea).
    const Color wash = theme.Role(Roles::CurrentLine, theme.roles.ink.WithAlpha(theme.dark ? 14 : 10));
    for (auto* area : { &buildOutput, &errorsOutput, &warningsOutput, &messagesOutput,
                        &applicationOutput, &debugTabOutput }) {
        if (*area) (*area)->GetStyle().currentLineHighlightColor = wash;
    }

    // Icons with a dark copy: the toolbar's coloured ones, and the menus.
    if (lookChanged) {
        if (toolbar) {
            for (const char* id : {"build", "run", "buildrun"}) {
                if (auto b = std::dynamic_pointer_cast<UltraCanvasButton>(toolbar->GetWidget(id)))
                    b->SetIcon(IconPath(std::string(id == std::string("buildrun") ? "build-run" : id) + ".svg"));
            }
        }
        if (debugButton_)
            debugButton_->SetIcon(IconPath(debugSessionLive_ ? "stop.svg" : "debug.svg"));
        PopulateMenuBar();
    }
    if (mainWindow) mainWindow->RequestRedraw();
}

// ===== COMMANDS =====
void UCCoderBoxApplication::DispatchCommand(CoderBoxCommand cmd) {
    // UI-side handling first
    switch (cmd) {
        case CoderBoxCommand::FileOpenProject: {
            std::string folder = UltraCanvasNativeDialogs::SelectFolder("Open Folder", "", mainWindow.get());
            if (!folder.empty()) {
                // A CMakeLists.txt or a .ucproj goes to the business layer,
                // so Build and Run work; otherwise it opens as a folder
                ImportProjectFolder(folder);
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
            SaveAllFiles(/*includeUntitled*/true);
            return;
        case CoderBoxCommand::FileNewFile:      NewUntitledFile(); return;
        case CoderBoxCommand::FileNewProject:   NewProject(); return;
        case CoderBoxCommand::FileSaveAs:
            if (!activeFilePath.empty()) SaveFileAs(activeFilePath);
            else SetStatus("No file is open");
            return;
        case CoderBoxCommand::FileCloseFile:
            if (!activeFilePath.empty()) CloseEditor(activeFilePath);
            else SetStatus("No file is open");
            return;
        case CoderBoxCommand::FileCloseProject: CloseProject(); return;
        case CoderBoxCommand::EditUndo:
        case CoderBoxCommand::EditRedo:
        case CoderBoxCommand::EditCut:
        case CoderBoxCommand::EditCopy:
        case CoderBoxCommand::EditPaste:
            RunEditCommand(cmd);
            return;
        case CoderBoxCommand::EditGoToLine:     GoToLine(); return;
        case CoderBoxCommand::ViewProjectTree:
        case CoderBoxCommand::ViewOutputConsole:
        case CoderBoxCommand::ViewToolbar:
        case CoderBoxCommand::ViewStatusBar:
            SetShown(cmd, !IsShown(cmd));
            return;
        case CoderBoxCommand::BuildNextError:     GoToError(+1); return;
        case CoderBoxCommand::BuildPreviousError: GoToError(-1); return;
        case CoderBoxCommand::ProjectAddFile:     AddToProject(/*folder*/false); return;
        case CoderBoxCommand::ProjectAddFolder:   AddToProject(/*folder*/true); return;
        case CoderBoxCommand::ProjectRemoveFile:  RemoveFromProject(); return;
        case CoderBoxCommand::ProjectRefresh:     RefreshProjectTree(); return;
        case CoderBoxCommand::ProjectProperties:  ShowProjectProperties(); return;
        case CoderBoxCommand::HelpAbout:          ShowAbout(); return;
        case CoderBoxCommand::TestRunAll:
        case CoderBoxCommand::TestRunFailed:
        case CoderBoxCommand::TestDebug:          RunProjectTests(cmd); return;
        case CoderBoxCommand::TestStop:           StopProjectTests(); return;
        case CoderBoxCommand::ToolsLuaConsole:    ShowLuaConsole(); return;
        case CoderBoxCommand::FileConfiguration:
            ShowConfigDialog();
            return;
        case CoderBoxCommand::FileExit:
            app.RequestExit();   // asks about untitled buffers (onApplicationExitRequest)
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

// Push the configured editor font onto every open editor.
void UCCoderBoxApplication::ApplyEditorConfig() {
    const auto& cfg = GetCoderBox().GetConfig();
    for (auto& [path, info] : openEditors) {
        if (info.editor) info.editor->SetFont(cfg.editorFontFamily, cfg.editorFontSize);
    }
}

// Build + show the modal Configuration dialog. OK/Apply write the widget values
// back into CoderBoxConfig, persist them, and apply them live.
void UCCoderBoxApplication::ShowConfigDialog() {
    const auto& cfg = GetCoderBox().GetConfig();

    configDialog_ = std::make_shared<UCConfigDialog>();
    // Seed values BEFORE Build() so the dialog applies them to its widgets while
    // the content subtree is still detached (see UCConfigDialog crash fix).
    configDialog_->SetEditorFontSize(cfg.editorFontSize);
    configDialog_->SetEditorFontFamily(cfg.editorFontFamily);
    configDialog_->SetDebuggerVariablesDisplay(cfg.debuggerVariablesDisplay);
    configDialog_->SetDebuggerVariablesGrouping(cfg.debuggerVariablesGrouping);
#ifdef CODERBOX_DEBUGGER_ENABLED
    {
        auto& registry = UCDebuggerPluginRegistry::Instance();
        auto gdb = registry.GetPlugin(DebuggerType::GDB);
        auto lldb = registry.GetPlugin(DebuggerType::LLDB);
        configDialog_->SetDebugger(cfg.debugger, gdb && gdb->IsAvailable(), lldb && lldb->IsAvailable());
    }
#else
    configDialog_->SetDebugger(cfg.debugger, true, true);
#endif
    configDialog_->SetDebugAdapter(cfg.debugAdapter);
    configDialog_->Build();

    configDialog_->onApply = [this]() {
        auto& c = GetCoderBox().GetConfig();
        c.editorFontSize            = configDialog_->GetEditorFontSize();
        c.editorFontFamily          = configDialog_->GetEditorFontFamily();
        c.debuggerVariablesDisplay  = configDialog_->GetDebuggerVariablesDisplay();
        c.debuggerVariablesGrouping = configDialog_->GetDebuggerVariablesGrouping();
        c.debugger                  = configDialog_->GetDebugger();
        c.debugAdapter              = configDialog_->GetDebugAdapter();
        GetCoderBox().SaveConfig();
        ApplyEditorConfig();
#ifdef CODERBOX_DEBUGGER_ENABLED
        if (debugView) {
            debugView->SetVariablesDisplayMode(
                static_cast<TreeDisplayMode>(c.debuggerVariablesDisplay));
            debugView->SetVariablesGroupingMode(
                c.debuggerVariablesGrouping == 1
                    ? UCDebugView::VariableGroupingMode::Groups
                    : UCDebugView::VariableGroupingMode::Flat);
        }
#endif
    };

    configDialog_->ShowModal(mainWindow.get());
}

std::string UCCoderBoxApplication::DetectLanguageFromPath(const std::string& path) const {
    const std::string ext = PathToUtf8(PathFromUtf8(path).extension());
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

std::string UCCoderBoxApplication::ResolveSourcePath(const std::string& file) const {
    if (file.empty()) return file;
    fs::path p = PathFromUtf8(file);
    if (!p.is_absolute() && !projectRootPath.empty()) {
        p = PathFromUtf8(projectRootPath) / p;
    }
    // Canonical form (resolves ./ .. and symlinks for the existing prefix) so the
    // same file always maps to one key regardless of how it was referenced —
    // project tree, navigation, or GDB's reported fullname.
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(p, ec);
    return PathToUtf8(ec ? p : canon);
}

std::shared_ptr<UCCoderBoxTextArea>
UCCoderBoxApplication::NavigateToLocation(const std::string& file, int ln, int col) {
    // Try to open/activate by resolved path.
    std::shared_ptr<UCCoderBoxTextArea> e = OpenFile(file);

    // Fallback: GDB may report only a basename (or a path we can't resolve to a
    // regular file). Match an already-open editor by filename so the marker still
    // lands on the right tab.
    if (!e) {
        std::string base = PathToUtf8(PathFromUtf8(file).filename());
        for (auto& kv : openEditors) {
            if (kv.second.editor && PathToUtf8(PathFromUtf8(kv.first).filename()) == base) {
                e = kv.second.editor;
                int idx = IndexOfTab(kv.first);
                if (idx >= 0 && editorTabs) editorTabs->SetActiveTab(idx);
                break;
            }
        }
    }

    if (!e) return nullptr;
    // The view follows the caret when the editor next paints, once the line
    // is laid out; scrolling to it from here, before that, landed the view a
    // character or a line off.
    e->SetCursorPosition(LineColumnIndex{ln - 1, std::max(0, col - 1)});
    SetCursorPosition(ln, std::max(1, col));   // the status bar: a caret moved from here reports to no one
    return e;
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
    const std::string appData = GetEnvVar("APPDATA");   // UTF-8: a user name with an accent
    std::string dir = !appData.empty() ? appData + "\\CoderBox" : std::string(".");
#else
    const std::string home = GetEnvVar("HOME");
    std::string dir = !home.empty() ? home + "/.config/coderbox" : std::string(".");
#endif
    std::error_code ec;
    fs::create_directories(PathFromUtf8(dir), ec);   // best-effort
    return dir + "/search_history.txt";
}

void UCCoderBoxApplication::SaveSearchHistory() {
    std::ofstream out(PathFromUtf8(GetSearchHistoryFilePath()));
    if (!out) return;
    out << "[find]\n";
    for (const auto& s : searchHistory)  out << s << "\n";
    out << "[replace]\n";
    for (const auto& s : replaceHistory) out << s << "\n";
}

void UCCoderBoxApplication::LoadSearchHistory() {
    searchHistory.clear();
    replaceHistory.clear();
    std::ifstream in(PathFromUtf8(GetSearchHistoryFilePath()));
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
    const std::string appData = GetEnvVar("APPDATA");   // UTF-8: a user name with an accent
    std::string dir = !appData.empty() ? appData + "\\CoderBox" : std::string(".");
#else
    const std::string home = GetEnvVar("HOME");
    std::string dir = !home.empty() ? home + "/.config/coderbox" : std::string(".");
#endif
    std::error_code ec;
    fs::create_directories(PathFromUtf8(dir), ec);  // best-effort
    return dir + "/session.json";
}

void UCCoderBoxApplication::SaveSession() {
    if (sessionRestoring) return;

    std::ofstream f(PathFromUtf8(GetSessionFilePath()));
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
    // Files with a name only: an untitled buffer has nothing to reopen.
    f << "  \"openFiles\": [";
    int written = 0, savedActive = -1;
    for (size_t i = 0; i < tabFilePaths.size(); ++i) {
        auto it = openEditors.find(tabFilePaths[i]);
        if (it != openEditors.end() && it->second.isNew) continue;
        if (static_cast<int>(i) == activeIdx) savedActive = written;
        if (written++) f << ", ";
        f << "\"" << esc(tabFilePaths[i]) << "\"";
    }
    activeIdx = savedActive;
    f << "],\n";
    f << "  \"activeTabIndex\": " << activeIdx << "\n";
    f << "}\n";
}

bool UCCoderBoxApplication::LoadSession() {
    std::ifstream f(PathFromUtf8(GetSessionFilePath()));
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

    std::error_code rootError;
    if (root.empty() || !fs::is_directory(PathFromUtf8(root), rootError)) return false;

    sessionRestoring = true;

    // Mirror the File>Open Folder flow: its CMakeLists or .ucproj goes to
    // the business layer so Build/Run work.
    ImportProjectFolder(root);
    OpenProject(root);

    for (const auto& path : files) {
        if (fs::is_regular_file(PathFromUtf8(path), rootError)) {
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

// ===== BUILD CONFIG + CMAKE TARGET SELECTORS =====
// The toolbar "config" (Debug/Release) and "target" (CMake target) dropdowns
// drive the build entirely through the active project's CMakeSettings:
//   - config  -> cmake.SetBuildType() + a CLion-style per-config build dir
//                (cmake-build-debug / cmake-build-release), so switching configs
//                triggers a fresh configure with the right CMAKE_BUILD_TYPE.
//   - target  -> cmake.activeTarget, passed to `cmake --build --target`.
// Selections are persisted per-project in <projectRoot>/.CoderBox/settings.json.

std::string UCCoderBoxApplication::GetProjectSettingsDir() const {
    if (projectRootPath.empty()) return "";
    return projectRootPath + "/.CoderBox";
}

std::string UCCoderBoxApplication::GetProjectSettingsPath() const {
    std::string dir = GetProjectSettingsDir();
    return dir.empty() ? std::string() : dir + "/settings.json";
}

void UCCoderBoxApplication::SaveProjectSettings() const {
    const std::string dir = GetProjectSettingsDir();
    if (dir.empty()) return;
    std::error_code ec;
    fs::create_directories(PathFromUtf8(dir), ec);   // best-effort; creates the .CoderBox root

    std::ofstream f(PathFromUtf8(GetProjectSettingsPath()));
    if (!f) return;

    auto esc = [](const std::string& s) {
        std::string out; out.reserve(s.size());
        for (char c : s) {
            if (c == '\\' || c == '"') out += '\\';
            out += c;
        }
        return out;
    };

    f << "{\n";
    f << "  \"buildConfig\": \"" << esc(buildConfig_) << "\",\n";
    f << "  \"target\": \"" << esc(activeTarget_) << "\",\n";
    f << "  \"watches\": [";
    for (size_t i = 0; i < watchExpressions_.size(); ++i)
        f << (i ? ", " : "") << "\"" << esc(watchExpressions_[i]) << "\"";
    f << "]\n";
    f << "}\n";
}

bool UCCoderBoxApplication::LoadProjectSettings(std::string& config, std::string& target) const {
    const std::string path = GetProjectSettingsPath();
    if (path.empty()) return false;
    std::ifstream f(PathFromUtf8(path));
    if (!f) return false;

    std::stringstream ss; ss << f.rdbuf();
    const std::string blob = ss.str();

    // Minimal "key" : "value" string extractor (handles \" and \\ escapes).
    auto extract = [&](const std::string& key, std::string& out) {
        const std::string needle = "\"" + key + "\"";
        size_t p = blob.find(needle);
        if (p == std::string::npos) return;
        size_t c = blob.find(':', p + needle.size());
        if (c == std::string::npos) return;
        size_t q = blob.find('"', c + 1);
        if (q == std::string::npos) return;
        std::string val;
        for (size_t i = q + 1; i < blob.size(); ++i) {
            if (blob[i] == '\\' && i + 1 < blob.size()) { val += blob[++i]; continue; }
            if (blob[i] == '"') break;
            val += blob[i];
        }
        out = val;
    };

    extract("buildConfig", config);
    extract("target", target);
    return true;
}

std::vector<std::string> UCCoderBoxApplication::LoadProjectWatches() const {
    std::vector<std::string> watches;
    const std::string path = GetProjectSettingsPath();
    if (path.empty()) return watches;
    std::ifstream f(PathFromUtf8(path));
    if (!f) return watches;
    std::stringstream ss; ss << f.rdbuf();
    const std::string blob = ss.str();

    // "watches": ["expr", "expr", ...] (\" and \\ escapes, as written above).
    size_t p = blob.find("\"watches\"");
    if (p == std::string::npos) return watches;
    p = blob.find('[', p);
    if (p == std::string::npos) return watches;
    for (size_t i = p + 1; i < blob.size() && blob[i] != ']'; ++i) {
        if (blob[i] != '"') continue;
        std::string val;
        for (++i; i < blob.size(); ++i) {
            if (blob[i] == '\\' && i + 1 < blob.size()) { val += blob[++i]; continue; }
            if (blob[i] == '"') break;
            val += blob[i];
        }
        if (!val.empty()) watches.push_back(val);
    }
    return watches;
}

void UCCoderBoxApplication::ApplyBuildConfig(const std::string& config, bool persist) {
    // Only Debug / Release are offered; ignore anything else defensively.
    const std::string cfg = (config == "Release") ? "Release" : "Debug";
    buildConfig_ = cfg;

    // Reflect on the dropdown without re-firing its handler.
    if (configDropdown_) {
        configDropdown_->SetSelectedIndex(cfg == "Release" ? 1 : 0, /*runNotifications*/false);
    }

    // Push into the active project's CMake settings so the next build uses it.
    if (auto project = GetCoderBox().GetActiveProject()) {
        project->cmake.SetBuildType(cfg);
        // Per-config build directory (CLion-style): switching Debug<->Release
        // lands in a separate tree, so the auto-configure step re-runs with the
        // correct CMAKE_BUILD_TYPE instead of reusing a stale cache.
        project->cmake.buildDirectory =
            (cfg == "Release") ? "cmake-build-release" : "cmake-build-debug";
    }

    SetStatus("Build configuration: " + cfg);
    if (persist) SaveProjectSettings();
}

void UCCoderBoxApplication::ApplyTarget(const std::string& target, bool persist) {
    activeTarget_ = target;
    if (auto project = GetCoderBox().GetActiveProject()) {
        project->cmake.activeTarget = target;
    }
    if (!target.empty()) SetStatus("Target: " + target);
    if (persist) SaveProjectSettings();
}

void UCCoderBoxApplication::PopulateTargetDropdown(const std::vector<std::string>& targets,
                                                   const std::string& selected) {
    if (!targetDropdown_) return;

    targetDropdown_->ClearItems();
    for (const auto& t : targets) targetDropdown_->AddItem(t);

    // Wire selection to the live item text. (The toolbar builder's helper
    // captures a copy of the initial item list, which would go stale every time
    // we rebuild this list per project — so we own the handler here instead.)
    targetDropdown_->onSelectionChanged =
        [this](int /*idx*/, const DropdownItem& item) {
            ApplyTarget(item.text, /*persist*/true);
        };

    if (targets.empty()) {
        ApplyTarget("", /*persist*/false);
        return;
    }

    // Prefer the requested selection; fall back to the first target.
    int selIdx = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (targets[i] == selected) { selIdx = static_cast<int>(i); break; }
    }
    targetDropdown_->SetSelectedIndex(selIdx, /*runNotifications*/false);
    ApplyTarget(targets[selIdx], /*persist*/false);
}

void UCCoderBoxApplication::RefreshBuildConfigUI() {
    auto project = GetCoderBox().GetActiveProject();

    // The project's watch expressions (any project, CMake or not).
    watchExpressions_ = LoadProjectWatches();
#ifdef CODERBOX_DEBUGGER_ENABLED
    if (debugView) debugView->SetWatchExpressions(watchExpressions_);
#endif

    // No CMake project -> nothing to build with these selectors; clear targets.
    if (!project || !project->cmake.enabled) {
        PopulateTargetDropdown({}, "");
        return;
    }

    // Restore persisted selections (may be empty on first open).
    std::string savedConfig, savedTarget;
    LoadProjectSettings(savedConfig, savedTarget);

    // Build configuration: default Debug when nothing was saved.
    ApplyBuildConfig(savedConfig.empty() ? "Debug" : savedConfig, /*persist*/false);

    // CMake targets: prefer the saved target, then the parser's default
    // (cmake.activeTarget), then the first available target.
    std::vector<std::string> targets = project->GetCMakeTargetNames();
    std::string target = !savedTarget.empty() ? savedTarget : project->cmake.activeTarget;
    PopulateTargetDropdown(targets, target);

    // Write a baseline settings file so .CoderBox exists with the resolved
    // state, even before the user touches a dropdown.
    SaveProjectSettings();
}

// ===== FACTORY =====
std::shared_ptr<UCCoderBoxApplication> CreateCoderBox(const CoderBoxConfiguration& config) {
    auto app = std::make_shared<UCCoderBoxApplication>();
    if (!app->Initialize(config)) return nullptr;
    return app;
}

} // namespace CoderBox
} // namespace UltraCanvas
