// UI/UCProjectPropertiesDialog.cpp
#include "UCProjectPropertiesDialog.h"
#include "UltraCanvasButton.h"
#include "UltraCanvasNativeDialogs.h"

#include <filesystem>

namespace UltraCanvas {
namespace CoderBox {

void UCProjectPropertiesDialog::Build(UltraCanvasWindowBase* parentWindow) {
    parentWindow_ = parentWindow;

    // The facts, the compiler row (and its kind), two lines of hint and the buttons
    const int hintHeight = kinds_.empty() ? 44 : 66;   // three lines with the kind's
    const int height = 14 + static_cast<int>(facts_.size()) * 34 + 38 + (kinds_.empty() ? 0 : 38) + hintHeight + 8 + 44 + 14;

    DialogConfig cfg;
    cfg.title      = "Project Properties";
    cfg.width      = kW;
    cfg.height     = height;
    cfg.message    = "";
    cfg.dialogType = DialogType::Custom;
    cfg.buttons    = DialogButtons::NoButtons;     // our own footer
    cfg.position   = DialogPosition::CenterParent;
    cfg.resizable  = false;
    CreateDialog(cfg);

    autoSizeHeight = false;
    if (contentSection) contentSection->SetVisible(false);

    layout.SetFlexColumn()
          .SetFlexGap(10)
          .SetFlexAlignItems(CSSLayout::AlignItems::Stretch);
    SetPadding(14);

    int index = 0;
    for (const auto& [name, value] : facts_) {
        const std::string id = "pp-fact" + std::to_string(index++);
        auto text = CreateLabel(id + "-value", 0, 0, kW - 28 - kLabelW - 8, 24, value);
        AddChild(MakeRow(id, name, {text}));
    }

    compilerInput_ = std::make_shared<UltraCanvasTextInput>("pp-compiler", 0, 0, 410, 28);
    compilerInput_->SetText(pendingCompiler_);
    auto browse = std::make_shared<UltraCanvasButton>("pp-browse", 0, 0, 90, 28, "Browse...");
    browse->onClick = [this] {
        // Start where the compiler named now is, if it names one
        std::string startDir;
        const std::string current = GetCompilerPath();
        if (!current.empty()) {
            const std::filesystem::path file(std::u8string(current.begin(), current.end()));
            const std::u8string dir = file.parent_path().u8string();
            startDir.assign(dir.begin(), dir.end());
        }
        std::string file = UltraCanvasNativeDialogs::OpenFile("Compiler for this project", {}, startDir,
                                                              parentWindow_);
        if (!file.empty()) compilerInput_->SetText(file);
    };
    AddChild(MakeRow("pp-compiler", "Compiler", {compilerInput_, browse}));

    if (!kinds_.empty()) {
        kindDropdown_ = std::make_shared<UltraCanvasDropdown>("pp-kind", 0, 0, 410, 28);
        kindDropdown_->AddItem("Automatic (the compiler says what it is)");
        int selected = 0;
        for (size_t i = 0; i < kinds_.size(); ++i) {
            kindDropdown_->AddItem(kinds_[i].second);
            if (kinds_[i].first == pendingKind_) selected = static_cast<int>(i) + 1;
        }
        kindDropdown_->SetSelectedIndex(selected, false);
        AddChild(MakeRow("pp-kind", "Kind", {kindDropdown_}));
    }

    auto hint = CreateLabel("pp-hint", 0, 0, kW - 28, hintHeight, hint_);
    hint->SetWrap(TextWrap::WrapWord);
    AddChild(hint);
    hint->layoutItem.SetFlexGrow(1);

    auto footer = CreateContainer("pp-footer");
    footer->layout.SetFlexRow()
        .SetFlexJustifyContent(CSSLayout::JustifyContent::End)
        .SetFlexAlignItems(CSSLayout::AlignItems::Center)
        .SetFlexGap(8);
    auto cancel = std::make_shared<UltraCanvasButton>("pp-cancel", 0, 0, 90, 30, "Cancel");
    cancel->onClick = [this] { CloseDialog(DialogResult::Cancel); };
    auto save = std::make_shared<UltraCanvasButton>("pp-save", 0, 0, 90, 30, "Save");
    save->onClick = [this] {
        if (!onSave || onSave()) CloseDialog(DialogResult::OK);
    };
    for (auto& button : {cancel, save}) {
        button->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
        footer->AddChild(button);
    }
    AddChild(footer);
    footer->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
}

std::shared_ptr<UltraCanvasContainer>
UCProjectPropertiesDialog::MakeRow(const std::string& id, const std::string& labelText,
                                   const std::vector<std::shared_ptr<UltraCanvasUIElement>>& controls) {
    auto row = CreateContainer(id + "-row", 0, 0, 0, 30);
    row->layout.SetFlexRow()
        .SetFlexGap(8)
        .SetFlexAlignItems(CSSLayout::AlignItems::Center);
    auto label = CreateLabel(id + "-lbl", 0, 0, kLabelW, 24, labelText);
    label->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
    row->AddChild(label);
    for (const auto& control : controls) {
        control->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
        row->AddChild(control);
    }
    return row;
}

std::string UCProjectPropertiesDialog::GetCompilerKind() const {
    if (!kindDropdown_) return pendingKind_;
    const int index = kindDropdown_->GetSelectedIndex();
    return index >= 1 && index <= static_cast<int>(kinds_.size()) ? kinds_[index - 1].first : std::string();
}

// The path as typed, without the spaces around it
std::string UCProjectPropertiesDialog::GetCompilerPath() const {
    std::string path = compilerInput_ ? compilerInput_->GetText() : pendingCompiler_;
    const auto first = path.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = path.find_last_not_of(" \t\r\n");
    return path.substr(first, last - first + 1);
}

} // namespace CoderBox
} // namespace UltraCanvas
