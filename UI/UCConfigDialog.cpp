// UI/UCConfigDialog.cpp
#include "UCConfigDialog.h"
#include "UCMarkupText.h"   // ApplyCoderBoxTreeLook
#include "UltraCanvasButton.h"

#include <cstdio>

namespace UltraCanvas {
namespace CoderBox {

namespace {
// The Debugger dropdown's items, as the configuration stores them
const char* const kDebuggers[4] = {"auto", "gdb", "lldb", "adapter"};
}

UCConfigDialog::UCConfigDialog() = default;

const std::vector<std::string>& UCConfigDialog::FontFamilies() {
    // No font-enumeration API exists in UltraCanvas; offer a curated list biased
    // to monospace families (this is a code editor). SetEditorFontFamily() adds
    // any saved family that isn't in this list so a custom value is never lost.
    static const std::vector<std::string> kFonts = {
        "Monospace",
        "DejaVu Sans Mono",
        "Liberation Mono",
        "Courier New",
        "Consolas",
        "Menlo",
        "Fira Code",
        "JetBrains Mono",
        "Source Code Pro",
        "Ubuntu Mono",
    };
    return kFonts;
}

void UCConfigDialog::Build() {
    DialogConfig cfg;
    cfg.title      = "CoderBox — Configuration";
    cfg.width      = kW;
    cfg.height     = kH;
    cfg.message    = "";
    cfg.dialogType = DialogType::Custom;          // Custom => no type icon
    cfg.buttons    = DialogButtons::NoButtons;     // we supply our own footer
    cfg.position   = DialogPosition::CenterParent;
    cfg.resizable  = true;
    CreateDialog(cfg);

    // Custom dialog: lay out our own content directly on the dialog window (see
    // UltraMailAccountWizard). Keep the fixed size and hide the base dialog's
    // (empty) message section so it doesn't reserve space.
    autoSizeHeight = false;
    if (contentSection) contentSection->SetVisible(false);

    layout.SetFlexColumn()
          .SetFlexGap(10)
          .SetFlexAlignItems(CSSLayout::AlignItems::Stretch);
    SetPadding(12);

    // ----- Body: [ tree | right ] (flex row) -----
    auto body = CreateContainer("cfg-body");
    body->layout.SetFlexRow()
        .SetFlexGap(12)
        .SetFlexAlignItems(CSSLayout::AlignItems::Stretch);

    auto sidebar = BuildTree();                    // fixed-width left column
    sidebar->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
    body->AddChild(sidebar);

    auto right = CreateContainer("cfg-right");
    right->layout.SetFlexColumn().SetFlexAlignItems(CSSLayout::AlignItems::Stretch);
    right->layoutItem.SetFlexGrow(1).SetFlexShrink(1);

    editorPanel_ = BuildEditorPanel();
    editorPanel_->layoutItem.SetFlexGrow(1);
    right->AddChild(editorPanel_);

    debuggerPanel_ = BuildDebuggerPanel();
    debuggerPanel_->layoutItem.SetFlexGrow(1);
    right->AddChild(debuggerPanel_);

    body->AddChild(right);

    // ----- Footer: Cancel / Apply / OK, right-aligned -----
    auto footer = CreateContainer("cfg-footer");
    footer->layout.SetFlexRow()
        .SetFlexJustifyContent(CSSLayout::JustifyContent::End)
        .SetFlexAlignItems(CSSLayout::AlignItems::Center)
        .SetFlexGap(8);

    auto cancel = std::make_shared<UltraCanvasButton>("cfg-cancel", 0, 0, 90, 30, "Cancel");
    cancel->onClick = [this]{ CloseDialog(DialogResult::Cancel); };
    auto apply = std::make_shared<UltraCanvasButton>("cfg-apply", 0, 0, 90, 30, "Apply");
    apply->onClick = [this]{ if (onApply) onApply(); };
    auto ok = std::make_shared<UltraCanvasButton>("cfg-ok", 0, 0, 90, 30, "OK");
    ok->onClick = [this]{ if (onApply) onApply(); CloseDialog(DialogResult::OK); };
    for (auto& b : {cancel, apply, ok}) {
        b->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
        footer->AddChild(b);
    }

    // Seed the widgets and pick the default group while everything is still
    // detached from the dialog window (avoids the pre-show scroll-offset walk
    // that crashes on a deep, not-yet-realized parent chain).
    ApplyValuesToWidgets();
    SelectGroup("editor");

    // Attach content to the dialog window.
    AddChild(body);
    body->layoutItem.SetFlexGrow(1).SetFlexShrink(1);
    AddChild(footer);
    footer->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
}

std::shared_ptr<UltraCanvasContainer> UCConfigDialog::BuildTree() {
    auto sidebar = CreateContainer("cfg-sidebar", 0, 0, kTreeW, 0);
    sidebar->layout.SetFlexColumn().SetFlexAlignItems(CSSLayout::AlignItems::Stretch);

    tree_ = std::make_shared<UltraCanvasTreeView>("cfg-tree", 0, 0, kTreeW, 100);
    tree_->SetSelectionMode(TreeSelectionMode::Single);
    tree_->SetShowExpandButtons(false);
    ApplyCoderBoxTreeLook(*tree_);
    tree_->SetRootNode(TreeNodeData("__root__", "Settings"));
    tree_->AddNode("__root__", TreeNodeData("editor",   "Editor"));
    tree_->AddNode("__root__", TreeNodeData("debugger", "Debugger"));
    if (auto* root = tree_->GetRootNode()) tree_->ExpandNode(root);

    tree_->onNodeSelected = [this](TreeNode* n) {
        if (n && n->data.nodeId != "__root__") SelectGroup(n->data.nodeId);
    };
    tree_->layoutItem.SetFlexGrow(1).SetAlignSelf(CSSLayout::AlignSelf::Stretch);
    sidebar->AddChild(tree_);

    if (auto* n = tree_->FindNode("editor")) tree_->SelectNode(n, false);
    return sidebar;
}

std::shared_ptr<UltraCanvasContainer>
UCConfigDialog::MakeRow(const std::string& id, const std::string& labelText,
                        const std::shared_ptr<UltraCanvasUIElement>& control) {
    auto row = CreateContainer(id + "-row", 0, 0, 0, 30);
    row->layout.SetFlexRow()
        .SetFlexGap(8)
        .SetFlexAlignItems(CSSLayout::AlignItems::Center);

    auto label = CreateLabel(id + "-lbl", 0, 0, 130, 24, labelText);
    label->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
    row->AddChild(label);

    control->layoutItem.SetFlexGrow(0).SetFlexShrink(0);
    row->AddChild(control);
    return row;
}

std::shared_ptr<UltraCanvasContainer> UCConfigDialog::BuildEditorPanel() {
    auto panel = CreateContainer("cfg-editor-panel");
    panel->SetPadding(8);
    panel->layout.SetFlexColumn()
        .SetFlexGap(10)
        .SetFlexAlignItems(CSSLayout::AlignItems::Stretch);

    fontSizeInput_ = std::make_shared<UltraCanvasTextInput>("cfg-editor-size", 0, 0, 120, 28);
    fontSizeInput_->SetInputType(TextInputType::Number);
    panel->AddChild(MakeRow("cfg-editor-size", "Font Size", fontSizeInput_));

    fontFamilyDropdown_ = std::make_shared<UltraCanvasDropdown>("cfg-editor-fam", 0, 0, 220, 28);
    for (const auto& f : FontFamilies()) fontFamilyDropdown_->AddItem(f);
    panel->AddChild(MakeRow("cfg-editor-fam", "Font Family", fontFamilyDropdown_));

    return panel;
}

std::shared_ptr<UltraCanvasContainer> UCConfigDialog::BuildDebuggerPanel() {
    auto panel = CreateContainer("cfg-debugger-panel");
    panel->SetPadding(8);
    panel->layout.SetFlexColumn()
        .SetFlexGap(10)
        .SetFlexAlignItems(CSSLayout::AlignItems::Stretch);

    varDisplayDropdown_ = std::make_shared<UltraCanvasDropdown>("cfg-dbg-disp", 0, 0, 220, 28);
    varDisplayDropdown_->AddItem("Columns");   // index 0
    varDisplayDropdown_->AddItem("Classic");   // index 1
    panel->AddChild(MakeRow("cfg-dbg-disp", "Display variables", varDisplayDropdown_));

    // Grouping is orthogonal to the display mode above: it partitions the
    // variables into Current Line / Block / Function sections. Order maps 1:1 to
    // the stored ordinal (Flat=0, Variable Groups=1).
    varGroupingDropdown_ = std::make_shared<UltraCanvasDropdown>("cfg-dbg-group", 0, 0, 220, 28);
    varGroupingDropdown_->AddItem("Flat");             // index 0
    varGroupingDropdown_->AddItem("Variable Groups");  // index 1
    panel->AddChild(MakeRow("cfg-dbg-group", "Variables grouping", varGroupingDropdown_));

    // Which debugger Debug starts. Items in the order of kDebuggers
    debuggerDropdown_ = std::make_shared<UltraCanvasDropdown>("cfg-dbg-which", 0, 0, 220, 28);
    debuggerDropdown_->AddItem("Automatic");
    debuggerDropdown_->AddItem(gdbFound_ ? "GDB" : "GDB (not found)");
    debuggerDropdown_->AddItem(lldbFound_ ? "LLDB" : "LLDB (not found)");
    debuggerDropdown_->AddItem("Debug adapter");
    panel->AddChild(MakeRow("cfg-dbg-which", "Debugger", debuggerDropdown_));

    // A Debug Adapter Protocol program's command line: lldb-dap, or
    // "python -m debugpy.adapter" for Python
    debugAdapterInput_ = std::make_shared<UltraCanvasTextInput>("cfg-dbg-adapter", 0, 0, 220, 28);
    debugAdapterInput_->SetPlaceholder("lldb-dap");
    panel->AddChild(MakeRow("cfg-dbg-adapter", "Debug adapter", debugAdapterInput_));

#ifndef CODERBOX_DEBUGGER_ENABLED
    auto note = CreateLabel("cfg-dbg-note", 0, 0, 400, 40,
        "(Debugger not built in this configuration; the setting is saved for future use.)");
    note->layoutItem.SetAlignSelf(CSSLayout::AlignSelf::Stretch);
    panel->AddChild(note);
#endif

    return panel;
}

void UCConfigDialog::SelectGroup(const std::string& groupId) {
    const bool editor = (groupId == "editor");
    if (editorPanel_)   editorPanel_->SetVisible(editor);
    if (debuggerPanel_) debuggerPanel_->SetVisible(!editor);
    RequestRedraw();
}

// ===== Value get/set =====

void UCConfigDialog::ApplyValuesToWidgets() {
    if (fontSizeInput_) {
        std::string s;
        if (pendingFontSize_ == static_cast<long>(pendingFontSize_)) {
            s = std::to_string(static_cast<long>(pendingFontSize_));
        } else {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1f", pendingFontSize_);
            s = buf;
        }
        fontSizeInput_->SetText(s);
    }
    if (fontFamilyDropdown_) {
        const auto& fonts = FontFamilies();
        int idx = -1;
        for (int i = 0; i < static_cast<int>(fonts.size()); ++i) {
            if (fonts[i] == pendingFontFamily_) { idx = i; break; }
        }
        if (idx < 0) {
            fontFamilyDropdown_->AddItem(pendingFontFamily_);
            idx = fontFamilyDropdown_->GetItemCount() - 1;
        }
        fontFamilyDropdown_->SetSelectedIndex(idx, false);
    }
    if (varDisplayDropdown_) {
        // pendingVarDisplay_: TreeDisplayMode ordinal (0=Classic, 1=Columns).
        // Dropdown: 0=Columns, 1=Classic.
        varDisplayDropdown_->SetSelectedIndex(pendingVarDisplay_ == 1 ? 0 : 1, false);
    }
    if (varGroupingDropdown_) {
        // 1:1 with the stored ordinal (0=Flat, 1=Variable Groups).
        varGroupingDropdown_->SetSelectedIndex(pendingVarGrouping_ == 1 ? 1 : 0, false);
    }
    if (debuggerDropdown_) {
        int index = 0;
        for (int i = 0; i < 4; ++i) {
            if (pendingDebugger_ == kDebuggers[i]) index = i;
        }
        debuggerDropdown_->SetSelectedIndex(index, false);
    }
    if (debugAdapterInput_) debugAdapterInput_->SetText(pendingDebugAdapter_);
}

float UCConfigDialog::GetEditorFontSize() const {
    if (!fontSizeInput_) return pendingFontSize_;
    try {
        float v = std::stof(fontSizeInput_->GetText());
        if (v < 6.0f)  v = 6.0f;
        if (v > 72.0f) v = 72.0f;
        return v;
    } catch (...) {
        return pendingFontSize_;
    }
}

std::string UCConfigDialog::GetEditorFontFamily() const {
    if (fontFamilyDropdown_) {
        if (const DropdownItem* it = fontFamilyDropdown_->GetSelectedItem()) return it->text;
    }
    return pendingFontFamily_;
}

int UCConfigDialog::GetDebuggerVariablesDisplay() const {
    // Dropdown: 0=Columns, 1=Classic. TreeDisplayMode ordinal: 0=Classic, 1=Columns.
    if (!varDisplayDropdown_) return pendingVarDisplay_;
    return varDisplayDropdown_->GetSelectedIndex() == 0 ? 1 : 0;
}

int UCConfigDialog::GetDebuggerVariablesGrouping() const {
    // Dropdown maps 1:1 to the stored ordinal (0=Flat, 1=Variable Groups).
    if (!varGroupingDropdown_) return pendingVarGrouping_;
    return varGroupingDropdown_->GetSelectedIndex() == 1 ? 1 : 0;
}

std::string UCConfigDialog::GetDebugger() const {
    if (!debuggerDropdown_) return pendingDebugger_;
    const int index = debuggerDropdown_->GetSelectedIndex();
    return index >= 0 && index < 4 ? kDebuggers[index] : "auto";
}

std::string UCConfigDialog::GetDebugAdapter() const {
    return debugAdapterInput_ ? debugAdapterInput_->GetText() : pendingDebugAdapter_;
}

void UCConfigDialog::SetDebugger(const std::string& debugger, bool gdbFound, bool lldbFound) {
    pendingDebugger_ = debugger;
    gdbFound_ = gdbFound;
    lldbFound_ = lldbFound;
}

void UCConfigDialog::SetDebugAdapter(const std::string& commandLine) {
    pendingDebugAdapter_ = commandLine;
}

void UCConfigDialog::SetEditorFontSize(float size) {
    pendingFontSize_ = size;
}

void UCConfigDialog::SetEditorFontFamily(const std::string& family) {
    pendingFontFamily_ = family;
}

void UCConfigDialog::SetDebuggerVariablesDisplay(int mode) {
    pendingVarDisplay_ = mode;
}

void UCConfigDialog::SetDebuggerVariablesGrouping(int mode) {
    pendingVarGrouping_ = mode;
}

} // namespace CoderBox
} // namespace UltraCanvas
