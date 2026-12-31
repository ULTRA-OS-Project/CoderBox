// UI/UCCoderBox_Commands.cpp
// CoderBox - the menu commands that act in the window: new, Save As and
// closing editors; new and closed projects; Undo ... Paste and Go to Line;
// showing and hiding the window's parts; walking the build's errors; adding,
// removing and refreshing the project's files; the project's properties and
// About. DispatchCommand (UCCoderBox_Core.cpp) sends each one here; the build
// commands go on to the business layer (main.cpp).
#include "UCCoderBox_Core.h"
#include "UCCoderBoxTextArea.h"
#include "UCMarkupText.h"
#include "UCNewProjectDialog.h"
#include "UCProjectPropertiesDialog.h"
#include "UltraCanvasNativeDialogs.h"
#include "UltraCanvasTextInput.h"
#include "UltraCanvasTrash.h"
// Go to Line in a window of CoderBox's own where the library has the dialog;
// the system's input box with an UltraCanvas that predates it.
#if __has_include("UltraCanvasGoToLineDialog.h")
#include "UltraCanvasGoToLineDialog.h"
#define CODERBOX_HAS_GOTOLINE_DIALOG 1
#endif
#include "../Project/UCCoderBoxProject.h"
#include "../Build/UCPathUtf8.h"
#include "../CoderBox.h"
#ifdef CODERBOX_DEBUGGER_ENABLED
#include "../Debug/Core/UCDebugManager.h"
#endif

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace UltraCanvas {
namespace CoderBox {

namespace {

// "Untitled-1", "main.cpp": the name a buffer shows.
std::string FileNameOf(const std::string& path) {
    return PathToUtf8(PathFromUtf8(path).filename());
}

// A name for a new file or folder: one or more path parts under the project,
// without "..", a leading "/" or characters no file system takes.
bool IsUsableRelativeName(const std::string& name) {
    if (name.empty() || name.front() == '/' || name.front() == '\\') return false;
    if (name.find_first_of(":*?\"<>|") != std::string::npos) return false;
    for (const auto& part : PathFromUtf8(name)) {
        if (part == "..") return false;
    }
    return true;
}

// A CMake target and project name: letters, digits, "_" and "-".
bool IsUsableProjectName(const std::string& name) {
    if (name.empty()) return false;
    return std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    });
}

} // namespace

// ===== EDITOR TABS =====

std::shared_ptr<UCCoderBoxTextArea> UCCoderBoxApplication::AddEditorTab(const std::string& key,
                                                                        const std::string& title,
                                                                        const std::string& content) {
    auto editor = std::make_shared<UCCoderBoxTextArea>("editor_" + title, 0, 0, 600, 400);
    editor->SetText(content);   // ground, gutter and syntax colours: the theme's
    editor->SetHighlightCurrentLine(true);
    editor->SetShowLineNumbers(true);
    // Syntax highlighting is always on for the code editor; the tokenizer
    // auto-detects the language by filename and falls back to plain text
    // when the extension is unknown.
    editor->SetProgrammingLanguageByFilename(title);
    editor->SetHighlightSyntax(true);
    const auto& cfg = GetCoderBox().GetConfig();
    editor->SetFont(cfg.editorFontFamily, cfg.editorFontSize);

    // Mirror caret position into the status bar (1-based for display).
    editor->SetOnCursorPositionChanged([this](const LineColumnIndex& pos) {
        SetCursorPosition(pos.lineIndex + 1, pos.columnIndex + 1);
    });
    // The handlers below look the editor's key up when they run: Save As
    // gives an untitled buffer (or any file) a new one.
    std::weak_ptr<UCCoderBoxTextArea> weakEditor = editor;
    // Detect user edits - flip the tab marker to "modified" (red). Installed
    // *after* SetText above so the initial load doesn't trip it.
    editor->SetOnTextChanged([this, weakEditor](const std::string&) {
        if (auto ed = weakEditor.lock()) MarkFileModified(KeyOfEditor(ed.get()));
    });
#ifdef CODERBOX_DEBUGGER_ENABLED
    // Clicking the line-number gutter toggles a breakpoint on that line - in
    // a file with a name; an untitled buffer cannot be built or debugged.
    editor->onGutterClicked = [this, weakEditor](int line) {
        auto ed = weakEditor.lock();
        if (!ed) return;
        const std::string key = KeyOfEditor(ed.get());
        auto it = openEditors.find(key);
        if (it == openEditors.end() || it->second.isNew) {
            SetStatus("Save the file to set breakpoints in it");
            return;
        }
        ToggleBreakpointAt(key, line);
    };
#endif
    // Right-click in the text: Cut / Copy / Paste and the debugger's actions.
    editor->onContextMenu = [this, weakEditor](const UCCoderBoxTextArea::ContextClick& click) {
        if (auto ed = weakEditor.lock()) ShowEditorContextMenu(ed, KeyOfEditor(ed.get()), click);
    };

    if (editorTabs) {
        editorTabs->AddTab(title, editor);
        tabFilePaths.push_back(key);
        editorTabs->SetActiveTab(editorTabs->GetTabCount() - 1);
    }

    EditorTabInfo info;
    info.filePath = key;
    info.fileName = title;
    info.editor   = editor;
    openEditors[key] = info;
    activeFilePath = key;

    // Initial visuals: green Saved dot + full-path tooltip.
    RefreshTabVisuals(key);
    return editor;
}

std::string UCCoderBoxApplication::KeyOfEditor(const UltraCanvasUIElement* editor) const {
    if (!editor) return {};
    for (const auto& [key, info] : openEditors) {
        if (info.editor.get() == editor) return key;
    }
    return {};
}

std::shared_ptr<UCCoderBoxTextArea> UCCoderBoxApplication::ActiveEditor() const {
    auto it = openEditors.find(activeFilePath);
    return it == openEditors.end() ? nullptr : it->second.editor;
}

void UCCoderBoxApplication::NewUntitledFile() {
    const std::string name = "Untitled-" + std::to_string(++untitledCount_);
    auto editor = AddEditorTab(name, name, "");
    auto& info = openEditors[name];
    info.isNew   = true;   // orange marker, "Never saved"; Save asks for a name
    info.isSaved = false;
    RefreshTabVisuals(name);
    editor->SetFocus(true);
    SetStatus("New file: " + name + " - Save names it");
}

bool UCCoderBoxApplication::SaveFileAs(const std::string& key) {
    auto it = openEditors.find(key);
    if (it == openEditors.end() || !it->second.editor) return false;

    // Where the dialog opens: the file's own folder, or for an untitled
    // buffer the project.
    const std::string folder = it->second.isNew ? projectRootPath : PathToUtf8(PathFromUtf8(key).parent_path());
    const std::string chosen = UltraCanvasNativeDialogs::SaveFile(
        "Save As", {}, folder, it->second.fileName, mainWindow.get());
    if (chosen.empty()) return false;

    const std::string path = ResolveSourcePath(chosen);
    if (path != key && openEditors.count(path)) {
        UltraCanvasNativeDialogs::ShowError("“" + FileNameOf(path) + "” is open in another tab. Close it there first.",
                                            "Save As", mainWindow.get());
        return false;
    }
    std::ofstream out(PathFromUtf8(path), std::ios::binary);
    out << it->second.editor->GetText();
    if (!out) {
        UltraCanvasNativeDialogs::ShowError("Could not write " + path + ".", "Save As", mainWindow.get());
        return false;
    }
    out.close();

    if (path != key) {
        // The buffer is now that file: its key, its tab, its language.
        auto node = openEditors.extract(key);
        node.key() = path;
        node.mapped().filePath = path;
        node.mapped().fileName = FileNameOf(path);
        auto editor = node.mapped().editor;
        openEditors.insert(std::move(node));
        const int idx = IndexOfTab(key);
        if (idx >= 0) {
            tabFilePaths[idx] = path;
            if (editorTabs) editorTabs->SetTabTitle(idx, FileNameOf(path));
        }
        editor->SetProgrammingLanguageByFilename(FileNameOf(path));
        if (activeFilePath == key) activeFilePath = path;
    }
    MarkFileSaved(path);
    // A file saved into the project shows in its tree.
    if (!projectRootPath.empty() && path.rfind(projectRootPath, 0) == 0) RefreshProjectTree();
    SetStatus("Saved: " + path);
    SaveSession();
    return true;
}

// Closing a tab: a named file is saved first when it changed, as CoderBox
// always did; an untitled buffer with text asks whether to save it. Returns
// false to keep the tab.
bool UCCoderBoxApplication::OnEditorTabClose(int idx) {
    if (idx < 0 || idx >= (int)tabFilePaths.size()) return true;
    std::string key = tabFilePaths[idx];

    auto it = openEditors.find(key);
    if (it != openEditors.end() && it->second.editor) {
        if (it->second.isNew) {
            if (it->second.isModified && !it->second.editor->GetText().empty()) {
                const DialogResult answer = UltraCanvasNativeDialogs::ShowQuestion(
                    "Save “" + it->second.fileName + "” before closing it?",
                    "Close File", DialogButtons::YesNoCancel, mainWindow.get());
                if (answer == DialogResult::Yes) {
                    if (!SaveFileAs(key)) return false;   // cancelled the name: keep it open
                    key = tabFilePaths[idx];               // saved under its new name
                } else if (answer != DialogResult::No) {
                    return false;                          // Cancel, or the dialog closed
                }
            }
        } else if (it->second.isModified) {
            std::ofstream out(PathFromUtf8(key), std::ios::binary);
            out << it->second.editor->GetText();
            SetStatus(out ? "Saved & closed: " + key : "Closed (save failed): " + key);
        }
    }

    openEditors.erase(key);
    tabFilePaths.erase(tabFilePaths.begin() + idx);
    if (activeFilePath == key) activeFilePath.clear();
    SaveSession();
    return true;
}

bool UCCoderBoxApplication::CloseEditor(const std::string& key) {
    const int idx = IndexOfTab(key);
    if (idx < 0 || !editorTabs) return true;
    editorTabs->RemoveTab(idx);   // runs OnEditorTabClose, which may keep it
    return IndexOfTab(key) < 0;
}

bool UCCoderBoxApplication::CloseAllEditors() {
    while (!tabFilePaths.empty()) {
        if (!CloseEditor(tabFilePaths.back())) return false;
    }
    return true;
}

// Exit keeps the named files as they are (the session reopens them) but an
// untitled buffer with text would be lost: ask for each.
bool UCCoderBoxApplication::ConfirmUntitledBeforeExit() {
    if (exitConfirmed_) return true;   // the window's close, then the application's exit
    std::vector<std::string> untitled;
    for (const auto& key : tabFilePaths) {
        auto it = openEditors.find(key);
        if (it != openEditors.end() && it->second.isNew && it->second.isModified &&
            it->second.editor && !it->second.editor->GetText().empty())
            untitled.push_back(key);
    }
    for (const auto& key : untitled) {
        const int idx = IndexOfTab(key);
        if (idx >= 0 && editorTabs) editorTabs->SetActiveTab(idx);
        const DialogResult answer = UltraCanvasNativeDialogs::ShowQuestion(
            "“" + FileNameOf(key) + "” has never been saved. Save it before quitting?",
            "Exit", DialogButtons::YesNoCancel, mainWindow.get());
        if (answer == DialogResult::Yes) {
            if (!SaveFileAs(key)) return false;
        } else if (answer != DialogResult::No) {
            return false;
        }
    }
    exitConfirmed_ = true;
    return true;
}

// ===== PROJECTS =====

// File > New Project: a name, a language and a folder to put it in.
// CoderBox writes <folder>/<name> with a first file that prints a greeting:
// a CMakeLists.txt beside it for C and C++, a <name>.ucproj naming the
// compiler for the other languages, and opens it.
void UCCoderBoxApplication::NewProject() {
    auto toPath = [](const std::string& s) { return PathFromUtf8(s); };
    auto toString = [](const fs::path& p) { return PathToUtf8(p); };

    std::string startIn;
    if (!projectRootPath.empty()) startIn = toString(toPath(projectRootPath).parent_path());

    newProjectDialog_ = std::make_shared<UCNewProjectDialog>();
    newProjectDialog_->SetProjectName("MyProject");
    newProjectDialog_->SetLanguageIndex(lastNewProjectLanguage_);
    newProjectDialog_->SetLocation(startIn);
    newProjectDialog_->Build(mainWindow.get());

    newProjectDialog_->onCreate = [this, toPath, toString]() -> bool {
        const std::string projectName = newProjectDialog_->GetProjectName();
        const std::string parent = newProjectDialog_->GetLocation();
        const int languageIndex = newProjectDialog_->GetLanguageIndex();
        const auto& languages = NewProjectLanguages();
        if (!IsUsableProjectName(projectName)) {
            UltraCanvasNativeDialogs::ShowError("“" + projectName + "” cannot name a project: use letters, digits, _ and -.",
                                                "New Project", mainWindow.get());
            return false;
        }
        std::error_code ec;
        if (parent.empty() || !fs::is_directory(toPath(parent), ec)) {
            UltraCanvasNativeDialogs::ShowError("Choose an existing folder to make the project in.",
                                                "New Project", mainWindow.get());
            return false;
        }
        if (languageIndex < 0 || languageIndex >= static_cast<int>(languages.size())) return false;
        const NewProjectLanguage& language = languages[languageIndex];

        const fs::path root = toPath(parent) / toPath(projectName);
        if (fs::exists(root, ec)) {
            UltraCanvasNativeDialogs::ShowError(toString(root) + " already exists. Choose another name or folder.",
                                                "New Project", mainWindow.get());
            return false;
        }
        fs::create_directories(root, ec);
        const fs::path mainFile = root / toPath(language.mainFile);
        bool written = !ec;
        if (written) {
            std::ofstream main(mainFile, std::ios::binary);
            main << NewProjectMainFileText(language, projectName);
            written = static_cast<bool>(main);
        }
        if (written && language.cmake) {
            const bool isC = language.compiler == CompilerType::GCC;
            std::ofstream cmake(root / "CMakeLists.txt", std::ios::binary);
            cmake << "cmake_minimum_required(VERSION 3.16)\n"
                  << "project(" << projectName << (isC ? " LANGUAGES C)\n\n" : " LANGUAGES CXX)\n\n")
                  << (isC ? "set(CMAKE_C_STANDARD 11)\n" "set(CMAKE_C_STANDARD_REQUIRED ON)\n\n"
                          : "set(CMAKE_CXX_STANDARD 17)\n" "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n\n")
                  << "add_executable(" << projectName << " " << language.mainFile << ")\n";
            written = static_cast<bool>(cmake);
        }
        if (!written) {
            UltraCanvasNativeDialogs::ShowError("Could not create the project in " + toString(root) + ".",
                                                "New Project", mainWindow.get());
            return false;
        }

        lastNewProjectLanguage_ = languageIndex;
        if (!CloseAllEditors()) return true;   // made; an untitled buffer kept the old one open
        if (language.cmake) {
            GetCoderBox().ImportCMakeProject(toString(root / "CMakeLists.txt"));
        } else {
            // The project file says which compiler builds it, so it opens
            // as this language again from File > Open Folder
            auto project = GetCoderBox().NewProject(projectName, toString(root), language.compiler);
            if (!project || !project->SaveToFile()) {
                UltraCanvasNativeDialogs::ShowError("Could not write the project file in " + toString(root) + ".",
                                                    "New Project", mainWindow.get());
                return false;
            }
        }
        OpenProject(toString(root));
        OpenFile(toString(mainFile));
        SetStatus("Created " + language.label + " project " + projectName + " in " + toString(root));
        return true;
    };

    newProjectDialog_->ShowModal(mainWindow.get());
}

void UCCoderBoxApplication::ImportProjectFolder(const std::string& folder) {
    const fs::path dir = PathFromUtf8(folder);
    const fs::path cmakeFile = dir / "CMakeLists.txt";
    std::error_code ec;
    if (fs::is_regular_file(cmakeFile, ec)) {
        GetCoderBox().ImportCMakeProject(PathToUtf8(cmakeFile));
        return;
    }
    // A CoderBox project file (the first one by name, should there be more)
    std::vector<fs::path> projectFiles;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == UCIDE_PROJECT_EXTENSION) {
            projectFiles.push_back(entry.path());
        }
    }
    if (projectFiles.empty()) return;
    std::sort(projectFiles.begin(), projectFiles.end());
    const std::u8string u = projectFiles.front().u8string();
    GetCoderBox().OpenProject(std::string(u.begin(), u.end()));
}

void UCCoderBoxApplication::CloseProject() {
    if (projectRootPath.empty() && !GetCoderBox().GetActiveProject()) {
        SetStatus("No project is open");
        return;
    }
    if (!CloseAllEditors()) return;   // an untitled buffer kept open
#ifdef CODERBOX_DEBUGGER_ENABLED
    if (GetDebugManager().IsDebugging()) GetDebugManager().StopDebugging();
#endif
    GetCoderBox().CloseProject();
    const std::string closed = projectRootPath;
    projectRootPath.clear();
    if (projectTree) projectTree->SetRootNode(TreeNodeData("__root__", "Explorer"));
    if (mainWindow) mainWindow->SetWindowTitle(configuration.windowTitle);
    RefreshBuildConfigUI();   // no project: no targets, "(none)"
    ClearOutput();
    SetErrorCounts(0, 0);
    SaveSession();
    SetStatus("Closed " + closed);
}

// ===== EDIT =====

// Undo ... Paste act where the keyboard is: the search bar's field, an output
// pane (copy) or an editor; with nothing focused, the open editor.
void UCCoderBoxApplication::RunEditCommand(CoderBoxCommand cmd) {
    UltraCanvasUIElement* focused = mainWindow ? mainWindow->GetFocusedElement() : nullptr;
    if (auto* input = dynamic_cast<UltraCanvasTextInput*>(focused)) {
        switch (cmd) {
            case CoderBoxCommand::EditUndo:  input->Undo();  break;
            case CoderBoxCommand::EditRedo:  input->Redo();  break;
            case CoderBoxCommand::EditCut:   input->Cut();   break;
            case CoderBoxCommand::EditCopy:  input->Copy();  break;
            case CoderBoxCommand::EditPaste: input->Paste(); break;
            default: break;
        }
        return;
    }
    UltraCanvasTextArea* area = dynamic_cast<UltraCanvasTextArea*>(focused);
    std::shared_ptr<UCCoderBoxTextArea> active;
    if (!area) {
        active = ActiveEditor();
        area = active.get();
    }
    if (!area) {
        SetStatus("No file is open");
        return;
    }
    const bool readOnly = area->IsReadOnly();
    switch (cmd) {
        case CoderBoxCommand::EditUndo:  if (!readOnly) area->Undo(); break;
        case CoderBoxCommand::EditRedo:  if (!readOnly) area->Redo(); break;
        case CoderBoxCommand::EditCut:   if (!readOnly) area->CutSelection(); break;
        case CoderBoxCommand::EditCopy:  area->CopySelection(); break;
        case CoderBoxCommand::EditPaste: if (!readOnly) area->PasteClipboard(); break;
        default: break;
    }
    area->SetFocus(true);
}

// ===== EDIT: UNDO HISTORY =====

// The text area Undo / Redo act on: the focused one that can be edited,
// else the editor in front. A text field has no named steps.
UltraCanvasTextArea* UCCoderBoxApplication::UndoTarget() const {
    UltraCanvasUIElement* focused = mainWindow ? mainWindow->GetFocusedElement() : nullptr;
    if (auto* area = dynamic_cast<UltraCanvasTextArea*>(focused); area && !area->IsReadOnly()) return area;
    return ActiveEditor().get();
}

#ifdef CODERBOX_HAS_UNDO_STEPS
namespace {
// A step's text as a menu shows it: in quotes, line ends and tabs visible.
std::string QuotedEditText(const std::string& text) {
    std::string shown;
    for (char c : text) {
        if (c == '\n') shown += "\u21B5";        // ↵
        else if (c == '\t') shown += "\u21E5";   // ⇥
        else if (c != '\r') shown += c;
    }
    return "\u201C" + shown + "\u201D";
}

std::string DescribeEditStep(const TextEditStep& step) {
    const std::string text = step.text.empty() ? std::string() : " " + QuotedEditText(step.text);
    switch (step.kind) {
        case TextEditKind::Typing:     return "Typing" + text;
        case TextEditKind::Delete:     return "Delete" + text;
        case TextEditKind::Paste:      return "Paste" + text;
        case TextEditKind::Cut:        return "Cut" + text;
        case TextEditKind::Replace:    return "Replace" + text + " with " + QuotedEditText(step.replacement);
        case TextEditKind::ReplaceAll: return "Replace All" + text + " with " + QuotedEditText(step.replacement);
        case TextEditKind::Indent:     return "Indent";
        case TextEditKind::Outdent:    return "Outdent";
        case TextEditKind::Edit:       break;
    }
    return "Edit" + text;
}
} // namespace

void UCCoderBoxApplication::ShowUndoHistoryMenu(bool redo, const std::shared_ptr<UltraCanvasUIElement>& button) {
    if (!mainWindow || !button) return;
    const size_t shownSteps = 25;
    UltraCanvasTextArea* area = UndoTarget();
    std::vector<TextEditStep> steps;
    if (area && !area->IsReadOnly())
        steps = redo ? area->GetRedoSteps(shownSteps) : area->GetUndoSteps(shownSteps);

    undoHistoryMenu_ = std::make_shared<UltraCanvasMenu>("undo_history_menu", 0, 0, 0, 0);
    undoHistoryMenu_->SetMenuType(MenuType::PopupMenu);
    if (menuBar) undoHistoryMenu_->SetStyle(menuBar->GetStyle());   // the menus' look, dark theme included

    if (steps.empty()) {
        MenuItemData none = MenuItemData::Action(redo ? "Nothing to redo" : "Nothing to undo", [] {});
        none.enabled = false;
        undoHistoryMenu_->AddItem(none);
    }
    // Choosing the n-th entry takes back (does again) it and every one above.
    // The area is looked up again then: the editor may have closed meanwhile.
    for (size_t i = 0; i < steps.size(); ++i) {
        const int count = static_cast<int>(i) + 1;
        undoHistoryMenu_->AddItem(MenuItemData::Action(DescribeEditStep(steps[i]),
            [this, redo, count] {
                PostToUIThread([this, redo, count] {
                    UltraCanvasTextArea* target = UndoTarget();
                    if (!target || target->IsReadOnly()) return;
                    if (redo) target->Redo(count); else target->Undo(count);
                    target->SetFocus(true);
                    SetStatus(std::string(redo ? "Redid " : "Undid ") + std::to_string(count) +
                              (count == 1 ? " step" : " steps"));
                });
            }));
    }

    const Rect2Di anchor(static_cast<int>(button->GetXInWindow()), static_cast<int>(button->GetYInWindow()),
                         static_cast<int>(button->GetWidth()), static_cast<int>(button->GetHeight()));
    PopupElementSettings settings;
    undoHistoryMenu_->OpenMenuAnchored(anchor, *mainWindow, settings);
}
#else
void UCCoderBoxApplication::ShowUndoHistoryMenu(bool, const std::shared_ptr<UltraCanvasUIElement>&) {}
#endif // CODERBOX_HAS_UNDO_STEPS

// Whether a command can do anything now; the menus grey out those that
// cannot (they are built as each opens). A shortcut for one still runs it,
// and its handler says in the status bar why nothing happened.
bool UCCoderBoxApplication::CanRun(CoderBoxCommand cmd) const {
    CoderBox& box = GetCoderBox();
    const auto project = box.GetActiveProject();
    const bool building = box.IsBuildInProgress();
    const bool running = box.GetState() == CoderBoxState::Running;
    bool debugging = false;
#ifdef CODERBOX_DEBUGGER_ENABLED
    debugging = GetDebugManager().IsDebugging();
#endif
    const bool idle = !building && !debugging;

    switch (cmd) {
        case CoderBoxCommand::FileSave:
        case CoderBoxCommand::FileSaveAs:
        case CoderBoxCommand::FileCloseFile:
        case CoderBoxCommand::EditReplace:
        case CoderBoxCommand::EditGoToLine:
            return ActiveEditor() != nullptr;
        case CoderBoxCommand::FileSaveAll:
            return std::any_of(openEditors.begin(), openEditors.end(),
                               [](const auto& e) { return e.second.isModified; });
        case CoderBoxCommand::FileCloseProject:
            return !projectRootPath.empty() || project != nullptr;

        case CoderBoxCommand::EditUndo:
        case CoderBoxCommand::EditRedo:
        case CoderBoxCommand::EditCut:
        case CoderBoxCommand::EditCopy:
        case CoderBoxCommand::EditPaste: {
            // The same text RunEditCommand acts on.
            UltraCanvasUIElement* focused = mainWindow ? mainWindow->GetFocusedElement() : nullptr;
            if (auto* input = dynamic_cast<UltraCanvasTextInput*>(focused)) {
                const bool ro = input->IsReadOnly();
                switch (cmd) {
                    case CoderBoxCommand::EditUndo: return !ro && input->CanUndo();
                    case CoderBoxCommand::EditRedo: return !ro && input->CanRedo();
                    case CoderBoxCommand::EditCut:  return !ro && input->HasSelection();
                    case CoderBoxCommand::EditCopy: return input->HasSelection();
                    default:                        return !ro;
                }
            }
            UltraCanvasTextArea* area = dynamic_cast<UltraCanvasTextArea*>(focused);
            const auto active = area ? nullptr : ActiveEditor();
            if (!area) area = active.get();
            if (!area) return false;
            const bool ro = area->IsReadOnly();
            switch (cmd) {
                case CoderBoxCommand::EditUndo: return !ro && area->CanUndo();
                case CoderBoxCommand::EditRedo: return !ro && area->CanRedo();
                case CoderBoxCommand::EditCut:  return !ro && area->HasSelection();
                case CoderBoxCommand::EditCopy: return area->HasSelection();
                default:                        return !ro;
            }
        }
        case CoderBoxCommand::EditFind: {
            // The editor's bar, or the output's when an output pane has the keys.
            if (ActiveEditor()) return true;
            UltraCanvasUIElement* focused = mainWindow ? mainWindow->GetFocusedElement() : nullptr;
            return focused && (focused == buildOutput.get() || focused == errorsOutput.get() ||
                               focused == warningsOutput.get() || focused == messagesOutput.get() ||
                               focused == applicationOutput.get() || focused == debugTabOutput.get());
        }

        case CoderBoxCommand::BuildBuild:
        case CoderBoxCommand::BuildRebuild:
        case CoderBoxCommand::BuildRun:
            return project && idle;
        case CoderBoxCommand::BuildClean:
            return project && !building;
        case CoderBoxCommand::BuildRunOnly:
            return project && idle && !running;
        case CoderBoxCommand::BuildDebug:      // a toggle: also stops a session
            return debugging || (project && !building);
        case CoderBoxCommand::BuildStop:
            return building || running || debugging;
        case CoderBoxCommand::BuildNextError:
        case CoderBoxCommand::BuildPreviousError: {
            if (!errorsOutput) return false;
            std::string file;
            int ln = 0, col = 0;
            for (int i = 0, n = errorsOutput->GetLineCount(); i < n; ++i)
                if (ParseErrorLocation(errorsOutput->GetLine(i), file, ln, col)) return true;
            return false;
        }
        case CoderBoxCommand::BuildCMakeConfigure:
        case CoderBoxCommand::BuildCMakeBuild:
            return project && project->cmake.enabled && idle;

        case CoderBoxCommand::TestRunAll:
        case CoderBoxCommand::TestDebug:
            return project && idle && !running && !TestsRunning();
        case CoderBoxCommand::TestRunFailed:
            return project && idle && !running && !TestsRunning() && TestsFailedLastRun();
        case CoderBoxCommand::TestStop:
            return TestsRunning();

        case CoderBoxCommand::ProjectAddFile:
        case CoderBoxCommand::ProjectAddFolder:
        case CoderBoxCommand::ProjectRefresh:
        case CoderBoxCommand::ProjectProperties:
            return !projectRootPath.empty();
        case CoderBoxCommand::ProjectRemoveFile: {
            // What RemoveFromProject would remove: the tree's selection, else
            // the file in front.
            if (projectRootPath.empty()) return false;
            if (!SelectedTreePath().empty()) return true;
            auto it = openEditors.find(activeFilePath);
            return it != openEditors.end() && !it->second.isNew;
        }
        default:
            return true;
    }
}

void UCCoderBoxApplication::GoToLine() {
    auto editor = ActiveEditor();
    if (!editor) {
        SetStatus("No file is open");
        return;
    }
    const int lines = std::max(1, editor->GetLineCount());
    const LineColumnIndex at = editor->GetCursorPosition();
    // Goes to line:column (1-based) in whichever editor is in front then.
    auto go = [this](int line, int column) {
        auto ed = ActiveEditor();
        if (!ed) return;
        line = std::clamp(line, 1, std::max(1, ed->GetLineCount()));
        // A column past the line's end stops at it (columns count characters).
        const std::string text = ed->GetLine(line - 1);
        const int chars = static_cast<int>(std::count_if(text.begin(), text.end(),
            [](char ch) { return (static_cast<unsigned char>(ch) & 0xC0) != 0x80; }));
        column = std::clamp(column, 1, chars + 1);
        // The view follows the caret when it next paints.
        ed->SetCursorPosition(LineColumnIndex{line - 1, column - 1});
        ed->SetFocus(true);
        SetCursorPosition(line, column);   // a caret moved from here reports to no one
    };
#ifdef CODERBOX_HAS_GOTOLINE_DIALOG
    goToLineDialog_ = CreateGoToLineDialog();
    goToLineDialog_->Initialize(at.lineIndex + 1, lines, at.columnIndex + 1);
    goToLineDialog_->onGoToLineColumn = [go](int line, int column) { go(line, std::max(1, column)); };
    goToLineDialog_->ShowModal(mainWindow.get());
#else
    auto answer = UltraCanvasNativeDialogs::InputText(
        "Line number (1 to " + std::to_string(lines) + "), or line:column:",
        "Go to Line", std::to_string(at.lineIndex + 1), mainWindow.get());
    if (!answer) return;

    int line = 0, column = 1;
    char sep = 0;
    std::istringstream in(answer.value);
    if (!(in >> line)) {
        SetStatus("Go to Line: “" + answer.value + "” is not a line number");
        return;
    }
    if (in >> sep && sep == ':') in >> column;
    go(line, column);
#endif
}

// ===== VIEW =====

bool UCCoderBoxApplication::IsShown(CoderBoxCommand viewCommand) const {
    const auto& cfg = GetCoderBox().GetConfig();
    switch (viewCommand) {
        case CoderBoxCommand::ViewProjectTree:   return cfg.showProjectTree;
        case CoderBoxCommand::ViewOutputConsole: return cfg.showOutputConsole;
        case CoderBoxCommand::ViewToolbar:       return cfg.showToolbar;
        case CoderBoxCommand::ViewStatusBar:     return cfg.showStatusBar;
        default:                                 return true;
    }
}

namespace {

// The split panes have no hidden pane: a part is hidden by taking its pane
// out and shown by putting a new one back, with the share it had.
void ShowInPane(UltraCanvasSplitPane& split, size_t index,
                const std::shared_ptr<UltraCanvasUIElement>& content,
                bool show, double& share, int minSize) {
    const bool shown = split.PaneCount() == 2;
    if (show == shown || !content) return;
    if (!show) {
        const double a = split.GetPaneWeight(0), b = split.GetPaneWeight(1);
        if (a + b > 0) share = split.GetPaneWeight(index) / (a + b);
        if (auto pane = split.GetPane(index)) pane->RemoveChild(content);
        split.RemovePane(index);
        return;
    }
    share = std::clamp(share, 0.1, 0.9);
    auto pane = split.InsertPane(index, share);
    split.SetPaneWeight(1 - index, 1.0 - share);
    split.SetPaneMinSize(index, minSize);
    pane->layout.SetFlexColumn().SetFlexAlignItems(CSSLayout::AlignItems::Stretch);
    content->layoutItem.SetFlexGrow(1).SetAlignSelf(CSSLayout::AlignSelf::Stretch);
    pane->AddChild(content);
}

// A bar in the window's column: out of the layout while hidden, and back
// with the display it had (the toolbar and status bar are flex rows).
void ShowInFlow(UltraCanvasUIElement* element, bool show, CSSLayout::DisplayType& shownDisplay) {
    if (!element) return;
    if (!show && element->layout.display != CSSLayout::DisplayType::NoDisplay)
        shownDisplay = element->layout.display;
    element->SetVisible(show);
    element->layout.display = show ? shownDisplay : CSSLayout::DisplayType::NoDisplay;
}

} // namespace

void UCCoderBoxApplication::SetShown(CoderBoxCommand viewCommand, bool show) {
    auto& cfg = GetCoderBox().GetConfig();
    switch (viewCommand) {
        case CoderBoxCommand::ViewProjectTree:
            if (mainHorizontalSplit) ShowInPane(*mainHorizontalSplit, 0, projectTree, show, treePaneWeight_, 150);
            cfg.showProjectTree = show;
            break;
        case CoderBoxCommand::ViewOutputConsole:
            if (mainVerticalSplit) ShowInPane(*mainVerticalSplit, 1, outputHost, show, outputPaneWeight_, 100);
            cfg.showOutputConsole = show;
            break;
        case CoderBoxCommand::ViewToolbar:
            ShowInFlow(toolbar.get(), show, toolbarDisplay_);
            cfg.showToolbar = show;
            break;
        case CoderBoxCommand::ViewStatusBar:
            ShowInFlow(statusBarContainer.get(), show, statusBarDisplay_);
            cfg.showStatusBar = show;
            break;
        default:
            return;
    }
    GetCoderBox().SaveConfig();
    if (mainWindow) mainWindow->InvalidateLayout();
    // The View menu's ticks; posted, as this can run from that menu's own item.
    PostToUIThread([this] { PopulateMenuBar(); });
}

void UCCoderBoxApplication::ApplyViewSettings() {
    for (CoderBoxCommand c : {CoderBoxCommand::ViewProjectTree, CoderBoxCommand::ViewOutputConsole,
                              CoderBoxCommand::ViewToolbar, CoderBoxCommand::ViewStatusBar}) {
        if (!IsShown(c)) SetShown(c, false);
    }
}

// ===== BUILD: NEXT / PREVIOUS ERROR =====

// The Errors tab's next (+1) or previous (-1) error after the one last gone
// to or clicked, round the end; opens its file at its line.
void UCCoderBoxApplication::GoToError(int step) {
    if (!errorsOutput) return;
    const int count = errorsOutput->GetLineCount();
    std::string file;
    int ln = 0, col = 0;
    for (int n = 1; n <= count; ++n) {
        int line = errorLine_ < 0 ? (step > 0 ? n - 1 : count - n) : errorLine_ + step * n;
        line = ((line % count) + count) % count;
        if (!ParseErrorLocation(errorsOutput->GetLine(line), file, ln, col)) continue;

        errorLine_ = line;
        SetActiveOutputTab(OutputTabType::Errors);
        navigatingError_ = true;   // the caret move would navigate a second time
        errorsOutput->SetCursorPosition(LineColumnIndex{line, 0});
        errorsOutput->EnsureCursorVisible();
        navigatingError_ = false;
        NavigateToLocation(file, ln, col);
        if (auto ed = ActiveEditor()) ed->SetFocus(true);
        SetStatus(errorsOutput->GetLine(line));
        return;
    }
    SetStatus("No errors");
}

// ===== PROJECT =====

std::string UCCoderBoxApplication::SelectedTreePath() const {
    if (!projectTree) return {};
    TreeNode* node = projectTree->GetFirstSelectedNode();
    if (!node || !node->data.userData) return {};
    return *static_cast<std::string*>(node->data.userData);
}

// Project > Add File / Add Folder: a new, empty one in the folder selected in
// the tree (beside a selected file), else at the project's top; a file opens.
void UCCoderBoxApplication::AddToProject(bool folder) {
    if (projectRootPath.empty()) {
        SetStatus("Open a folder or project first");
        return;
    }
    fs::path where = PathFromUtf8(projectRootPath);
    const std::string selected = SelectedTreePath();
    std::error_code ec;
    if (!selected.empty()) {
        where = fs::is_directory(PathFromUtf8(selected), ec) ? PathFromUtf8(selected) : PathFromUtf8(selected).parent_path();
    }

    std::string shownWhere = PathToUtf8(fs::relative(where, PathFromUtf8(projectRootPath), ec));
    if (ec || shownWhere == ".") shownWhere = "the project's top folder";
    const char* what = folder ? "Folder" : "File";
    auto answer = UltraCanvasNativeDialogs::InputText(
        std::string("Name of the new ") + (folder ? "folder" : "file") + " in " + shownWhere + ":",
        std::string("Add ") + what, "", mainWindow.get());
    if (!answer) return;
    if (!IsUsableRelativeName(answer.value)) {
        UltraCanvasNativeDialogs::ShowError("“" + answer.value + "” cannot name a " + (folder ? "folder" : "file") + ".",
                                            std::string("Add ") + what, mainWindow.get());
        return;
    }
    const fs::path path = where / PathFromUtf8(answer.value);
    if (fs::exists(path, ec)) {
        UltraCanvasNativeDialogs::ShowError(PathToUtf8(path) + " already exists.", std::string("Add ") + what,
                                            mainWindow.get());
        return;
    }

    bool made = false;
    if (folder) {
        made = fs::create_directories(path, ec) && !ec;
    } else {
        if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary);
        made = static_cast<bool>(out);
    }
    if (!made) {
        UltraCanvasNativeDialogs::ShowError("Could not create " + PathToUtf8(path) + ".", std::string("Add ") + what,
                                            mainWindow.get());
        return;
    }
    RefreshProjectTree();
    if (!folder) OpenFile(PathToUtf8(path));
    // A CMake project builds what its CMakeLists.txt names, not what is in its folder.
    auto project = GetCoderBox().GetActiveProject();
    const bool cmake = project && project->cmake.enabled;
    SetStatus("Added " + PathToUtf8(path) +
              (cmake && !folder ? " - add it to CMakeLists.txt to build it" : ""));
}

// Project > Remove File: the file or folder selected in the tree (else the
// open file) goes to the Trash, from where it can be restored.
void UCCoderBoxApplication::RemoveFromProject() {
    if (projectRootPath.empty()) {
        SetStatus("Open a folder or project first");
        return;
    }
    std::string path = SelectedTreePath();
    if (path.empty()) {
        auto it = openEditors.find(activeFilePath);
        if (it != openEditors.end() && !it->second.isNew) path = activeFilePath;
    }
    if (path.empty()) {
        SetStatus("Select a file in the project tree to remove it");
        return;
    }
    std::error_code ec;
    const bool isFolder = fs::is_directory(PathFromUtf8(path), ec);
    const std::string trash = TrashDisplayName();
    const DialogResult answer = UltraCanvasNativeDialogs::ShowQuestion(
        "Move " + std::string(isFolder ? "the folder " : "") + "“" + FileNameOf(path) + "” to the " + trash +
            "?\n\n" + path,
        "Remove File", DialogButtons::YesNo, mainWindow.get());
    if (answer != DialogResult::Yes) return;

    // To the trash; where there is none, or it refuses, the person may
    // delete it for good instead.
    std::string error;
    bool trashed = MoveToTrash(path, error);
    if (!trashed) {
        const DialogResult forGood = UltraCanvasNativeDialogs::ShowQuestion(
            "“" + FileNameOf(path) + "” could not be moved to the " + trash + " (" + error +
                ").\n\nDelete it permanently? This cannot be undone.",
            "Remove File", DialogButtons::YesNo, mainWindow.get());
        if (forGood != DialogResult::Yes) return;
        fs::remove_all(PathFromUtf8(path), ec);
        if (ec) {
            UltraCanvasNativeDialogs::ShowError("Could not delete " + path + ": " + ec.message(),
                                                "Remove File", mainWindow.get());
            return;
        }
    }

    // Its editors close without saving: the file is gone.
    std::vector<std::string> inside;
    for (const auto& key : tabFilePaths) {
        if (key == path || (isFolder && key.rfind(path + "/", 0) == 0)) inside.push_back(key);
    }
    for (const auto& key : inside) {
        auto it = openEditors.find(key);
        if (it != openEditors.end()) it->second.isModified = false;
        CloseEditor(key);
    }
    RefreshProjectTree();
    SetStatus(trashed ? "Moved " + path + " to the " + trash : "Deleted " + path);
}

void UCCoderBoxApplication::RefreshProjectTree() {
    if (projectRootPath.empty() || !projectTree) {
        SetStatus("Open a folder or project first");
        return;
    }
    // What was expanded and selected, by path (a node's id), kept over the reread.
    std::set<std::string> expanded;
    std::function<void(TreeNode*)> collect = [&](TreeNode* node) {
        if (!node) return;
        if (node->IsExpanded()) expanded.insert(node->data.nodeId);
        for (auto& child : node->children) collect(child.get());
    };
    collect(projectTree->GetRootNode());
    const std::string selected = SelectedTreePath();

    PopulateProjectTreeFromFolder(projectRootPath);
    for (const auto& id : expanded) {
        if (TreeNode* node = projectTree->FindNode(id)) projectTree->ExpandNode(node);
    }
    if (!selected.empty()) {
        if (TreeNode* node = projectTree->FindNode(selected)) projectTree->SelectNode(node);
    }
    SetStatus("Project tree refreshed");
}

void UCCoderBoxApplication::ShowProjectProperties() {
    if (projectRootPath.empty()) {
        SetStatus("Open a folder or project first");
        return;
    }
    // Files in the folder, as the tree lists them (no hidden or build folders).
    int files = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(PathFromUtf8(projectRootPath), ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const std::string name = PathToUtf8(it->path().filename());
        if ((!name.empty() && name[0] == '.') || name == "build" ||
            name == "cmake-build-debug" || name == "cmake-build-release") {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec)) ++files;
    }

    auto project = GetCoderBox().GetActiveProject();
    if (project && !project->cmake.enabled) {
        ShowCompilerProjectProperties(project, files);
        return;
    }

    std::ostringstream s;
    s << "Folder: " << projectRootPath << "\n"
      << "Files: " << files << "\n";
    if (project && project->cmake.enabled) {
        s << "Kind: CMake project\n"
          << "Name: " << project->name << "\n"
          << "Build folder: " << project->cmake.buildDirectory << "\n";
        if (!project->cmake.generator.empty()) s << "Generator: " << project->cmake.generator << "\n";
        s << "Configuration: " << buildConfig_ << "\n"
          << "Target: " << (activeTarget_.empty() ? std::string("(none)") : activeTarget_) << "\n";
    } else {
        s << "Kind: folder (no CMakeLists.txt or .ucproj, so nothing to build)\n";
    }
    UltraCanvasNativeDialogs::ShowInfo(s.str(), "Project Properties", mainWindow.get());
}

// A CoderBox project (.ucproj): what it is, and the compiler it builds with.
// The field names one of its own (a toolchain that is not on the PATH, or
// another version); empty, the project uses the one CoderBox found.
void UCCoderBoxApplication::ShowCompilerProjectProperties(std::shared_ptr<UCCoderBoxProject> project, int files) {
    std::string language = CompilerTypeToString(project->primaryCompiler);
    for (const auto& known : NewProjectLanguages()) {
        if (known.compiler == project->primaryCompiler && !known.cmake) language = known.label;
    }
    const std::string projectFile = PathToUtf8(PathFromUtf8(project->projectFilePath).filename());

    auto& registry = UCCompilerPluginRegistry::Instance();
    std::string hint;
    std::vector<std::pair<std::string, std::string>> kinds;
    if (registry.IsDetecting()) {
        hint = "Leave it empty for the compiler CoderBox finds (it is still looking).";
    } else if (auto plugin = registry.GetPlugin(project->primaryCompiler)) {
        const std::string found = UCBuildManager::FoundCompilerPath(*plugin);
        hint = found.empty()
            ? "CoderBox found no " + language + " compiler on this computer: name the one to use here."
            : "Leave it empty for the one CoderBox found: " + found + ".";
        kinds = plugin->GetCompilerKinds();
        if (!kinds.empty() && !found.empty()) {
            hint = "Leave it empty for the one CoderBox found (" + found + "), or for the one it finds of the Kind chosen.";
        }
    } else {
        hint = "This CoderBox was built without " + language + ".";
    }
    hint += " A relative path is taken from the project folder.";
    if (!kinds.empty()) hint += " Kind also says what a compiler named here is.";

    projectPropertiesDialog_ = std::make_shared<UCProjectPropertiesDialog>();
    projectPropertiesDialog_->SetFacts({
        {"Project", project->name + " (" + projectFile + ")"},
        {"Folder", project->rootDirectory},
        {"Language", language},
        {"Files", std::to_string(files)},
    });
    projectPropertiesDialog_->SetCompilerPath(project->compilerPath);
    projectPropertiesDialog_->SetCompilerHint(hint);
    projectPropertiesDialog_->SetCompilerKinds(kinds, project->compilerKind);
    projectPropertiesDialog_->Build(mainWindow.get());

    projectPropertiesDialog_->onSave = [this, project, language]() -> bool {
        const std::string wanted = projectPropertiesDialog_->GetCompilerPath();
        const std::string kind = projectPropertiesDialog_->GetCompilerKind();
        if (wanted == project->compilerPath && kind == project->compilerKind) return true;   // nothing changed

        // Tried before it is saved: a path that is not there, or not a
        // compiler for this language, keeps the dialog open
        const std::string before = project->compilerPath;
        const std::string kindBefore = project->compilerKind;
        project->compilerPath = wanted;
        project->compilerKind = kind;
        if (auto plugin = UCCompilerPluginRegistry::Instance().GetPlugin(project->primaryCompiler)) {
            const std::string problem = UCBuildManager::UseProjectCompiler(*plugin, *project);
            if (!problem.empty()) {
                project->compilerPath = before;
                project->compilerKind = kindBefore;
                UCBuildManager::UseProjectCompiler(*plugin, *project);
                UltraCanvasNativeDialogs::ShowError(problem, "Project Properties", mainWindow.get());
                return false;
            }
        }
        if (!project->SaveToFile()) {
            UltraCanvasNativeDialogs::ShowError("Could not save " + project->projectFilePath,
                                                "Project Properties", mainWindow.get());
            return false;
        }
        std::string kindLabel;
        if (auto plugin = UCCompilerPluginRegistry::Instance().GetPlugin(project->primaryCompiler)) {
            for (const auto& [id, label] : plugin->GetCompilerKinds()) {
                if (id == kind) kindLabel = label;
            }
        }
        if (!wanted.empty()) SetStatus(project->name + " builds with " + wanted);
        else if (!kindLabel.empty()) SetStatus(project->name + " builds with " + kindLabel + ", as CoderBox finds it");
        else SetStatus(project->name + " builds with the " + language + " compiler CoderBox found");
        return true;
    };
    projectPropertiesDialog_->ShowModal(mainWindow.get());
}

// ===== HELP =====

void UCCoderBoxApplication::ShowAbout() {
    const auto& coderBox = GetCoderBox();
    std::ostringstream s;
    s << "CoderBox " << coderBox.GetVersionString() << "\n"
      << "An IDE for C and C++ built on the UltraCanvas framework.\n\n"
      << "Built " << CODERBOX_BUILD_DATE;
    UltraCanvasNativeDialogs::ShowInfo(s.str(), "About CoderBox", mainWindow.get());
}

} // namespace CoderBox
} // namespace UltraCanvas
