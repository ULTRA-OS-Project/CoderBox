// UI/UCCoderBox_Core.h
// CoderBox - UI shell using UltraCanvas
#pragma once

#include "UltraCanvasApplication.h"
#include "UltraCanvasWindow.h"
#include "UltraCanvasMenu.h"
#include "UltraCanvasToolbar.h"
#include "UltraCanvasSplitPane.h"
#include "UltraCanvasTabbedContainer.h"
#include "UltraCanvasTreeView.h"
#include "UltraCanvasTextArea.h"
#include "UltraCanvasTextInput.h"
#include "UltraCanvasLabel.h"
#include "UltraCanvasButton.h"
#include "UltraCanvasCommonTypes.h"
#include "UltraCanvasSearchBar.h"  // SearchBarMode + UltraCanvasSearchBar
#include "UCCoderBoxTextArea.h"     // UCCoderBoxTextArea::ContextClick
#include "UCCoderBoxTheme.h"        // CoderBoxLook, the theme
#include "../Build/IUCCompilerPlugin.h"  // OutputTabType, CompilerMessage
#ifdef CODERBOX_DEBUGGER_ENABLED
#include "../Debug/Types/UCDebugStructs.h"  // DebugSessionState, StopReason, SourceLocation
#endif

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <map>
#include <mutex>

namespace UltraCanvas {
class UltraCanvasGoToLineDialog;   // UltraCanvasGoToLineDialog.h, where the library has it
namespace CoderBox {
class UCTestDebugger;

class UCCoderBoxProject;
class UCDebugView;
class UCCoderBoxTextArea;
class UCConfigDialog;
class UCNewProjectDialog;
class UCProjectPropertiesDialog;

// ===== MENU/TOOLBAR COMMAND IDS =====
enum class CoderBoxCommand {
    NoOp = 0,

    // File
    FileNewProject, FileNewFile, FileOpen, FileOpenProject,
    FileSave, FileSaveAs, FileSaveAll, FileCloseFile, FileCloseProject,
    FileConfiguration, FileExit,

    // Edit
    EditUndo, EditRedo, EditCut, EditCopy, EditPaste,
    EditFind, EditFindInEditor, EditReplace, EditGoToLine,

    // View
    ViewProjectTree, ViewOutputConsole, ViewToolbar, ViewStatusBar,

    // Build
    BuildBuild, BuildRebuild, BuildClean,
    BuildRun,        // build (if needed), then run
    BuildRunOnly,    // run the last built program without building
    BuildDebug, BuildStop,
    BuildNextError, BuildPreviousError,
    BuildCMakeConfigure, BuildCMakeBuild,

    // Project
    ProjectAddFile, ProjectAddFolder, ProjectRemoveFile,
    ProjectRefresh, ProjectProperties,

    // Test: the project's program, as Google Test or Catch2 tests
    TestRunAll, TestRunFailed, TestDebug, TestStop,

    // Tools
    ToolsLuaConsole,

    // Help
    HelpAbout
};

// ===== IDE CONFIGURATION =====
struct CoderBoxConfiguration {
    int windowWidth = 1220;
    int windowHeight = 720;
    std::string windowTitle = "CoderBox";
    // The look for this run from the command line (--light, --dark), over
    // the saved View > Theme choice; empty: the saved choice.
    std::string lookOverride;
    bool highContrast = false;   // --highcontrast: the high-contrast look (dark unless --light)
};

// OutputTabType is defined in Build/IUCCompilerPlugin.h

// ===== OPEN EDITOR =====
struct EditorTabInfo {
    std::string filePath;
    std::string fileName;
    bool isModified = false;   // user has typed since last save/load
    bool isSaved    = true;    // file is in sync with disk
    bool isNew      = false;   // File>New File buffer, never written to disk
    std::shared_ptr<UCCoderBoxTextArea> editor;
};

// ===== MAIN APPLICATION =====
// Owns the UltraCanvas application, the main window, and the IDE layout.
// Does NOT inherit from UltraCanvasApplication — composition is cleaner here.
class UCCoderBoxApplication {
public:
    UCCoderBoxApplication();
    ~UCCoderBoxApplication();

    bool Initialize(const CoderBoxConfiguration& config);
    int  Run();
    void Shutdown();

    // File/project
    void OpenProject(const std::string& projectPath);
    // Hands a folder's project to the business layer, so Build and Run work:
    // its CMakeLists.txt, else its .ucproj (a project in a language a plugin
    // builds). Called before OpenProject wherever a folder opens
    void ImportProjectFolder(const std::string& folder);
    // Opens (or activates if already open) the file and returns its editor, or
    // nullptr if it can't be opened.
    std::shared_ptr<UCCoderBoxTextArea> OpenFile(const std::string& filePath);
    void SaveCurrentFile();                         // Save As for an untitled buffer
    // Every open file with a name; with `includeUntitled`, Save As for each
    // untitled buffer too (File > Save All; a build leaves them).
    void SaveAllFiles(bool includeUntitled = false);

    // Output console
    void WriteBuildOutput(const std::string& text);
    void WriteError(const std::string& filePath, int line, int column, const std::string& message);
    void WriteWarning(const std::string& filePath, int line, int column, const std::string& message);
    void WriteApplicationOutput(const std::string& text);
    void ClearOutput();
    void SetActiveOutputTab(OutputTabType type);

    // Status bar
    void SetStatus(const std::string& message);
    // Right-click menu of an editor: Cut / Copy / Paste, Toggle Breakpoint,
    // Run to Cursor, Add to Watches.
    void ShowEditorContextMenu(const std::shared_ptr<UCCoderBoxTextArea>& editor,
                               const std::string& filePath,
                               const UCCoderBoxTextArea::ContextClick& click);
    void SetCursorPosition(int line, int column);
    void SetErrorCounts(int errors, int warnings);

    // Theme: the look (View > Theme), saved in the settings; the theme is
    // rebuilt and every element re-styles.
    void SetLook(CoderBoxLook look);
    CoderBoxLook GetLook() const { return look_; }

    // Schedule `task` to run on the UI thread. Safe to call from any thread.
    // Wakes the event loop so the task is processed promptly.
    void PostToUIThread(std::function<void()> task);

    // Show a modal error alert for a fatal condition. Safe to call from any
    // thread — it marshals onto the UI thread internally. The message is also
    // echoed to the debug console so there's a persistent record.
    void ShowErrorAlert(const std::string& title, const std::string& message);

#ifdef CODERBOX_DEBUGGER_ENABLED
    // Debugger integration. StartDebugSession launches the built binary under
    // GDB; the On* handlers are invoked (on the UI thread) from UCDebugManager
    // callbacks marshaled in main.cpp.
    void StartDebugSession();
    void OnDebugStateChanged(DebugSessionState state);
    void OnDebugStopped(StopReason reason, const SourceLocation& loc);
    void OnDebugContinued();
    void WriteDebugConsole(const std::string& text);  // GDB/program output → Application tab
#endif

    // Session persistence — last opened folder + open editor tabs + active tab.
    // Saved to ~/.config/coderbox/session.json on every state change and on
    // shutdown; restored at next launch when no CLI path is given.
    void SaveSession();
    bool LoadSession();   // returns true if a project was restored

    // Callbacks
    std::function<void(CoderBoxCommand)> onCommand;
    std::function<void(const std::string&)> onFileOpened;

private:
    void CreateMainWindow();
    void CreateMenuBar();
    void PopulateMenuBar();
    void CreateToolbar();
    void CreateLayout();
    void InstallMenuShortcuts();        // the menu's Ctrl+F, Ctrl+S, ... as keys
    std::string pendingChord_;          // the first key of "Ctrl+K Ctrl+O", until the second
#ifdef CODERBOX_DEBUGGER_ENABLED
    void WireDebugView();                                   // toolbar + frame-selection callbacks
    void InstallDebugHotkeys();         // window-global F7/F8/Shift+F8/F9/Shift+F9
    void HotkeyStartOrRestartDebug();   // Shift+F9
    void ToggleBreakpointAt(const std::string& filePath, int line);  // gutter click
    void RefreshEditorBreakpoints(const std::string& filePath);      // sync dots from manager
    void SetExecutionLineOn(const std::shared_ptr<UCCoderBoxTextArea>& ed, int line);  // current-line marker
    void ClearExecutionLine();
    void ShowFrameSource(const StackFrame& f);  // editor marker + status for a frame
    void AddWatchFromEditor(const std::string& expr);  // editor menu > Add to Watches
    void RunToLine(const std::string& filePath, int line);  // editor menu > Run to Cursor
#endif
    void PopulateProjectTreeFromFolder(const std::string& folderPath);
    void DispatchCommand(CoderBoxCommand cmd);

    // ----- The menu commands (UCCoderBox_Commands.cpp) -----
    // An editor tab for `key` (a file's path, or "Untitled-N"); its handlers
    // find the editor's key when they run, so Save As can rename it.
    std::shared_ptr<UCCoderBoxTextArea> AddEditorTab(const std::string& key, const std::string& title,
                                                     const std::string& content);
    std::string KeyOfEditor(const UltraCanvasUIElement* editor) const;   // "" when not an open editor
    std::shared_ptr<UCCoderBoxTextArea> ActiveEditor() const;
    void NewUntitledFile();
    bool SaveFileAs(const std::string& key);   // false: cancelled, or it could not be written
    bool CloseEditor(const std::string& key);  // false: the person kept it open
    bool CloseAllEditors();
    bool ConfirmUntitledBeforeExit();          // false: the person cancelled
    bool OnEditorTabClose(int index);          // editorTabs->onTabClose
    void NewProject();
    void CloseProject();
    void RunEditCommand(CoderBoxCommand cmd);  // Undo ... Paste on the focused text
    bool CanRun(CoderBoxCommand cmd) const;    // false: a menu shows it greyed out
    void RefreshUndoRedoButtons();             // the toolbar's Undo / Redo follow CanRun
    // Right-click on the toolbar's Undo / Redo: the steps, newest first, each
    // named by what it changed; choosing one undoes (redoes) up to it.
    void ShowUndoHistoryMenu(bool redo, const std::shared_ptr<UltraCanvasUIElement>& button);
    UltraCanvasTextArea* UndoTarget() const;   // the text Undo / Redo act on
    void GoToLine();
    bool IsShown(CoderBoxCommand viewCommand) const;
    void SetShown(CoderBoxCommand viewCommand, bool show);
    void ApplyViewSettings();                  // the saved View choices, at start
    void GoToError(int step);                  // Next (+1) / Previous (-1) Error
    std::string SelectedTreePath() const;      // the project tree's selection, "" for none
    void AddToProject(bool folder);
    void RemoveFromProject();
    void RefreshProjectTree();                 // reread the folder, keeping what was expanded
    void ShowProjectProperties();
    void ShowCompilerProjectProperties(std::shared_ptr<UCCoderBoxProject> project, int files);
    void ShowAbout();
    int untitledCount_ = 0;
    bool exitConfirmed_ = false;    // ConfirmUntitledBeforeExit said yes: quitting
    int errorLine_ = -1;            // the Errors tab line Next / Previous Error stand on
    bool navigatingError_ = false;  // Next / Previous Error is moving the Errors caret
    double treePaneWeight_ = 0.25;  // the tree's share while it is hidden
    double outputPaneWeight_ = 0.30;
    CSSLayout::DisplayType toolbarDisplay_ = CSSLayout::DisplayType::Flex;   // while shown
    CSSLayout::DisplayType statusBarDisplay_ = CSSLayout::DisplayType::Flex;

    // ----- Configuration dialog + settings application -----
    // ShowConfigDialog builds/shows the modal Configuration dialog and, on
    // OK/Apply, writes the widget values into CoderBoxConfig, persists them
    // (SaveConfig), and applies them live. ApplyEditorConfig pushes the current
    // editor font settings onto every open editor.
    void ShowConfigDialog();
    void ApplyEditorConfig();
    std::shared_ptr<UltraCanvasTextArea> MakeOutputArea();
    std::string DetectLanguageFromPath(const std::string& path) const;

    // Click-to-navigate from output console.
    bool ParseErrorLocation(const std::string& line,
                            std::string& file, int& ln, int& col) const;
    // Opens/activates the file, scrolls to ln:col, and returns the editor (or
    // nullptr). Falls back to matching an already-open editor by filename when
    // the path can't be resolved (e.g. GDB reported only a basename).
    std::shared_ptr<UCCoderBoxTextArea> NavigateToLocation(const std::string& file, int ln, int col);
    // Absolutize a (possibly project-relative) source path so it matches the
    // keys used in openEditors. Used by navigation and by debug markers.
    std::string ResolveSourcePath(const std::string& file) const;

    // Per-tab tooltip + state-coloured marker. Mirrors Texter's
    // FormatFullTabTooltip / UpdateTabBadge.
    int  IndexOfTab(const std::string& filePath) const;
    std::string FormatTabTooltip(const std::string& filePath) const;
    void UpdateTabBadge(const std::string& filePath);
    void RefreshTabVisuals(const std::string& filePath);
    void MarkFileModified(const std::string& filePath);
    void MarkFileSaved(const std::string& filePath);

    // Session helpers.
    std::string GetSessionFilePath() const;
    bool sessionRestoring = false;   // suppress SaveSession() during LoadSession()

    // ----- Build config + CMake target selectors -----
    // The two toolbar dropdowns ("config" = Debug/Release, "target" = CMake
    // target) drive the build via the active project's CMakeSettings. Their
    // state is persisted per-project in <projectRoot>/.CoderBox/settings.json.
    // Called after a project opens: repopulate the target list and restore the
    // saved config/target (or fall back to defaults), syncing both into the
    // active project so Build/Run use them.
    void RefreshBuildConfigUI();
    void PopulateTargetDropdown(const std::vector<std::string>& targets,
                                const std::string& selected);
    // Apply a selection into the active project (+ dropdown reflection). When
    // persist is true, also rewrite the .CoderBox settings file.
    void ApplyBuildConfig(const std::string& config, bool persist);
    void ApplyTarget(const std::string& target, bool persist);
    std::string GetProjectSettingsDir() const;   // <projectRoot>/.CoderBox
    std::string GetProjectSettingsPath() const;  // .../settings.json
    void SaveProjectSettings() const;
    bool LoadProjectSettings(std::string& config, std::string& target) const;
    std::vector<std::string> LoadProjectWatches() const;   // "watches" in settings.json

    // ----- Find / Replace search bars -----
    // Build one overlay bar wired to a fixed TabbedContainer; its callbacks resolve
    // that container's active TextArea live (so in-container tab switches retarget).
    std::shared_ptr<UltraCanvasSearchBar> BuildSearchBar(
        const std::string& id,
        std::shared_ptr<UltraCanvasTabbedContainer> tabs,
        bool allowReplace);
    void ShowSearchBar(const std::shared_ptr<UltraCanvasSearchBar>& bar,
                       const std::shared_ptr<UltraCanvasTabbedContainer>& tabs,
                       SearchBarMode mode);
    void HideSearchBar(const std::shared_ptr<UltraCanvasSearchBar>& bar,
                       const std::shared_ptr<UltraCanvasTabbedContainer>& tabs);
    // Active TextArea of a TabbedContainer (editor or output).
    std::shared_ptr<UltraCanvasTextArea> ActiveTextAreaOf(
        const std::shared_ptr<UltraCanvasTabbedContainer>& tabs) const;
    void RefreshMatchCount(UltraCanvasSearchBar* bar,
                           const std::shared_ptr<UltraCanvasTabbedContainer>& tabs);
    void SyncHistoryFrom(UltraCanvasSearchBar* source);  // share history across bars + persist

    std::string GetSearchHistoryFilePath() const;
    void SaveSearchHistory();
    void LoadSearchHistory();


    CoderBoxConfiguration configuration;
    CoderBoxLook look_ = CoderBoxLook::System;
    bool highContrast_ = false;
    int themeHandlerId_ = 0;
    // CoderBox's colours that are not an element's own: the status bar, the
    // output panes' caret line, the toolbar's icons. At start and on every
    // theme change.
    void ApplyCoderBoxColors(const UltraCanvasTheme& theme);

    UltraCanvasApplication app;
    std::shared_ptr<UltraCanvasWindow> mainWindow;
    std::shared_ptr<UltraCanvasMenu> menuBar;
    std::shared_ptr<UltraCanvasMenu> editorMenu_;
    std::shared_ptr<UltraCanvasMenu> undoHistoryMenu_;   // right-click on Undo / Redo   // right-click menu of the editor
    std::shared_ptr<UltraCanvasToolbar> toolbar;
    std::shared_ptr<UltraCanvasButton> debugButton_;  // toggles Debug<->Stop (icon, tooltip)
    // Greyed out while there is nothing to undo / redo where Undo / Redo act
    // (RefreshUndoRedoButtons, once per pass of the event loop).
    std::shared_ptr<UltraCanvasButton> undoButton_, redoButton_;
    bool debugSessionLive_ = false;                   // the Debug button shows Stop
    std::shared_ptr<UltraCanvasDropdown> configDropdown_;  // Debug / Release
    std::shared_ptr<UltraCanvasDropdown> targetDropdown_;  // CMake target
    std::string buildConfig_ = "Debug";   // current build configuration
    std::string activeTarget_;            // current CMake target name
    std::vector<std::string> watchExpressions_;  // Watches tab, saved with the project
    std::shared_ptr<UltraCanvasSplitPane> mainVerticalSplit;    // outer: [tree|editor] over output
    std::shared_ptr<UltraCanvasSplitPane> mainHorizontalSplit;  // inner top: tree | editor
    std::shared_ptr<UltraCanvasTreeView> projectTree;
    std::shared_ptr<UltraCanvasTabbedContainer> editorTabs;
    std::shared_ptr<UltraCanvasTabbedContainer> outputConsole;
    std::shared_ptr<UltraCanvasContainer> statusBarContainer;
    std::shared_ptr<UltraCanvasLabel> statusLabel;
    std::shared_ptr<UltraCanvasLabel> positionLabel;
    std::shared_ptr<UltraCanvasLabel> errorCountLabel;

    // ----- Find / Replace -----
    // Two independent overlay bars, each parented to its own host: the main editor
    // bar (Find+Replace over editorTabs) and the output bar (Find only over the
    // read-only outputConsole). Both share one history.
    std::shared_ptr<UltraCanvasSearchBar> editorSearchBar;
    std::shared_ptr<UltraCanvasSearchBar> outputSearchBar;
    std::shared_ptr<UltraCanvasContainer> editorHost;  // flex column wrapping editorTabs
    std::shared_ptr<UltraCanvasContainer> outputHost;  // flex column wrapping outputConsole
    std::vector<std::string> searchHistory;
    std::vector<std::string> replaceHistory;

    std::shared_ptr<UltraCanvasTextArea> buildOutput;
    std::shared_ptr<UltraCanvasTextArea> errorsOutput;
    std::shared_ptr<UltraCanvasTextArea> warningsOutput;
    std::shared_ptr<UltraCanvasTextArea> messagesOutput;
    std::shared_ptr<UltraCanvasTextArea> applicationOutput;
    std::shared_ptr<UltraCanvasTextArea> debugTabOutput;   // fallback when debugger disabled

    // The Test menu's runs, their results in the Tests tab (a failure's
    // file:line opens it), and Tools > Lua Console's tab: a Lua session with
    // a line to type in (UI/UCCoderBox_Tools.cpp)
    void CreateToolTabs();
    void RunProjectTests(CoderBoxCommand how);
    void StopProjectTests();
    bool TestsRunning() const;
    bool TestsFailedLastRun() const;
    void ShowLuaConsole();
    void SendLuaLine(const std::string& line);
    std::shared_ptr<UltraCanvasTextArea> testsOutput;
    int testsTabIndex = -1;
    std::shared_ptr<UltraCanvasContainer> luaConsole;
    std::shared_ptr<UltraCanvasTextArea> luaOutput;
    std::shared_ptr<UltraCanvasTextInput> luaInput;
    int luaTabIndex = -1;
    std::shared_ptr<UCTestDebugger> testDebugger_;   // made at the first run

    int debugTabIndex = -1;   // index of the "Debug" tab in outputConsole
#ifdef CODERBOX_DEBUGGER_ENABLED
    std::shared_ptr<UCDebugView> debugView;
    std::weak_ptr<UCCoderBoxTextArea> execMarkerEditor_;  // editor showing the exec-line marker
    int autoStepOutCount_ = 0;   // step-filter guard: auto step-outs of source-less frames
#endif

    std::map<std::string, EditorTabInfo> openEditors;
    std::vector<std::string> tabFilePaths;   // tab index → file path (insertion order)
    std::string activeFilePath;
    std::string projectRootPath;

    // Configuration dialog (kept alive across opens; also owned by DialogManager
    // while shown).
    std::shared_ptr<UCConfigDialog> configDialog_;
    // Edit > Go to Line (kept alive while it shows).
    std::shared_ptr<UltraCanvasGoToLineDialog> goToLineDialog_;
    // File > New Project (kept alive while it shows), and the language it
    // offers first next time: the one picked last
    std::shared_ptr<UCNewProjectDialog> newProjectDialog_;
    std::shared_ptr<UCProjectPropertiesDialog> projectPropertiesDialog_;
    int lastNewProjectLanguage_ = 0;
};

// Factory
std::shared_ptr<UCCoderBoxApplication> CreateCoderBox(const CoderBoxConfiguration& config = {});

} // namespace CoderBox
} // namespace UltraCanvas
