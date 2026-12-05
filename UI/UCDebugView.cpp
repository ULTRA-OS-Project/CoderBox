// UI/UCDebugView.cpp
#include "UCDebugView.h"
#include "UCMarkupText.h"
#include <set>
#include <unordered_map>
#include <cctype>

namespace UltraCanvas {
namespace CoderBox {

namespace {
// Function name for the call stack, short enough to read at a glance:
//   - template arguments collapse to "<…>" ("std::sort<…>"),
//   - a lambda reads "lambda" (or "sortOrders::lambda" when GDB names the
//     enclosing function),
//   - glibc's internal "__GI_" alias prefix is dropped ("__GI_raise" -> "raise").
// The full name stays available in the status bar when the frame is selected.
std::string ShortFunctionName(const std::string& full) {
    if (full.empty()) return "??";
    std::string name = full;
    if (name.rfind("__GI_", 0) == 0) name = name.substr(5);
    if (name == "operator()") return "lambda";

    // "outer(int)::{lambda(int)#1}::operator()" / "outer(int)::<lambda(int)>"
    for (const char* marker : {"::{lambda(", "::<lambda("}) {
        const size_t at = name.find(marker);
        if (at == std::string::npos) continue;
        std::string outer = name.substr(0, at);
        if (!outer.empty() && outer.back() == ')') {      // drop its parameter list
            int depth = 0;
            for (size_t i = outer.size(); i-- > 0;) {
                if (outer[i] == ')') ++depth;
                else if (outer[i] == '(' && --depth == 0) { outer.erase(i); break; }
            }
        }
        name = outer + "::lambda";
        break;
    }

    // Collapse every outermost <...> to "<…>"; the '<' / '>' of an operator
    // name (operator<, operator<<, operator->) are part of the name.
    std::string out;
    int depth = 0;
    for (size_t i = 0; i < name.size(); ++i) {
        if (depth == 0 && name.compare(i, 8, "operator") == 0) {
            out += "operator";
            i += 8;
            if (name.compare(i, 2, "()") == 0 || name.compare(i, 2, "[]") == 0) {
                out += name.substr(i, 2);
                i += 1;
                continue;
            }
            while (i < name.size() && std::string("<>=!+-*/%&|^~").find(name[i]) != std::string::npos)
                out += name[i++];
            --i;
            continue;
        }
        const char c = name[i];
        if (c == '<') { if (depth++ == 0) out += "<…>"; continue; }
        if (c == '>' && depth > 0) { --depth; continue; }
        if (depth == 0) out += c;
    }
    return out;
}

// "cheaper(a, b)" - the short name with the argument summary GDB gave.
std::string FrameFunctionText(const StackFrame& f) {
    std::string args = f.args;
    if (args.size() > 40) args = args.substr(0, 39) + "…";
    return ShortFunctionName(f.functionName) + "(" + args + ")";
}

// "main.cpp:12"; the library ("libc.so.6") for a frame without source.
std::string FrameLocationText(const StackFrame& f) {
    if (f.location.IsValid()) return f.location.ToShortString();
    if (!f.moduleName.empty()) {
        const size_t slash = f.moduleName.find_last_of("/\\");
        return slash == std::string::npos ? f.moduleName : f.moduleName.substr(slash + 1);
    }
    return "";
}

// Collect C-identifier tokens from a source line (skip numbers). Used to detect
// which in-scope variables are *referenced* on the current line.
void ExtractIdentifiers(const std::string& text, std::set<std::string>& out) {
    std::string cur;
    auto flush = [&]() {
        if (!cur.empty() && !std::isdigit((unsigned char)cur[0])) out.insert(cur);
        cur.clear();
    };
    for (char c : text) {
        if (std::isalnum((unsigned char)c) || c == '_') cur += c;
        else flush();
    }
    flush();
}
} // namespace

// ===== UCVariablesTreeView =====

void UCVariablesTreeView::Render(IRenderContext* ctx, const Rect2Df& dirtyRect) {
    FitColumns(ctx);
    UltraCanvasColumnsTreeView::Render(ctx, dirtyRect);
}

void UCVariablesTreeView::FitColumns(IRenderContext* ctx) {
    if (!ctx || GetDisplayMode() != TreeDisplayMode::Columns || !GetRootNode()) return;

    std::vector<TreeViewColumn> cols = GetColumns();
    int nameIdx = -1, typeIdx = -1, valueIdx = -1;
    for (int i = 0; i < (int)cols.size(); ++i) {
        if (cols[i].id == "name")  nameIdx = i;
        if (cols[i].id == "type")  typeIdx = i;
        if (cols[i].id == "value") valueIdx = i;
    }
    if (nameIdx < 0 || typeIdx < 0 || valueIdx < 0) return;

    // A boundary drag changes a width this view set: from then on the user's
    // widths stand.
    if (fittedName_ > 0 &&
        (cols[nameIdx].width != fittedName_ || cols[typeIdx].width != fittedType_)) {
        userSized_ = true;
    }
    if (userSized_) return;

    const Rect2Di cr = GetLocalContentRect();
    const int rowWidth = cr.width - GetVerticalScrollbarWidth() - 2;
    if (rowWidth <= 0) return;

    // The rows that are showing, in the order the tree draws them, with the
    // offset of each name from the row's left edge (indent, expander, padding).
    struct Row { const TreeNode* node; int offset; };
    std::vector<Row> rows;
    std::function<void(const TreeNode*, int)> walk = [&](const TreeNode* n, int level) {
        if (!n || !n->data.visible) return;
        const int offset = level * GetIndentSize()
                         + ((GetShowExpandButtons() && n->HasChildren()) ? 16 : 0)
                         + GetTextPadding();
        rows.push_back({n, offset});
        if (n->IsExpanded())
            for (const auto& c : n->children) walk(c.get(), level + 1);
    };
    walk(GetRootNode(), 0);

    // Re-measure only when the names, types or width have changed.
    size_t sig = std::hash<int>{}(rowWidth);
    for (const Row& r : rows) {
        const TreeCellData* type = r.node->data.GetCell("type");
        sig = sig * 31 + std::hash<std::string>{}(r.node->data.text) + r.offset;
        if (type) sig = sig * 31 + std::hash<std::string>{}(type->text);
    }
    if (sig == fitSignature_) return;
    fitSignature_ = sig;

    ctx->PushState();
    ctx->SetFontSize(12);                     // the size the columns are drawn in
    const int pad = 10;                       // room after the text
    int nameNeed = ctx->GetTextLineWidth(cols[nameIdx].title) + GetTextPadding() + pad;
    int typeNeed = ctx->GetTextLineWidth(cols[typeIdx].title) + pad;
    for (const Row& r : rows) {
        nameNeed = std::max(nameNeed, r.offset + ctx->GetTextLineWidth(UnescapeMarkup(r.node->data.text)) + pad);
        if (const TreeCellData* type = r.node->data.GetCell("type"))
            typeNeed = std::max(typeNeed, ctx->GetTextLineWidth(UnescapeMarkup(type->text)) + pad);
    }
    ctx->PopState();

    // Value keeps at least a third of the row; Type at most a quarter; Name
    // shows in full unless that would eat into Value's third.
    const int gaps     = 2 * GetColumnStyle().columnGap;
    const int avail    = std::max(0, rowWidth - GetTextPadding() - gaps);
    const int valueMin = avail / 3;
    const int typeW    = std::max(24, std::min(typeNeed, avail / 4));
    const int nameW    = std::max(24, std::min(nameNeed, avail - typeW - valueMin));

    cols[nameIdx].width  = nameW;
    cols[typeIdx].width  = typeW;
    cols[valueIdx].width = 0;                 // flexible: everything that is left
    cols[valueIdx].flexWeight = 1.0f;
    fittedName_ = nameW;
    fittedType_ = typeW;
    SetColumns(std::move(cols));
}

// ===== UCFramesTreeView =====

void UCFramesTreeView::Render(IRenderContext* ctx, const Rect2Df& dirtyRect) {
    FitColumns(ctx);
    UltraCanvasColumnsTreeView::Render(ctx, dirtyRect);
}

void UCFramesTreeView::FitColumns(IRenderContext* ctx) {
    if (!ctx || !GetRootNode()) return;
    std::vector<TreeViewColumn> cols = GetColumns();
    int locIdx = -1;
    for (int i = 0; i < (int)cols.size(); ++i)
        if (cols[i].id == "location") locIdx = i;
    if (locIdx < 0) return;

    if (fittedLocation_ > 0 && cols[locIdx].width != fittedLocation_) userSized_ = true;
    if (userSized_) return;

    const Rect2Di cr = GetLocalContentRect();
    const int rowWidth = cr.width - GetVerticalScrollbarWidth() - 2;
    if (rowWidth <= 0) return;

    std::vector<const TreeNode*> rows;
    std::function<void(const TreeNode*)> walk = [&](const TreeNode* n) {
        if (!n || !n->data.visible) return;
        rows.push_back(n);
        if (n->IsExpanded())
            for (const auto& c : n->children) walk(c.get());
    };
    walk(GetRootNode());

    size_t sig = std::hash<int>{}(rowWidth);
    for (const TreeNode* n : rows)
        if (const TreeCellData* loc = n->data.GetCell("location"))
            sig = sig * 31 + std::hash<std::string>{}(loc->text);
    if (sig == fitSignature_) return;
    fitSignature_ = sig;

    ctx->PushState();
    ctx->SetFontSize(12);
    const int pad = 10;
    // Locations of the user's own frames (default colour) always fit, up to
    // 45% of the row; library locations (greyed) may be cut short past 35%.
    int need = ctx->GetTextLineWidth(cols[locIdx].title) + pad;
    int needUser = need;
    for (const TreeNode* n : rows)
        if (const TreeCellData* loc = n->data.GetCell("location")) {
            const int w = ctx->GetTextLineWidth(UnescapeMarkup(loc->text)) + pad;
            need = std::max(need, w);
            if (loc->textColor == Colors::Transparent) needUser = std::max(needUser, w);
        }
    ctx->PopState();

    const int avail = std::max(0, rowWidth - GetTextPadding() - GetColumnStyle().columnGap);
    const int locW  = std::max({40, std::min(need, avail * 35 / 100),
                                    std::min(needUser, avail * 45 / 100)});
    for (auto& c : cols) { if (c.width <= 0) c.flexWeight = 1.0f; }
    cols[locIdx].width = locW;
    fittedLocation_ = locW;
    SetColumns(std::move(cols));
}

// ===== UCDebugView =====

UCDebugView::UCDebugView(const std::string& id)
    : UltraCanvasContainer(id) {}

void UCDebugView::Initialize(const std::string& iconsDir, const UCDebugViewColors& colors) {
    colors_ = colors;
    BuildUI(iconsDir);
}

void UCDebugView::BuildUI(const std::string& iconsDir) {
    using namespace CSSLayout;

    layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    SetBackgroundColor(colors_.background);

    auto icon = [&](const char* file) -> std::string {
        return iconsDir.empty() ? std::string() : (iconsDir + file);
    };

    // ----- Toolbar (top, fixed height) -----
    toolbar_ = std::make_shared<UltraCanvasToolbar>("debug_toolbar");
    btnStop_     = toolbar_->AddButton("dbg_stop",      "Stop (Ctrl-F2)",      icon("stop.svg"),                          [this] { if (onStop)     onStop(); });
    btnContinue_ = toolbar_->AddButton("dbg_continue",  "Continue (F9)",  icon("run.svg"),    [this] { if (onContinue) onContinue(); });
    // Stop and Continue are drawn in colour (red, blue): show them as they are.
    if (btnStop_)     btnStop_->SetUseIconAsMask(false);
    if (btnContinue_) btnContinue_->SetUseIconAsMask(false);
    btnPause_    = toolbar_->AddButton("dbg_pause",     "Pause",     icon("pause.svg"),  [this] { if (onPause)    onPause(); });
    toolbar_->AddSeparator();
    btnStepOver_ = toolbar_->AddButton("dbg_step_over", "Step Over (F8)", icon("arrow-right-to-line.svg"), [this] { if (onStepOver) onStepOver(); });
    btnStepInto_ = toolbar_->AddButton("dbg_step_into", "Step Into (F7)", icon("arrow-down-from-line.svg"),  [this] { if (onStepInto) onStepInto(); });
    btnStepOut_  = toolbar_->AddButton("dbg_step_out",  "Step Out (Shift-F7)",  icon("arrow-up-to-line.svg"),    [this] { if (onStepOut)  onStepOut(); });
    toolbar_->layoutItem.SetFlexGrow(0).SetFlexShrink(0).SetAlignSelf(AlignSelf::Stretch);
    AddChild(toolbar_);

    // ----- Horizontal split: call stack (left) | variables (right) -----
    split_ = std::make_shared<UltraCanvasSplitPane>("debug_split", SplitOrientation::Horizontal);
    split_->layoutItem.SetFlexGrow(1).SetFlexShrink(1).SetAlignSelf(AlignSelf::Stretch);
    auto leftPane  = split_->AddPane(0.25);
    auto rightPane = split_->AddPane(0.75);
    split_->SetPaneMinSize(0, 120);
    split_->SetPaneMinSize(1, 150);

    // Call stack tree - Function | Location columns.
    callStackTree_ = std::make_shared<UCFramesTreeView>("callstack_tree");
    callStackTree_->SetBackgroundColor(colors_.background);
    callStackTree_->SetTextColor(colors_.text);
    callStackTree_->SetSelectionColor(colors_.selection);
    callStackTree_->SetHoverColor(colors_.hover);
    callStackTree_->SetSelectionMode(TreeSelectionMode::Single);
    callStackTree_->SetColumns({
        { "function", "Function", 0,  0, 1.0f, TextAlignment::Left, colors_.text,     Colors::Transparent, 0, /*isTreeColumn*/true  },
        { "location", "Location", 96, 0, 1.0f, TextAlignment::Left, colors_.typeText, Colors::Transparent, 0, false },
    });
    callStackTree_->SetShowColumnHeader(true);
    {
        TreeColumnStyle fs = callStackTree_->GetColumnStyle();
        fs.headerBackground  = colors_.headerBackground;
        fs.headerTextColor   = colors_.headerText;
        fs.headerBorderColor = colors_.headerBorder;
        callStackTree_->SetColumnStyle(fs);
    }
    callStackTree_->SetShowFirstChildOnExpand(false);
    callStackTree_->SetRootNode(TreeNodeData("__stack__", "Frames"));
    callStackTree_->onNodeSelected = [this](TreeNode* node) {
        if (suppressFrameCallback_ || !node) return;
        // "frame_<i>" is a frame; "group_<i>" a folded run of library frames,
        // which stands for frame i (the one the user's code called).
        const std::string& id = node->data.nodeId;
        size_t prefix = 0;
        if (id.rfind("frame_", 0) == 0) prefix = 6;
        else if (id.rfind("group_", 0) == 0) prefix = 6;
        if (prefix == 0) return;
        int idx = std::atoi(id.c_str() + prefix);
        if (idx >= 0 && idx < (int)frames_.size() && onFrameSelected) {
            onFrameSelected(frames_[idx].level);
        }
    };
    leftPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    callStackTree_->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    leftPane->AddChild(callStackTree_);

    // Variables tree — columnar Name / Type / Value layout (Columns is the default).
    variablesTree_ = std::make_shared<UCVariablesTreeView>("variables_tree");
    variablesTree_->SetBackgroundColor(colors_.background);
    variablesTree_->SetTextColor(colors_.text);
    variablesTree_->SetSelectionColor(colors_.selection);
    variablesTree_->SetHoverColor(colors_.hover);
    variablesTree_->SetSelectionMode(TreeSelectionMode::Single);
    // Name / Type / Value columns. UCVariablesTreeView fits Name and Type to
    // their contents before painting and gives Value the rest; these are the
    // starting widths. Users can drag the boundaries to resize.
    const int typePad = (colors_.typeBackground.a != 0) ? 4 : 0;
    variablesTree_->SetColumns({
        { "name",  "Name",  0,   0,  2.0f, TextAlignment::Left, colors_.text,     Colors::Transparent,     0,       /*isTreeColumn*/true  },
        { "type",  "Type",  128, 0,  1.0f, TextAlignment::Left, colors_.typeText, colors_.typeBackground, typePad, false },
        { "value", "Value", 0,   48, 1.0f, TextAlignment::Left, colors_.text,     Colors::Transparent,     0,       false },
    });
    variablesTree_->SetShowColumnHeader(true);
    TreeColumnStyle colStyle = variablesTree_->GetColumnStyle();
    colStyle.headerBackground  = colors_.headerBackground;
    colStyle.headerTextColor   = colors_.headerText;
    colStyle.headerBorderColor = colors_.headerBorder;
    variablesTree_->SetColumnStyle(colStyle);
    // Expansion is strictly user-driven: don't auto-open the first child, or
    // expanding one struct would cascade a fetch into its first field.
    variablesTree_->SetShowFirstChildOnExpand(false);
    variablesTree_->onNodeExpanded  = [this](TreeNode* node) { OnVariableNodeExpanded(node); };
    variablesTree_->onNodeCollapsed = [this](TreeNode* node) { OnVariableNodeCollapsed(node); };
    variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));
    rightPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    variablesTree_->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    rightPane->AddChild(variablesTree_);

    AddChild(split_);

    UpdateButtons();
}

void UCDebugView::SetCallStack(const std::vector<StackFrame>& frames) {
    frames_ = frames;
    if (!callStackTree_) return;

    suppressFrameCallback_ = true;
    callStackTree_->SetRootNode(TreeNodeData("__stack__", "Frames"));

    const int n = (int)frames_.size();
    std::vector<bool> user(n);
    bool anyUser = false;
    for (int i = 0; i < n; ++i) {
        user[i] = isUserFrame ? isUserFrame(frames_[i]) : frames_[i].HasSource();
        anyUser = anyUser || user[i];
    }

    auto frameRow = [&](int i) {
        TreeNodeData d("frame_" + std::to_string(i), EscapeMarkup(FrameFunctionText(frames_[i])));
        const Color muted = colors_.mutedText;
        if (!user[i]) d.textColor = muted;
        d.SetCell("location", EscapeMarkup(FrameLocationText(frames_[i])),
                  user[i] ? Colors::Transparent : muted);
        return d;
    };

    std::string groupOfFrame0;
    for (int i = 0; i < n;) {
        // A run of library frames is folded when there are two or more of them
        // and some of the stack is the user's code (else nothing would be left).
        int end = i;
        if (!user[i]) while (end + 1 < n && !user[end + 1]) ++end;
        if (anyUser && end > i) {
            // Named after its outermost frame: the call the user's code made.
            const std::string gid = "group_" + std::to_string(end);
            TreeNodeData g(gid, EscapeMarkup(ShortFunctionName(frames_[end].functionName)));
            g.textColor = colors_.mutedText;
            g.SetCell("location", std::to_string(end - i + 1) + " library frames", colors_.mutedText);
            callStackTree_->AddNode("__stack__", g);
            for (int k = i; k <= end; ++k) callStackTree_->AddNode(gid, frameRow(k));
            if (i == 0) groupOfFrame0 = gid;
            i = end + 1;
        } else {
            callStackTree_->AddNode("__stack__", frameRow(i));
            ++i;
        }
    }

    if (auto* root = callStackTree_->GetRootNode()) callStackTree_->ExpandNode(root);
    // Frame 0 is the selected frame: open its group so the row shows.
    if (!groupOfFrame0.empty())
        if (auto* g = callStackTree_->FindNode(groupOfFrame0)) callStackTree_->ExpandNode(g);
    if (auto* first = callStackTree_->FindNode("frame_0")) {
        callStackTree_->SelectNode(first, false);
    }
    suppressFrameCallback_ = false;
}

std::string UCDebugView::AddVarNodeRecursive(const std::string& parentId, VarNode* n) {
    const std::string id = "var#" + std::to_string(varNodeSeq_++);
    // Compose the row for the active display mode. Columns feeds the separate
    // Name / Type / Value columns; Classic has no columns, so fold the value into
    // the displayed name ("name = value").
    std::string vTypeText = n->var.type;
    std::string vValueText = n->var.value;
    std::string vNameText = n->var.name;

    const bool classic = variablesTree_ &&
        variablesTree_->GetDisplayMode() == TreeDisplayMode::Classic;

    // Node text (and every column cell) is rendered as pango markup, so escape the
    // dynamic parts before embedding — otherwise a '&' (references), '<'/'>'
    // (templates, "<optimized out>") aborts the markup parse and blanks the row.
    const std::string nameE = EscapeMarkup(vNameText);
    const std::string valE  = EscapeMarkup(vValueText);
    const std::string typeE = EscapeMarkup(vTypeText);

    TreeNodeData d(id, nameE);
    if (classic) {
        // Always show name (+type); fold in "= value" only when there is a scalar
        // value, so compound vars like `a` still render as "a (ACls&)".
        std::string t = "<span color='#ffff80'>" + nameE + "</span>";
        if (!valE.empty())  t += " = <span color='#ffffff'>" + valE + "</span>";
        if (!typeE.empty()) t += " (" + typeE + ")";
        d.text = t;
    } else {
        d.SetCell("type",  typeE);
        d.SetCell("value", valE);
    }
    variablesTree_->AddNode(parentId, d);
    nodeToVar_[id] = n;

    if (n->var.hasChildren) {
        if (n->expanded && n->loaded) {
            // Restore a previously-expanded subtree from cache (no GDB calls).
            for (auto& c : n->children) AddVarNodeRecursive(id, c.get());
            if (auto* tn = variablesTree_->FindNode(id)) variablesTree_->ExpandNode(tn);
        } else {
            // Placeholder gives the collapsed node its disclosure triangle; it is
            // swapped for real children on first expand.
            variablesTree_->AddNode(id, TreeNodeData(id + "::__loading__", "…"));
        }
    }
    return id;
}

void UCDebugView::RenderCurrentFrame() {
    if (!variablesTree_) return;

    suppressVarCallback_ = true;   // ExpandNode() below must not re-trigger loads
    nodeToVar_.clear();
    varNodeSeq_ = 0;

    variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));
    auto& roots = frameVars_[currentFrame_];

    // Groups mode partitions the top-level variables into sections; it falls back
    // to the flat layout when the backend can't supply lexical-scope info.
    bool grouped = (groupingMode_ == VariableGroupingMode::Groups) &&
                   RenderGroupedFrame(roots);
    if (!grouped) {
        for (auto& n : roots) AddVarNodeRecursive("__vars__", n.get());
    }

    // Initial one-level expansion: reveal the variable rows themselves.
    if (auto* root = variablesTree_->FindNode("__vars__")) variablesTree_->ExpandNode(root);
    suppressVarCallback_ = false;
}

const StackFrame* UCDebugView::FindFrame(int level) const {
    for (const auto& f : frames_) {
        if (f.level == level) return &f;
    }
    return nullptr;
}

bool UCDebugView::RenderGroupedFrame(std::vector<std::unique_ptr<VarNode>>& roots) {
    std::vector<VariableScopeInfo> scopes =
        onFetchVariableScopes ? onFetchVariableScopes()
                              : std::vector<VariableScopeInfo>{};
    if (scopes.empty()) return false;   // no backend support -> flat fallback

    std::unordered_map<std::string, const VariableScopeInfo*> byName;
    for (const auto& s : scopes) byName[s.name] = &s;

    // Current line number + the identifiers referenced on it (for "used on line").
    int curLine = 0;
    std::string file;
    if (const StackFrame* f = FindFrame(currentFrame_)) {
        curLine = f->location.line;
        file = f->location.filePath;
    }
    std::set<std::string> lineIdents;
    if (onFetchLineText && curLine > 0 && !file.empty()) {
        ExtractIdentifiers(onFetchLineText(file, curLine), lineIdents);
    }

    // Assign each top-level variable to its most-specific bucket (line -> block ->
    // function). A variable missing from the scope map defaults to function scope.
    std::vector<VarNode*> lineVars, blockVars, funcVars;
    for (auto& n : roots) {
        const std::string& nm = n->var.name;
        auto it = byName.find(nm);
        const bool nested   = (it != byName.end()) && it->second->nestedBlock;
        const int  declLine = (it != byName.end()) ? it->second->declLine : 0;
        const bool onLine   = (declLine == curLine && curLine > 0) ||
                              lineIdents.count(nm) > 0;
        if (onLine)      lineVars.push_back(n.get());
        else if (nested) blockVars.push_back(n.get());
        else             funcVars.push_back(n.get());
    }

    auto addGroup = [&](const char* id, const std::string& title,
                        std::vector<VarNode*>& vars) {
        if (vars.empty()) return;   // hide empty sections to reduce clutter
        TreeNodeData g(id, title);
        g.textColor = colors_.groupText;
        variablesTree_->AddNode("__vars__", g);
        for (VarNode* n : vars) AddVarNodeRecursive(id, n);
        if (auto* gn = variablesTree_->FindNode(id)) variablesTree_->ExpandNode(gn);
    };

    addGroup("__grp_line__",  "Current Line",     lineVars);
    addGroup("__grp_block__", "Current Block",    blockVars);
    addGroup("__grp_func__",  "Current Function", funcVars);
    return true;
}

void UCDebugView::ShowFrame(int frameLevel) {
    if (!variablesTree_) return;
    currentFrame_ = frameLevel;

    // Build this frame's top-level variables on first visit; revisits reuse the
    // cached tree (and its expansion state).
    if (frameVars_.find(frameLevel) == frameVars_.end()) {
        std::vector<Variable> top = onFetchFrameVariables ? onFetchFrameVariables(frameLevel)
                                                          : std::vector<Variable>{};
        auto& roots = frameVars_[frameLevel];
        for (const auto& v : top) {
            auto n = std::make_unique<VarNode>();
            n->var = v;
            roots.push_back(std::move(n));
        }
    }
    RenderCurrentFrame();
}

void UCDebugView::SetVariablesDisplayMode(TreeDisplayMode mode) {
    if (!variablesTree_) return;
    if (variablesTree_->GetDisplayMode() == mode) return;
    variablesTree_->SetDisplayMode(mode);
    // Row text is composed per-mode in AddVarNodeRecursive, so rebuild the current
    // frame's rows (expansion state is restored from cache) to reflect the switch.
    RenderCurrentFrame();
}

TreeDisplayMode UCDebugView::GetVariablesDisplayMode() const {
    return variablesTree_ ? variablesTree_->GetDisplayMode() : TreeDisplayMode::Columns;
}

void UCDebugView::SetVariablesGroupingMode(VariableGroupingMode mode) {
    if (groupingMode_ == mode) return;
    groupingMode_ = mode;
    // Rebuild the current frame's rows in the new layout (cached expansion state
    // is restored). No-op visually when not currently stopped at a frame.
    RenderCurrentFrame();
}

void UCDebugView::ResetVariables() {
    frameVars_.clear();
    nodeToVar_.clear();
    varNodeSeq_ = 0;
    currentFrame_ = 0;
    if (variablesTree_) variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));
}

void UCDebugView::OnVariableNodeExpanded(TreeNode* node) {
    if (suppressVarCallback_ || !node) return;
    auto it = nodeToVar_.find(node->data.nodeId);
    if (it == nodeToVar_.end()) return;                // group root / not a var
    VarNode* n = it->second;
    if (!n->var.hasChildren) return;
    n->expanded = true;

    const std::string id = node->data.nodeId;
    // If the placeholder is gone, the real children are already present (this is
    // a collapse -> re-expand); the tree shows them, nothing to rebuild.
    if (!node->FindChild(id + "::__loading__")) return;

    if (!n->loaded) {
        std::vector<Variable> kids = (onExpandVariable && n->var.variablesReference > 0)
                                     ? onExpandVariable(n->var.variablesReference)
                                     : std::vector<Variable>{};
        n->children.clear();
        for (const auto& k : kids) {
            auto c = std::make_unique<VarNode>();
            c->var = k;
            n->children.push_back(std::move(c));
        }
        n->loaded = true;
    }

    // Add real children first, then drop the placeholder, so the node stays
    // Expanded throughout (never momentarily childless). Programmatic adds are
    // suppressed so nested ExpandNode() calls don't re-enter this handler.
    suppressVarCallback_ = true;
    for (auto& c : n->children) AddVarNodeRecursive(id, c.get());
    node->RemoveChild(id + "::__loading__");
    suppressVarCallback_ = false;
}

void UCDebugView::OnVariableNodeCollapsed(TreeNode* node) {
    if (suppressVarCallback_ || !node) return;
    auto it = nodeToVar_.find(node->data.nodeId);
    if (it != nodeToVar_.end()) it->second->expanded = false;
}

void UCDebugView::Clear() {
    frames_.clear();
    frameVars_.clear();
    nodeToVar_.clear();
    varNodeSeq_ = 0;
    currentFrame_ = 0;
    if (callStackTree_) callStackTree_->SetRootNode(TreeNodeData("__stack__", "Frames"));
    if (variablesTree_) variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));
}

void UCDebugView::SetState(DebugSessionState state) {
    state_ = state;
    UpdateButtons();
}

void UCDebugView::UpdateButtons() {
    const bool running = (state_ == DebugSessionState::Running);
    const bool paused  = (state_ == DebugSessionState::Paused ||
                          state_ == DebugSessionState::Stepping);
    const bool active  = running || paused ||
                         state_ == DebugSessionState::Starting ||
                         state_ == DebugSessionState::Stopping;

    auto enable = [](const std::shared_ptr<UltraCanvasButton>& b, bool e) {
        if (b) b->SetDisabled(!e);
    };
    enable(btnStop_,     active);
    enable(btnContinue_, paused);
    enable(btnPause_,    running);
    enable(btnStepOver_, paused);
    enable(btnStepInto_, paused);
    enable(btnStepOut_,  paused);
}

} // namespace CoderBox
} // namespace UltraCanvas
