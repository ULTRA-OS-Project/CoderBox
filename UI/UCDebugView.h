// UI/UCDebugView.h
// CoderBox - CLion-style debug view: toolbar + [call stack | variables].
// Hosted in the "Debug" tab of the bottom output console.
#pragma once

#include "UltraCanvasContainer.h"
#include "UltraCanvasToolbar.h"
#include "UltraCanvasButton.h"
#include "UltraCanvasSplitPane.h"
#include "UltraCanvasTreeView.h"
#include "UltraCanvasColumnsTreeView.h"
#include "../Debug/Types/UCDebugStructs.h"   // StackFrame, Variable, DebugSessionState

#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <unordered_map>

namespace UltraCanvas {
namespace CoderBox {

// Colours of the debug view. Light() matches CoderBox's light theme (white
// panels, dark text, the editor's blue for selection); Dark() matches the
// dark theme.
struct UCDebugViewColors {
    Color background;        // panel and both trees
    Color text;              // frame names, variable names and values
    Color typeText;          // Type column text
    Color typeBackground;    // fill behind the Type cell (Transparent = none)
    Color groupText;         // Current Line / Block / Function headings
    Color selection;         // selected row
    Color hover;             // row under the mouse
    Color headerBackground;  // Name / Type / Value header band
    Color headerText;
    Color headerBorder;

    static UCDebugViewColors Light() {
        return { Color(255, 255, 255), Color(40, 40, 40),
                 Color(38, 127, 153), Colors::Transparent,
                 Color(0, 102, 170),
                 Color(204, 232, 255), Color(229, 243, 255),
                 Color(238, 238, 238), Color(40, 40, 40), Color(200, 200, 200) };
    }
    static UCDebugViewColors Dark() {
        return { Color(37, 37, 38), Color(204, 204, 204),
                 Color(78, 201, 176), Colors::Transparent,
                 Color(255, 190, 130),
                 Color(9, 71, 113), Color(55, 55, 58),
                 Color(60, 60, 60), Color(220, 220, 220), Color(90, 90, 90) };
    }
};

// The variables tree. Before painting it fits its columns to the rows that are
// showing: Name as wide as the widest (indented) name and Type as wide as the
// widest type, so Value gets all the remaining width. Name is cut short only
// when showing it in full would squeeze Value below a third of the row (Type
// is capped at a quarter). Once the user drags a column boundary their widths
// are kept.
class UCVariablesTreeView : public UltraCanvasColumnsTreeView {
public:
    using UltraCanvasColumnsTreeView::UltraCanvasColumnsTreeView;
    void Render(IRenderContext* ctx, const Rect2Df& dirtyRect) override;

private:
    void FitColumns(IRenderContext* ctx);

    size_t fitSignature_ = 0;    // visible names/types + row width at the last fit
    int    fittedName_ = 0;      // widths the last fit set (0 = none yet)
    int    fittedType_ = 0;
    bool   userSized_ = false;   // the user resized a column: stop fitting
};

// Composite widget for an active debug session. The toolbar drives execution
// control; the left tree shows the call stack (selectable frames) and the right
// tree shows the selected frame's arguments + local variables.
class UCDebugView : public UltraCanvasContainer {
public:
    explicit UCDebugView(const std::string& id);
    ~UCDebugView() override = default;

    // Build the toolbar + split + trees. iconsDir is the absolute path to the
    // Resources media/icons directory (with trailing separator); pass "" for none.
    void Initialize(const std::string& iconsDir,
                    const UCDebugViewColors& colors = UCDebugViewColors::Light());

    // The Stop / Continue / Step toolbar, for the host to theme.
    std::shared_ptr<UltraCanvasToolbar> GetToolbar() const { return toolbar_; }

    // ----- Data updates -----
    void SetCallStack(const std::vector<StackFrame>& frames);

    // Drop the whole per-frame variables cache. Call once per stop, before the
    // first ShowFrame(), so a new stop regenerates variables from scratch.
    void ResetVariables();
    // Display the variables for a stack frame. First visit fetches the frame's
    // combined arguments + locals (via onFetchFrameVariables) and shows them one
    // level deep; a revisited frame is restored from cache with its previous
    // expansion state intact. Assumes the frame is already selected in GDB.
    void ShowFrame(int frameLevel);

    void Clear();
    void SetState(DebugSessionState state);

    // ----- Variables display mode (Columns / Classic) -----
    // Forwards to the columnar variables tree; safe to call at any time. Wired
    // to the "Display variables" setting in the Configuration dialog.
    void SetVariablesDisplayMode(TreeDisplayMode mode);
    TreeDisplayMode GetVariablesDisplayMode() const;

    // ----- Variables grouping (Flat / Variable Groups) -----
    // Orthogonal to the display mode: in Groups mode the frame's variables are
    // partitioned into Current Line / Current Block / Current Function sections.
    // Requires backend lexical-scope info (onFetchVariableScopes); when that is
    // empty (e.g. LLDB, or a GDB without Python) it transparently falls back to
    // a flat list. Wired to the "Variables grouping" setting.
    enum class VariableGroupingMode { Flat, Groups };
    void SetVariablesGroupingMode(VariableGroupingMode mode);
    VariableGroupingMode GetVariablesGroupingMode() const { return groupingMode_; }

    // ----- Callbacks (wired by the app to UCDebugManager) -----
    std::function<void()> onStop;
    std::function<void()> onContinue;
    std::function<void()> onPause;
    std::function<void()> onStepOver;
    std::function<void()> onStepInto;
    std::function<void()> onStepOut;
    std::function<void(int frameLevel)> onFrameSelected;

    // Fetch a frame's top-level variables (combined arguments + locals) for the
    // currently selected frame. Wired by the app to UCDebugManager.
    std::function<std::vector<Variable>(int frameLevel)> onFetchFrameVariables;
    // Fetch the children of an expandable variable on demand (wired by the app
    // to UCDebugManager::ExpandVariable). Returns the child variables.
    std::function<std::vector<Variable>(int variablesReference)> onExpandVariable;

    // Fetch lexical-scope metadata for the currently selected frame (wired to
    // UCDebugManager::GetVariableScopes). Only used in Groups mode; an empty
    // result makes the view fall back to a flat list.
    std::function<std::vector<VariableScopeInfo>()> onFetchVariableScopes;
    // Fetch the text of a 1-based source line (wired by the app to read the
    // resolved source file). Used in Groups mode to detect variables *used* on
    // the current line. Optional — if unset, only declared-on-line is detected.
    std::function<std::string(const std::string& file, int line)> onFetchLineText;

private:
    void BuildUI(const std::string& iconsDir);
    void UpdateButtons();

    // One entry in the per-frame variable tree cache. Owns its children so the
    // raw VarNode* stored in nodeToVar_ stays valid as children are appended.
    struct VarNode {
        Variable var;
        bool expanded = false;   // user-expanded in the tree?
        bool loaded   = false;   // children already fetched from GDB this stop?
        std::vector<std::unique_ptr<VarNode>> children;
    };

    // Rebuild the variables tree widget from frameVars_[currentFrame_], honoring
    // each node's cached expanded/loaded state.
    void RenderCurrentFrame();
    // Render the current frame's top-level variables as Current Line / Block /
    // Function group sections. Returns false if scope info is unavailable, so the
    // caller falls back to the flat layout. Assumes the tree root is already set.
    bool RenderGroupedFrame(std::vector<std::unique_ptr<VarNode>>& roots);
    // Locate the cached frame with the given level (StackFrame::level), or null.
    const StackFrame* FindFrame(int level) const;
    // Recursively add a VarNode (and, if expanded+loaded, its children) to the
    // tree under parentId; collapsed-but-expandable nodes get a placeholder.
    std::string AddVarNodeRecursive(const std::string& parentId, VarNode* n);
    // Tree expand/collapse handlers that keep the cache in sync + lazily load.
    void OnVariableNodeExpanded(TreeNode* node);
    void OnVariableNodeCollapsed(TreeNode* node);

    std::shared_ptr<UltraCanvasToolbar>   toolbar_;
    std::shared_ptr<UltraCanvasButton>    btnStop_;
    std::shared_ptr<UltraCanvasButton>    btnContinue_;
    std::shared_ptr<UltraCanvasButton>    btnPause_;
    std::shared_ptr<UltraCanvasButton>    btnStepOver_;
    std::shared_ptr<UltraCanvasButton>    btnStepInto_;
    std::shared_ptr<UltraCanvasButton>    btnStepOut_;

    std::shared_ptr<UltraCanvasSplitPane>        split_;
    std::shared_ptr<UltraCanvasTreeView>         callStackTree_;
    std::shared_ptr<UCVariablesTreeView>  variablesTree_;

    std::vector<StackFrame> frames_;
    UCDebugViewColors colors_ = UCDebugViewColors::Light();
    DebugSessionState state_ = DebugSessionState::Inactive;
    bool suppressFrameCallback_ = false;  // guard programmatic selection

    // Per-frame variables cache (valid for the duration of one stop).
    std::unordered_map<int, std::vector<std::unique_ptr<VarNode>>> frameVars_;  // frame level -> roots
    std::unordered_map<std::string, VarNode*> nodeToVar_;   // current render: node id -> VarNode
    int currentFrame_ = 0;
    int varNodeSeq_ = 0;                    // unique tree-node id counter
    bool suppressVarCallback_ = false;      // guard programmatic expand during render
    VariableGroupingMode groupingMode_ = VariableGroupingMode::Flat;
};

} // namespace CoderBox
} // namespace UltraCanvas
