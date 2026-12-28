// UI/UCProjectPropertiesDialog.h
// CoderBox - Project > Properties for a CoderBox project (.ucproj): what the
// project is, and the compiler it builds with ("path" in the .ucproj), which
// can name one that is not on the PATH, and for C# which kind it is ("kind").
//
// Built like UCNewProjectDialog: a Custom UltraCanvasModalDialog whose content
// is added directly to the dialog window, the values seeded before Build().
// The app (UCCoderBox_Commands) checks the compiler and saves the project when
// onSave is called.
#pragma once

#include "UltraCanvasModalDialog.h"
#include "UltraCanvasContainer.h"
#include "UltraCanvasTextInput.h"
#include "UltraCanvasDropdown.h"
#include "UltraCanvasLabel.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace UltraCanvas {
namespace CoderBox {

class UCProjectPropertiesDialog : public UltraCanvas::UltraCanvasModalDialog {
public:
    UCProjectPropertiesDialog() = default;
    ~UCProjectPropertiesDialog() override = default;

    // Seed the values (call BEFORE Build())
    // Lines shown as they are: {"Project", "Demo (Demo.ucproj)"}, ...
    void SetFacts(std::vector<std::pair<std::string, std::string>> facts) { facts_ = std::move(facts); }
    void SetCompilerPath(const std::string& path) { pendingCompiler_ = path; }
    // Under the field: what an empty field means ("the one CoderBox found: ...")
    void SetCompilerHint(const std::string& hint) { hint_ = hint; }
    // A language with several kinds of compiler (C#): {id, label} of each,
    // and the project's ("" = Automatic: the one CoderBox finds, or what the
    // compiler named says it is)
    void SetCompilerKinds(std::vector<std::pair<std::string, std::string>> kinds, const std::string& selected) {
        kinds_ = std::move(kinds);
        pendingKind_ = selected;
    }

    void Build(UltraCanvasWindowBase* parentWindow);

    std::string GetCompilerPath() const;
    std::string GetCompilerKind() const;   // "" = Automatic

    // Save: the app checks the compiler and saves the project; it returns
    // false to keep the dialog open (a compiler that cannot be used)
    std::function<bool()> onSave;

private:
    std::shared_ptr<UltraCanvasContainer> MakeRow(const std::string& id, const std::string& labelText,
                                                  const std::vector<std::shared_ptr<UltraCanvasUIElement>>& controls);

    std::vector<std::pair<std::string, std::string>> facts_;
    std::string pendingCompiler_;
    std::string hint_;
    std::vector<std::pair<std::string, std::string>> kinds_;
    std::string pendingKind_;
    UltraCanvasWindowBase* parentWindow_ = nullptr;

    std::shared_ptr<UltraCanvasTextInput> compilerInput_;
    std::shared_ptr<UltraCanvasDropdown> kindDropdown_;

    static constexpr int kW = 640;
    static constexpr int kLabelW = 90;
};

} // namespace CoderBox
} // namespace UltraCanvas
