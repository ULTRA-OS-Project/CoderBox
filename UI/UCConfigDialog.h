// UI/UCConfigDialog.h
// CoderBox - Configuration dialog: left treeview of config groups + right panel.
// Selecting a group in the tree swaps the visible panel (DemoApp-style). Groups:
//   Editor   — Font Size (text input) + Font Family (dropdown)
//   Debugger — Display variables (dropdown: Columns / Classic)
//            + Variables grouping (dropdown: Flat / Variable Groups)
//            + Debugger (Automatic / GDB / LLDB / Debug adapter) and the
//              debug adapter's command line
//
// Built as a Custom UltraCanvasModalDialog whose content is added directly to the
// dialog window (see UltraMailAccountWizard) — NOT via AddDialogElement, whose deep
// messageContainer chain crashes the pre-show scroll-offset walk in SetText.
//
// The dialog only reads/writes widget values; the owning app (UCCoderBox_Core)
// seeds it (Set* BEFORE Build()) from CoderBoxConfig and, via onApply, writes the
// values back, persists them, and applies them live.
#pragma once

#include "UltraCanvasModalDialog.h"
#include "UltraCanvasTreeView.h"
#include "UltraCanvasContainer.h"
#include "UltraCanvasDropdown.h"
#include "UltraCanvasTextInput.h"
#include "UltraCanvasLabel.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace UltraCanvas {
namespace CoderBox {

class UCConfigDialog : public UltraCanvas::UltraCanvasModalDialog {
public:
    UCConfigDialog();
    ~UCConfigDialog() override = default;

    // Build the dialog window, tree, group panels, and footer, applying the
    // seeded values while the content subtree is still detached. Call the Set*
    // seeders BEFORE this.
    void Build();

    // Invoked when the user commits (OK or Apply). The app wires this to write
    // widget values into CoderBoxConfig, SaveConfig(), and apply live.
    std::function<void()> onApply;

    // ----- Read current widget values (called from onApply) -----
    float       GetEditorFontSize() const;            // parsed + clamped [6, 72]
    std::string GetEditorFontFamily() const;           // selected dropdown text
    int         GetDebuggerVariablesDisplay() const;   // TreeDisplayMode ordinal: 0=Classic, 1=Columns
    int         GetDebuggerVariablesGrouping() const;  // 0=Flat, 1=Variable Groups
    std::string GetDebugger() const;                   // "auto", "gdb", "lldb" or "adapter"
    std::string GetDebugAdapter() const;               // the adapter's command line

    // ----- Seed values (call BEFORE Build(); they only store, never touch widgets) -----
    void SetEditorFontSize(float size);
    void SetEditorFontFamily(const std::string& family);
    void SetDebuggerVariablesDisplay(int mode);        // TreeDisplayMode ordinal: 0=Classic, 1=Columns
    void SetDebuggerVariablesGrouping(int mode);       // 0=Flat, 1=Variable Groups
    // The debuggers to choose from: each with whether it was found ("GDB
    // (not found)"), so a choice that cannot start is seen as such
    void SetDebugger(const std::string& debugger, bool gdbFound, bool lldbFound);
    void SetDebugAdapter(const std::string& commandLine);

private:
    std::shared_ptr<UltraCanvasContainer> BuildTree();
    std::shared_ptr<UltraCanvasContainer> BuildEditorPanel();
    std::shared_ptr<UltraCanvasContainer> BuildDebuggerPanel();
    std::shared_ptr<UltraCanvasContainer> MakeRow(const std::string& id,
                                                  const std::string& labelText,
                                                  const std::shared_ptr<UltraCanvasUIElement>& control);
    void ApplyValuesToWidgets();                       // push pending values into widgets (call while detached)
    void SelectGroup(const std::string& groupId);      // show one panel, hide the rest

    // Curated monospace font list (no font-enumeration API exists in UltraCanvas).
    static const std::vector<std::string>& FontFamilies();

    // Pending seeded values (applied to widgets in Build()).
    float       pendingFontSize_    = 12.0f;
    std::string pendingFontFamily_  = "Monospace";
    int         pendingVarDisplay_  = 1;               // TreeDisplayMode ordinal (0=Classic, 1=Columns)
    int         pendingVarGrouping_ = 0;               // 0=Flat, 1=Variable Groups
    std::string pendingDebugger_    = "auto";
    std::string pendingDebugAdapter_;
    bool        gdbFound_           = true;
    bool        lldbFound_          = true;

    std::shared_ptr<UltraCanvasTreeView> tree_;

    // One container per group in the right-hand area; only the selected one is
    // SetVisible(true).
    std::shared_ptr<UltraCanvasContainer> editorPanel_;
    std::shared_ptr<UltraCanvasContainer> debuggerPanel_;

    // Editor group widgets.
    std::shared_ptr<UltraCanvasTextInput> fontSizeInput_;
    std::shared_ptr<UltraCanvasDropdown>  fontFamilyDropdown_;

    // Debugger group widgets. Display dropdown order is Columns(0)/Classic(1) for
    // UX; this is the INVERSE of TreeDisplayMode ordinals (Classic=0/Columns=1) —
    // the get/set helpers convert in one place. Grouping dropdown maps 1:1 to the
    // config ordinal (Flat=0, Variable Groups=1).
    std::shared_ptr<UltraCanvasDropdown>  varDisplayDropdown_;
    std::shared_ptr<UltraCanvasDropdown>  varGroupingDropdown_;
    std::shared_ptr<UltraCanvasDropdown>  debuggerDropdown_;   // Automatic / GDB / LLDB / Debug adapter
    std::shared_ptr<UltraCanvasTextInput> debugAdapterInput_;

    // Window sizing.
    static constexpr int kW     = 660;
    static constexpr int kH     = 460;
    static constexpr int kTreeW = 180;
};

} // namespace CoderBox
} // namespace UltraCanvas
