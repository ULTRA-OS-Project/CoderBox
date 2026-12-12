// UI/UCNewProjectDialog.cpp
#include "UCNewProjectDialog.h"
#include "UltraCanvasButton.h"
#include "UltraCanvasNativeDialogs.h"
#include "../Build/UCBuildManager.h"

namespace UltraCanvas {
namespace CoderBox {

const std::vector<NewProjectLanguage>& NewProjectLanguages() {
    static const std::vector<NewProjectLanguage> languages = [] {
        std::vector<NewProjectLanguage> list = {
            {"C++ (CMake)", CompilerType::GPlusPlus, true, "main.cpp"},
            {"C (CMake)",   CompilerType::GCC,       true, "main.c"},
        };
#ifdef CODERBOX_PLUGIN_PYTHON_ENABLED
        list.push_back({"Python", CompilerType::Python, false, "main.py"});
#endif
#ifdef CODERBOX_PLUGIN_JAVA_ENABLED
        list.push_back({"Java", CompilerType::Java, false, "Main.java"});
#endif
#ifdef CODERBOX_PLUGIN_GO_ENABLED
        list.push_back({"Go", CompilerType::Go, false, "main.go"});
#endif
#ifdef CODERBOX_PLUGIN_RUST_ENABLED
        list.push_back({"Rust", CompilerType::Rust, false, "main.rs"});
#endif
#ifdef CODERBOX_PLUGIN_CSHARP_ENABLED
        list.push_back({"C#", CompilerType::CSharp, false, "Program.cs"});
#endif
#ifdef CODERBOX_PLUGIN_FORTRAN_ENABLED
        list.push_back({"Fortran", CompilerType::Fortran, false, "main.f90"});
#endif
#ifdef CODERBOX_PLUGIN_LUA_ENABLED
        list.push_back({"Lua", CompilerType::Lua, false, "main.lua"});
#endif
#ifdef CODERBOX_PLUGIN_FREEPASCAL_ENABLED
        list.push_back({"Pascal (Free Pascal)", CompilerType::FreePascal, false, "main.pas"});
#endif
        return list;
    }();
    return languages;
}

std::string NewProjectMainFileText(const NewProjectLanguage& language, const std::string& projectName) {
    const std::string greeting = "Hello from " + projectName;
    switch (language.compiler) {
        case CompilerType::GCC:
            return "#include <stdio.h>\n\n"
                   "int main(void) {\n"
                   "    printf(\"" + greeting + "\\n\");\n"
                   "    return 0;\n"
                   "}\n";
        case CompilerType::Python:
            return "def main():\n"
                   "    print(\"" + greeting + "\")\n\n\n"
                   "if __name__ == \"__main__\":\n"
                   "    main()\n";
        case CompilerType::Java:
            return "public class Main {\n"
                   "    public static void main(String[] args) {\n"
                   "        System.out.println(\"" + greeting + "\");\n"
                   "    }\n"
                   "}\n";
        case CompilerType::Go:
            return "package main\n\n"
                   "import \"fmt\"\n\n"
                   "func main() {\n"
                   "\tfmt.Println(\"" + greeting + "\")\n"
                   "}\n";
        case CompilerType::Rust:
            return "fn main() {\n"
                   "    println!(\"" + greeting + "\");\n"
                   "}\n";
        case CompilerType::CSharp:
            return "using System;\n\n"
                   "class Program\n"
                   "{\n"
                   "    static void Main()\n"
                   "    {\n"
                   "        Console.WriteLine(\"" + greeting + "\");\n"
                   "    }\n"
                   "}\n";
        case CompilerType::Fortran:
            return "program main\n"
                   "    implicit none\n"
                   "    print *, \"" + greeting + "\"\n"
                   "end program main\n";
        case CompilerType::Lua:
            return "print(\"" + greeting + "\")\n";
        case CompilerType::FreePascal:
            return "program main;\n\n"
                   "begin\n"
                   "    WriteLn('" + greeting + "');\n"
                   "end.\n";
        default:
            return "#include <iostream>\n\n"
                   "int main() {\n"
                   "    std::cout << \"" + greeting + "\\n\";\n"
                   "    return 0;\n"
                   "}\n";
    }
}

void UCNewProjectDialog::Build(UltraCanvasWindowBase* parentWindow) {
    parentWindow_ = parentWindow;

    DialogConfig cfg;
    cfg.title      = "New Project";
    cfg.width      = kW;
    cfg.height     = kH;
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

    nameInput_ = std::make_shared<UltraCanvasTextInput>("np-name", 0, 0, 380, 28);
    nameInput_->SetText(pendingName_);
    nameInput_->onTextChanged = [this](const std::string&) { UpdateSummary(); };

    languageDropdown_ = std::make_shared<UltraCanvasDropdown>("np-language", 0, 0, 380, 28);
    // A language whose compiler CoderBox did not find is still offered (it
    // can be installed, or named in Project > Properties) but marked
    for (const auto& language : NewProjectLanguages()) {
        languageDropdown_->AddItem(MissingToolchain(language).empty() ? language.label
                                                                      : language.label + " (not found)");
    }
    const int languageCount = static_cast<int>(NewProjectLanguages().size());
    languageDropdown_->SetSelectedIndex(pendingLanguage_ >= 0 && pendingLanguage_ < languageCount ? pendingLanguage_ : 0,
                                        false);
    languageDropdown_->onSelectionChanged = [this](int, const DropdownItem&) { UpdateSummary(); };

    locationInput_ = std::make_shared<UltraCanvasTextInput>("np-location", 0, 0, 380, 28);
    locationInput_->SetText(pendingLocation_);
    locationInput_->onTextChanged = [this](const std::string&) { UpdateSummary(); };
    auto browse = std::make_shared<UltraCanvasButton>("np-browse", 0, 0, 90, 28, "Browse...");
    browse->onClick = [this] {
        std::string folder = UltraCanvasNativeDialogs::SelectFolder("Folder to make the project in",
                                                                    GetLocation(), parentWindow_);
        if (!folder.empty()) {
            locationInput_->SetText(folder);
            UpdateSummary();
        }
    };

    summaryLabel_ = CreateLabel("np-summary", 0, 0, kW - 28, 64, "");
    summaryLabel_->SetWrap(TextWrap::WrapWord);
    summaryLabel_->layoutItem.SetAlignSelf(CSSLayout::AlignSelf::Stretch);

    auto footer = CreateContainer("np-footer");
    footer->layout.SetFlexRow()
        .SetFlexJustifyContent(CSSLayout::JustifyContent::End)
        .SetFlexAlignItems(CSSLayout::AlignItems::Center)
        .SetFlexGap(8);
    auto cancel = std::make_shared<UltraCanvasButton>("np-cancel", 0, 0, 90, 30, "Cancel");
    cancel->onClick = [this] { CloseDialog(DialogResult::Cancel); };
    auto create = std::make_shared<UltraCanvasButton>("np-create", 0, 0, 90, 30, "Create");
    create->onClick = [this] {
        if (!onCreate || onCreate()) CloseDialog(DialogResult::OK);
    };
    for (auto& button : {cancel, create}) {
        button->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
        footer->AddChild(button);
    }

    UpdateSummary();

    AddChild(MakeRow("np-name", "Name", {nameInput_}));
    AddChild(MakeRow("np-language", "Language", {languageDropdown_}));
    AddChild(MakeRow("np-location", "Location", {locationInput_, browse}));
    AddChild(summaryLabel_);
    summaryLabel_->layoutItem.SetFlexGrow(1);
    AddChild(footer);
    footer->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
}

std::shared_ptr<UltraCanvasContainer>
UCNewProjectDialog::MakeRow(const std::string& id, const std::string& labelText,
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

// The line under the fields says what Create makes: the folder and the file
// the project starts with
void UCNewProjectDialog::UpdateSummary() {
    if (!summaryLabel_) return;
    const int index = GetLanguageIndex();
    const auto& languages = NewProjectLanguages();
    if (index < 0 || index >= static_cast<int>(languages.size())) return;
    const auto& language = languages[index];
    std::string name = GetProjectName();
    std::string text = "Creates the folder " + (name.empty() ? std::string("<name>") : name) +
                       " in Location, with " + language.mainFile +
                       (language.cmake ? " and a CMakeLists.txt" : " and " + name + ".ucproj");
    const std::string missing = MissingToolchain(language);
    if (!missing.empty()) {
        text += ". " + missing + (language.cmake
            ? ": it builds once that is installed."
            : ": it builds once that is installed, or its compiler is named in Project > Properties.");
    }
    summaryLabel_->SetText(text);
}

std::string UCNewProjectDialog::MissingToolchain(const NewProjectLanguage& language) const {
    auto& registry = UCCompilerPluginRegistry::Instance();
    if (registry.IsDetecting()) return {};   // not known yet: nothing said
    std::string name = language.label;
    if (const auto paren = name.find(" ("); paren != std::string::npos) name.erase(paren);
    auto plugin = registry.GetPlugin(language.compiler);
    if (!plugin || !plugin->IsAvailable()) {
        return "CoderBox did not find a " + name + (language.cmake ? " compiler" : " toolchain") + " on this computer";
    }
    if (language.cmake && !CommandExists("cmake")) return "CoderBox did not find CMake on this computer";
    return {};
}

std::string UCNewProjectDialog::GetProjectName() const {
    return nameInput_ ? nameInput_->GetText() : pendingName_;
}

int UCNewProjectDialog::GetLanguageIndex() const {
    return languageDropdown_ ? languageDropdown_->GetSelectedIndex() : pendingLanguage_;
}

std::string UCNewProjectDialog::GetLocation() const {
    return locationInput_ ? locationInput_->GetText() : pendingLocation_;
}

} // namespace CoderBox
} // namespace UltraCanvas
