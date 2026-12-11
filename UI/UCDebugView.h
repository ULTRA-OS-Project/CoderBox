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
#include "UltraCanvasTabbedContainer.h"
#include "UltraCanvasTheme.h"
#include "../Debug/Types/UCDebugStructs.h"   // StackFrame, Variable, DebugSessionState

#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <unordered_map>
#include <map>
#include <set>

namespace UltraCanvas {
namespace CoderBox {

// The debug view's own colours over the theme. The trees take the theme like
// every element (their ground, ink, hover and selection - "tree.selection" -
// follow it); these are what CoderBox adds: the Type / Location column, the
// header band, the group headings, library frames, and the values that
// changed or failed. Each is a CoderBox element role (UCCoderBoxTheme.h), with
// a fallback from the theme's roles for a theme that does not name it.
struct UCDebugViewColors {
    Color typeText;          // Type column text
    Color typeBackground;    // fill behind the Type cell (Transparent = none)
    Color groupText;         // Current Line / Block / Function headings
    Color headerBackground;  // Name / Type / Value header band
    Color headerText;
    Color headerBorder;
    Color mutedText;         // library / system frames in the call stack
    Color changedText;       // a watch or register value that changed in the last step
    Color errorText;         // a watch that cannot be evaluated

    static UCDebugViewColors FromTheme(const UltraCanvasTheme& theme);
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
    bool OnEvent(const UCEvent& event) override;
    // The theme, then the debug view's colours over it (afterTheme).
    void ApplyTheme(const UltraCanvasTheme& theme) override;
    std::function<void(UltraCanvasColumnsTreeView&)> afterTheme;

    // A key pressed while the tree has focus; return true to consume it
    // (the Watches tab removes the selected watch on Delete). The tree's own
    // keys (the arrows, Enter, Space, Home, End) are not seen here unless the
    // handler lets them through.
    std::function<bool(const UCEvent&)> onKeyDown;

private:
    void FitColumns(IRenderContext* ctx);

    size_t fitSignature_ = 0;    // visible names/types + row width at the last fit
    int    fittedName_ = 0;      // widths the last fit set (0 = none yet)
    int    fittedType_ = 0;
    bool   userSized_ = false;   // the user resized a column: stop fitting
};

// The call stack tree: Function on the left, Location (file:line) on the
// right. Before painting it sizes Location to the widest location showing,
// at most 35% of the row - but the user's own frames' locations always fit,
// up to 45% - and gives Function the rest. A column drag by the user stops
// the fitting.
class UCFramesTreeView : public UltraCanvasColumnsTreeView {
public:
    using UltraCanvasColumnsTreeView::UltraCanvasColumnsTreeView;
    void Render(IRenderContext* ctx, const Rect2Df& dirtyRect) override;
    // The theme, then the debug view's colours over it (afterTheme).
    void ApplyTheme(const UltraCanvasTheme& theme) override;
    std::function<void(UltraCanvasColumnsTreeView&)> afterTheme;

private:
    void FitColumns(IRenderContext* ctx);

    size_t fitSignature_ = 0;
    int    fittedLocation_ = 0;
    bool   userSized_ = false;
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
    // The view follows the theme (UltraCanvasTheme::Current()).
    void Initialize(const std::string& iconsDir);
    // The Stop / Continue / Step toolbar.
    std::shared_ptr<UltraCanvasToolbar> GetToolbar() const { return toolbar_; }

    // The theme changed: the trees take it, then the debug view's colours,
    // and the rows already shown are recoloured.
    void OnThemeChanged(const UltraCanvasTheme& theme) override;

    // ----- Watches -----
    // The watch expressions, in the order shown. Setting them (e.g. from the
    // project's saved settings) does not call onWatchesChanged.
    void SetWatchExpressions(const std::vector<std::string>& expressions);
    const std::vector<std::string>& GetWatchExpressions() const { return watchExprs_; }
    void AddWatch(const std::string& expression);
    void ShowWatchesTab();

    // ----- Data updates -----
    // Show a stop's call stack. Your own code is listed in full; a run of two
    // or more library / system frames between them is folded into one grey
    // row (named after the frame your code called) that expands to the frames.
    // Frame 0 is selected (its group opened) without calling onFrameSelected.
    void SetCallStack(const std::vector<StackFrame>& frames);
    // The frame with the given level (StackFrame::level) of the last
    // SetCallStack, or null.
    const StackFrame* FindFrame(int level) const;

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
    // Is this frame the user's own code (shown in full) rather than a library
    // or system frame (greyed, runs folded)? Wired by the app to "the source
    // file exists and is in the project". Unset: any frame with source.
    std::function<bool(const StackFrame&)> isUserFrame;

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

    // Evaluate a watch expression in the selected frame (wired to
    // UCDebugManager::EvaluateWatch).
    std::function<EvaluationResult(const std::string& expression)> onEvaluateWatch;
    // The watch list was changed by the user (added, edited, removed): the
    // app saves it with the project.
    std::function<void(const std::vector<std::string>&)> onWatchesChanged;
    // Ask the user for an expression (title, initial text); "" = cancelled.
    std::function<std::string(const std::string& title, const std::string& initial)> onAskExpression;
    // The registers of the selected frame (wired to UCDebugManager::GetRegisters).
    std::function<std::vector<Register>()> onFetchRegisters;

private:
    void BuildUI(const std::string& iconsDir);
    void UpdateButtons();
    // The debug view's colours on a tree: its header band and its columns'
    // text (afterTheme of every tree).
    void ApplyColorsTo(UltraCanvasColumnsTreeView& tree);
    // The rows' colours that came from `before` (muted frames, headings,
    // changed and failed values) in the current colours.
    void RecolourRows(const UCDebugViewColors& before);

    // One entry in the per-frame variable tree cache. Owns its children so the
    // raw VarNode* stored in nodeToVar_ stays valid as children are appended.
    struct VarNode {
        Variable var;
        std::string path;        // watches: expression + "/" + child names
        bool expanded = false;   // user-expanded in the tree?
        bool loaded   = false;   // children already fetched from GDB this stop?
        std::vector<std::unique_ptr<VarNode>> children;
    };

    // A tree that shows VarNodes (Variables, Watches): the widget and the map
    // from its row ids to the cached nodes behind them.
    struct VarTree {
        std::shared_ptr<UCVariablesTreeView> view;
        std::unordered_map<std::string, VarNode*> nodeToVar;
        std::string idPrefix;    // row ids: idPrefix + counter
        int seq = 0;
        void Reset() { nodeToVar.clear(); seq = 0; }
    };

    // Rebuild the variables tree widget from frameVars_[currentFrame_], honoring
    // each node's cached expanded/loaded state.
    void RenderCurrentFrame();
    // Render the current frame's top-level variables as Current Line / Block /
    // Function group sections. Returns false if scope info is unavailable, so the
    // caller falls back to the flat layout. Assumes the tree root is already set.
    bool RenderGroupedFrame(std::vector<std::unique_ptr<VarNode>>& roots);
    // Recursively add a VarNode (and, if expanded+loaded, its children) to the
    // tree under parentId; collapsed-but-expandable nodes get a placeholder.
    // rowId: the row's id (default: the tree's prefix and a counter).
    std::string AddVarNodeRecursive(VarTree& t, const std::string& parentId, VarNode* n,
                                    const std::string& rowId = "");
    // Tree expand/collapse handlers that keep the cache in sync + lazily load.
    void OnVariableNodeExpanded(VarTree& t, TreeNode* node);
    void OnVariableNodeCollapsed(VarTree& t, TreeNode* node);

    // Watches: evaluate every expression in the selected frame, then redraw.
    void RefreshWatches();
    void RenderWatches();
    // Re-open the children of a watch the user had expanded before.
    void RestoreWatchExpansion(VarNode* n);
    void AskAddWatch();
    void EditWatch(size_t index);
    void RemoveWatch(size_t index);
    void WatchesChanged();          // tab title, re-evaluate, tell the app
    int  WatchIndexOf(const TreeNode* node) const;   // row -> watch, or -1
    // Registers: fetch the selected frame's registers and redraw.
    void RefreshRegisters();

    std::shared_ptr<UltraCanvasToolbar>   toolbar_;
    std::shared_ptr<UltraCanvasButton>    btnStop_;
    std::shared_ptr<UltraCanvasButton>    btnContinue_;
    std::shared_ptr<UltraCanvasButton>    btnPause_;
    std::shared_ptr<UltraCanvasButton>    btnStepOver_;
    std::shared_ptr<UltraCanvasButton>    btnStepInto_;
    std::shared_ptr<UltraCanvasButton>    btnStepOut_;

    std::shared_ptr<UltraCanvasSplitPane>        split_;
    std::shared_ptr<UCFramesTreeView>            callStackTree_;
    std::shared_ptr<UCVariablesTreeView>  variablesTree_;
    std::shared_ptr<UCVariablesTreeView>  watchesTree_;
    std::shared_ptr<UCVariablesTreeView>  registersTree_;
    std::shared_ptr<UltraCanvasTabbedContainer> dataTabs_;
    int watchesTab_ = -1, registersTab_ = -1;

    std::vector<StackFrame> frames_;
    UCDebugViewColors colors_ = UCDebugViewColors::FromTheme(UltraCanvasTheme::Current());
    DebugSessionState state_ = DebugSessionState::Inactive;
    bool suppressFrameCallback_ = false;  // guard programmatic selection

    // Per-frame variables cache (valid for the duration of one stop).
    std::unordered_map<int, std::vector<std::unique_ptr<VarNode>>> frameVars_;  // frame level -> roots
    VarTree varsTree_;                      // Variables tab
    VarTree watchTree_;                     // Watches tab
    int currentFrame_ = 0;
    bool suppressVarCallback_ = false;      // guard programmatic expand during render
    VariableGroupingMode groupingMode_ = VariableGroupingMode::Flat;

    // Watches: the expressions, and their values in the selected frame.
    std::vector<std::string> watchExprs_;
    std::vector<std::unique_ptr<VarNode>> watchRoots_;      // one per expression
    std::vector<std::string> watchErrors_;                  // "" = evaluated fine
    std::set<std::string> expandedWatchPaths_;              // re-opened after a step

    // Values at frame 0, this stop and the one before, to mark what changed.
    std::unordered_map<std::string, std::string> watchNow_, watchBefore_;
    std::unordered_map<std::string, std::string> regsNow_, regsBefore_;
    bool registersStale_ = true;            // fetched only when the tab shows
    bool registersSeen_ = false;            // the tab has been opened: track frame 0
    std::map<std::string, bool> regGroupOpen_;
};

} // namespace CoderBox
} // namespace UltraCanvas
