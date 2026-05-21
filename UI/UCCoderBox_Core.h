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
#include "UltraCanvasLabel.h"
#include "UltraCanvasButton.h"
#include "UltraCanvasCommonTypes.h"
#include "../Build/IUCCompilerPlugin.h"  // OutputTabType, CompilerMessage

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <map>
#include <mutex>

namespace UltraCanvas {
namespace CoderBox {

class UCCoderBoxProject;

// ===== MENU/TOOLBAR COMMAND IDS =====
enum class CoderBoxCommand {
    NoOp = 0,

    // File
    FileNewProject, FileNewFile, FileOpen, FileOpenProject,
    FileSave, FileSaveAs, FileSaveAll, FileCloseFile, FileCloseProject, FileExit,

    // Edit
    EditUndo, EditRedo, EditCut, EditCopy, EditPaste,
    EditFind, EditReplace, EditGoToLine,

    // View
    ViewProjectTree, ViewOutputConsole, ViewToolbar, ViewStatusBar,

    // Build
    BuildBuild, BuildRebuild, BuildClean, BuildBuildFile,
    BuildRun, BuildDebug, BuildStop,
    BuildNextError, BuildPreviousError,
    BuildCMakeConfigure, BuildCMakeBuild,

    // Project
    ProjectAddFile, ProjectAddFolder, ProjectRemoveFile,
    ProjectRefresh, ProjectProperties,

    // Help
    HelpAbout
};

// ===== IDE THEME =====
struct CoderBoxTheme {
    Color windowBackground   = Color(30, 30, 30);
    Color panelBackground    = Color(37, 37, 38);
    Color editorBackground   = Color(30, 30, 30);
    Color menuBarBackground  = Color(60, 60, 60);
    Color toolbarBackground  = Color(60, 60, 60);
    Color statusBarBackground = Color(0, 122, 204);
    Color tabBarBackground   = Color(45, 45, 45);
    Color textColor          = Color(204, 204, 204);
    Color activeTextColor    = Color(255, 255, 255);
    Color accentColor        = Color(0, 122, 204);
    Color hoverColor         = Color(80, 80, 80);
    Color selectedColor      = Color(9, 71, 113);
    Color errorColor         = Color(229, 20, 0);
    Color warningColor       = Color(240, 173, 78);
    Color successColor       = Color(78, 201, 176);
    Color dividerColor       = Color(60, 60, 60);

    static CoderBoxTheme Dark();
    static CoderBoxTheme Light();
};

// ===== IDE CONFIGURATION =====
struct CoderBoxConfiguration {
    int windowWidth = 1220;
    int windowHeight = 720;
    std::string windowTitle = "CoderBox";
    bool darkTheme = false;
};

// OutputTabType is defined in Build/IUCCompilerPlugin.h

// ===== OPEN EDITOR =====
struct EditorTabInfo {
    std::string filePath;
    std::string fileName;
    bool isModified = false;
    std::shared_ptr<UltraCanvasTextArea> editor;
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
    void OpenFile(const std::string& filePath);
    void SaveCurrentFile();
    void SaveAllFiles();

    // Output console
    void WriteBuildOutput(const std::string& text);
    void WriteError(const std::string& filePath, int line, int column, const std::string& message);
    void WriteWarning(const std::string& filePath, int line, int column, const std::string& message);
    void WriteApplicationOutput(const std::string& text);
    void ClearOutput();
    void SetActiveOutputTab(OutputTabType type);

    // Status bar
    void SetStatus(const std::string& message);
    void SetCursorPosition(int line, int column);
    void SetErrorCounts(int errors, int warnings);

    // Theme
    void ApplyTheme(const CoderBoxTheme& theme);

    // Schedule `task` to run on the UI thread. Safe to call from any thread.
    // Wakes the event loop so the task is processed promptly.
    void PostToUIThread(std::function<void()> task);

    // Callbacks
    std::function<void(CoderBoxCommand)> onCommand;
    std::function<void(const std::string&)> onFileOpened;

private:
    void CreateMainWindow();
    void CreateMenuBar();
    void CreateToolbar();
    void CreateLayout();
    void PopulateProjectTreeFromFolder(const std::string& folderPath);
    void DispatchCommand(CoderBoxCommand cmd);
    std::shared_ptr<UltraCanvasTextArea> MakeOutputArea();
    std::string DetectLanguageFromPath(const std::string& path) const;
    void DrainUITasks();   // runs on UI thread

    // Click-to-navigate from output console.
    bool ParseErrorLocation(const std::string& line,
                            std::string& file, int& ln, int& col) const;
    void NavigateToLocation(const std::string& file, int ln, int col);

    std::mutex uiTaskMutex;
    std::vector<std::function<void()>> uiTaskQueue;

    CoderBoxConfiguration configuration;
    CoderBoxTheme currentTheme;

    UltraCanvasApplication app;
    std::shared_ptr<UltraCanvasWindow> mainWindow;
    std::shared_ptr<UltraCanvasMenu> menuBar;
    std::shared_ptr<UltraCanvasToolbar> toolbar;
    std::shared_ptr<UltraCanvasSplitPane> mainHorizontalSplit;
    std::shared_ptr<UltraCanvasSplitPane> editorVerticalSplit;
    std::shared_ptr<UltraCanvasTreeView> projectTree;
    std::shared_ptr<UltraCanvasTabbedContainer> editorTabs;
    std::shared_ptr<UltraCanvasTabbedContainer> outputConsole;
    std::shared_ptr<UltraCanvasLabel> statusLabel;
    std::shared_ptr<UltraCanvasLabel> positionLabel;
    std::shared_ptr<UltraCanvasLabel> errorCountLabel;

    std::shared_ptr<UltraCanvasTextArea> buildOutput;
    std::shared_ptr<UltraCanvasTextArea> errorsOutput;
    std::shared_ptr<UltraCanvasTextArea> warningsOutput;
    std::shared_ptr<UltraCanvasTextArea> messagesOutput;
    std::shared_ptr<UltraCanvasTextArea> applicationOutput;
    std::shared_ptr<UltraCanvasTextArea> debugTabOutput;

    std::map<std::string, EditorTabInfo> openEditors;
    std::vector<std::string> tabFilePaths;   // tab index → file path (insertion order)
    std::string activeFilePath;
    std::string projectRootPath;
};

// Factory
std::shared_ptr<UCCoderBoxApplication> CreateCoderBox(const CoderBoxConfiguration& config = {});

} // namespace CoderBox
} // namespace UltraCanvas
