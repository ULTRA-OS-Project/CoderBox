// UI/UCNewProjectDialog.h
// CoderBox - File > New Project: the project's name, its language and the
// folder to make it in, in one dialog.
//
// Built like UCConfigDialog: a Custom UltraCanvasModalDialog whose content is
// added directly to the dialog window, the values seeded before Build().
// The dialog only collects the values; the app (UCCoderBox_Commands) checks
// them and writes the project when onCreate is called.
#pragma once

#include "UltraCanvasModalDialog.h"
#include "UltraCanvasContainer.h"
#include "UltraCanvasDropdown.h"
#include "UltraCanvasTextInput.h"
#include "UltraCanvasLabel.h"
#include "../Build/IUCCompilerPlugin.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace UltraCanvas {
namespace CoderBox {

// A language New Project offers, and the project it starts
struct NewProjectLanguage {
    std::string label;          // as the list shows it ("Python")
    CompilerType compiler;      // the plugin that builds it
    bool cmake;                 // a CMake project (C, C++) or a CoderBox one (.ucproj)
    std::string mainFile;       // the file the project starts with ("main.py")
};

// The languages this CoderBox builds: C and C++ always (CMake), the others
// when their plugin is compiled in
const std::vector<NewProjectLanguage>& NewProjectLanguages();

// The first file of a new project: a program that prints a greeting
std::string NewProjectMainFileText(const NewProjectLanguage& language, const std::string& projectName);

class UCNewProjectDialog : public UltraCanvas::UltraCanvasModalDialog {
public:
    UCNewProjectDialog() = default;
    ~UCNewProjectDialog() override = default;

    // Seed the values (call BEFORE Build())
    void SetProjectName(const std::string& name) { pendingName_ = name; }
    void SetLanguageIndex(int index) { pendingLanguage_ = index; }
    void SetLocation(const std::string& folder) { pendingLocation_ = folder; }

    // Build the dialog window. Browse... asks for the folder with this window
    // as the parent
    void Build(UltraCanvasWindowBase* parentWindow);

    std::string GetProjectName() const;
    int GetLanguageIndex() const;
    std::string GetLocation() const;

    // Create: the app checks the values and makes the project; it returns
    // false to keep the dialog open (a name that is taken, say)
    std::function<bool()> onCreate;

private:
    std::shared_ptr<UltraCanvasContainer> MakeRow(const std::string& id, const std::string& labelText,
                                                  const std::vector<std::shared_ptr<UltraCanvasUIElement>>& controls);
    void UpdateSummary();
    // Why a language cannot be built here yet ("" when it can, or while
    // CoderBox is still looking for the compilers)
    std::string MissingToolchain(const NewProjectLanguage& language) const;

    std::string pendingName_ = "MyProject";
    int pendingLanguage_ = 0;
    std::string pendingLocation_;
    UltraCanvasWindowBase* parentWindow_ = nullptr;

    std::shared_ptr<UltraCanvasTextInput> nameInput_;
    std::shared_ptr<UltraCanvasDropdown> languageDropdown_;
    std::shared_ptr<UltraCanvasTextInput> locationInput_;
    std::shared_ptr<UltraCanvasLabel> summaryLabel_;

    static constexpr int kW = 620;
    static constexpr int kH = 280;
    static constexpr int kLabelW = 90;
};

} // namespace CoderBox
} // namespace UltraCanvas
