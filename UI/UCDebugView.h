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

// Composite widget for an active debug session. The toolbar drives execution
// control; the left tree shows the call stack (selectable frames) and the right
// tree shows the selected frame's arguments + local variables.
class UCDebugView : public UltraCanvasContainer {
public:
    explicit UCDebugView(const std::string& id);
    ~UCDebugView() override = default;

    // Build the toolbar + split + trees. iconsDir is the absolute path to the
    // Resources media/icons directory (with trailing separator); pass "" for none.
    void Initialize(const std::string& iconsDir);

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
    std::shared_ptr<UltraCanvasColumnsTreeView>  variablesTree_;

    std::vector<StackFrame> frames_;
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
