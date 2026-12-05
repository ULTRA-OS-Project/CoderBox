// UI/UCDebugView.cpp
#include "UCDebugView.h"
#include "UCMarkupText.h"
#include "UCCoderBoxTheme.h"
#include "UltraCanvasApplication.h"
#include <regex>
#include <algorithm>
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
// Which group of the Registers tab a register belongs in: "grp_ptr"
// (instruction, stack and frame pointers, flags), "grp_gen" (general
// purpose), "grp_seg" (segment), or "" (not shown: vector, floating-point,
// mask and other special registers).
std::string RegisterGroup(const std::string& name) {
    static const std::set<std::string> ptr = {
        "rip", "eip", "pc", "rsp", "esp", "sp", "rbp", "ebp", "fp", "eflags", "cpsr" };
    static const std::set<std::string> seg = {
        "cs", "ss", "ds", "es", "fs", "gs", "fs_base", "gs_base" };
    static const std::regex gen("^(r[abcd]x|r[sd]i|r[0-9]+|e[abcd]x|e[sd]i|x[0-9]+|lr)$");
    if (ptr.count(name)) return "grp_ptr";
    if (seg.count(name)) return "grp_seg";
    if (std::regex_match(name, gen)) return "grp_gen";
    return "";
}

// The order the pointers group lists its registers in.
int PointerOrder(const std::string& name) {
    static const char* order[] = { "rip", "eip", "pc", "rsp", "esp", "sp",
                                   "rbp", "ebp", "fp", "eflags", "cpsr" };
    for (int i = 0; i < (int)(sizeof(order) / sizeof(order[0])); ++i)
        if (name == order[i]) return i;
    return 99;
}

bool ParseRegisterValue(const std::string& text, unsigned long long& out) {
    if (text.empty()) return false;
    try {
        size_t used = 0;
        out = std::stoull(text, &used, 0);
        return used == text.size();
    } catch (...) { return false; }
}

// The flags set in an x86 eflags / ARM cpsr value: "PF IF", "N Z".
std::string DecodeFlags(const std::string& name, unsigned long long v) {
    std::string out;
    auto add = [&](bool on, const char* flag) {
        if (!on) return;
        if (!out.empty()) out += ' ';
        out += flag;
    };
    if (name == "cpsr") {
        add(v & (1ull << 31), "N"); add(v & (1ull << 30), "Z");
        add(v & (1ull << 29), "C"); add(v & (1ull << 28), "V");
    } else {
        add(v & 0x001, "CF"); add(v & 0x004, "PF"); add(v & 0x010, "AF");
        add(v & 0x040, "ZF"); add(v & 0x080, "SF"); add(v & 0x100, "TF");
        add(v & 0x200, "IF"); add(v & 0x400, "DF"); add(v & 0x800, "OF");
    }
    return out.empty() ? "none set" : out;
}
} // namespace

// ===== UCVariablesTreeView =====

void UCVariablesTreeView::Render(IRenderContext* ctx, const Rect2Df& dirtyRect) {
    FitColumns(ctx);
    UltraCanvasColumnsTreeView::Render(ctx, dirtyRect);
}

bool UCVariablesTreeView::OnEvent(const UCEvent& event) {
    // The tree takes the keyboard focus on a click itself; the keys come here.
    if (event.type == UCEventType::KeyDown && onKeyDown && onKeyDown(event)) return true;
    return UltraCanvasColumnsTreeView::OnEvent(event);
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
        nameNeed = std::max(nameNeed, r.offset + ctx->GetTextLineWidth(ShownTreeText(r.node->data.text)) + pad);
        if (const TreeCellData* type = r.node->data.GetCell("type"))
            typeNeed = std::max(typeNeed, ctx->GetTextLineWidth(ShownTreeText(type->text)) + pad);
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
            const int w = ctx->GetTextLineWidth(ShownTreeText(loc->text)) + pad;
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

void UCVariablesTreeView::ApplyTheme(const UltraCanvasTheme& theme) {
    UltraCanvasColumnsTreeView::ApplyTheme(theme);
    if (afterTheme) afterTheme(*this);
}

void UCFramesTreeView::ApplyTheme(const UltraCanvasTheme& theme) {
    UltraCanvasColumnsTreeView::ApplyTheme(theme);
    if (afterTheme) afterTheme(*this);
}

// ===== UCDebugViewColors =====

UCDebugViewColors UCDebugViewColors::FromTheme(const UltraCanvasTheme& theme) {
    const ThemeRoles& r = theme.roles;
    UCDebugViewColors c;
    c.typeText         = theme.Role(Roles::DebugType, r.inkMuted);
    c.typeBackground   = Colors::Transparent;
    c.groupText        = theme.Role(Roles::DebugGroup, r.accent);
    c.headerBackground = theme.Role(Roles::DebugHeader, r.raised);
    c.headerText       = r.ink;
    c.headerBorder     = r.line;
    c.mutedText        = theme.Role(Roles::DebugMuted, r.inkFaint);
    c.changedText      = theme.Role(Roles::DebugChanged,
                                    theme.dark ? Color(255, 166, 87) : Color(194, 65, 12));
    c.errorText        = theme.Role(Roles::DebugError, r.danger);
    return c;
}

// ===== UCDebugView =====

UCDebugView::UCDebugView(const std::string& id)
    : UltraCanvasContainer(id) {}

void UCDebugView::Initialize(const std::string& iconsDir) {
    colors_ = UCDebugViewColors::FromTheme(UltraCanvasTheme::Current());
    BuildUI(iconsDir);
}

void UCDebugView::ApplyColorsTo(UltraCanvasColumnsTreeView& tree) {
    TreeColumnStyle style = tree.GetColumnStyle();
    style.headerBackground  = colors_.headerBackground;
    style.headerTextColor   = colors_.headerText;
    style.headerBorderColor = colors_.headerBorder;
    tree.SetColumnStyle(style);   // from ApplyTheme: the tree keeps following
    // Type and Location in their colour; a column in the tree's own text
    // colour (Transparent: the Registers tree's Value) stays so.
    std::vector<TreeViewColumn> columns = tree.GetColumns();
    bool changed = false;
    for (auto& column : columns) {
        if (column.isTreeColumn || column.textColor == Colors::Transparent) continue;
        if (column.textColor != colors_.typeText) { column.textColor = colors_.typeText; changed = true; }
    }
    if (changed) tree.SetColumns(std::move(columns));
}

void UCDebugView::OnThemeChanged(const UltraCanvasTheme& theme) {
    const UCDebugViewColors before = colors_;
    colors_ = UCDebugViewColors::FromTheme(theme);
    UltraCanvasContainer::OnThemeChanged(theme);   // the trees: the theme, then ApplyColorsTo
    RecolourRows(before);
    RequestRedraw();
}

void UCDebugView::RecolourRows(const UCDebugViewColors& before) {
    const std::pair<Color, Color> swaps[] = {
        { before.mutedText,   colors_.mutedText },
        { before.groupText,   colors_.groupText },
        { before.changedText, colors_.changedText },
        { before.errorText,   colors_.errorText },
        { before.typeText,    colors_.typeText },
    };
    auto recolour = [&](Color& c) {
        if (c == Colors::Transparent) return;
        for (const auto& [from, to] : swaps) {
            if (c == from) { c = to; return; }
        }
    };
    std::function<void(TreeNode*)> walk = [&](TreeNode* node) {
        if (!node) return;
        recolour(node->data.textColor);
        for (auto& [id, cell] : node->data.cells) recolour(cell.textColor);
        for (auto& child : node->children) walk(child.get());
    };
    for (UltraCanvasTreeView* tree : { static_cast<UltraCanvasTreeView*>(callStackTree_.get()),
                                       static_cast<UltraCanvasTreeView*>(variablesTree_.get()),
                                       static_cast<UltraCanvasTreeView*>(watchesTree_.get()),
                                       static_cast<UltraCanvasTreeView*>(registersTree_.get()) }) {
        if (tree) { walk(tree->GetRootNode()); tree->RequestRedraw(); }
    }
}

void UCDebugView::BuildUI(const std::string& iconsDir) {
    using namespace CSSLayout;

    layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);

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
    ApplyCoderBoxToolbarLook(*toolbar_);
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
    ApplyCoderBoxTreeLook(*callStackTree_);
    callStackTree_->SetSelectionMode(TreeSelectionMode::Single);
    callStackTree_->SetColumns({
        { "function", "Function", 0,  0, 1.0f, TextAlignment::Left, Colors::Transparent, Colors::Transparent, 0, /*isTreeColumn*/true  },
        { "location", "Location", 96, 0, 1.0f, TextAlignment::Left, colors_.typeText, Colors::Transparent, 0, false },
    });
    callStackTree_->SetShowColumnHeader(true);
    callStackTree_->afterTheme = [this](UltraCanvasColumnsTreeView& t) { ApplyColorsTo(t); };
    callStackTree_->SetFollowTheme(true);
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
    ApplyCoderBoxTreeLook(*variablesTree_);
    variablesTree_->SetSelectionMode(TreeSelectionMode::Single);
    // Name / Type / Value columns. UCVariablesTreeView fits Name and Type to
    // their contents before painting and gives Value the rest; these are the
    // starting widths. Users can drag the boundaries to resize.
    const int typePad = (colors_.typeBackground.a != 0) ? 4 : 0;
    variablesTree_->SetColumns({
        { "name",  "Name",  0,   0,  2.0f, TextAlignment::Left, Colors::Transparent, Colors::Transparent,  0,       /*isTreeColumn*/true  },
        { "type",  "Type",  128, 0,  1.0f, TextAlignment::Left, colors_.typeText, colors_.typeBackground, typePad, false },
        { "value", "Value", 0,   48, 1.0f, TextAlignment::Left, Colors::Transparent, Colors::Transparent,  0,       false },
    });
    variablesTree_->SetShowColumnHeader(true);
    variablesTree_->afterTheme = [this](UltraCanvasColumnsTreeView& t) { ApplyColorsTo(t); };
    variablesTree_->SetFollowTheme(true);
    // Expansion is strictly user-driven: don't auto-open the first child, or
    // expanding one struct would cascade a fetch into its first field.
    variablesTree_->SetShowFirstChildOnExpand(false);
    variablesTree_->onNodeExpanded  = [this](TreeNode* node) { OnVariableNodeExpanded(varsTree_, node); };
    variablesTree_->onNodeCollapsed = [this](TreeNode* node) { OnVariableNodeCollapsed(varsTree_, node); };
    variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));
    varsTree_.view = variablesTree_;
    varsTree_.idPrefix = "var#";

    // The Watches and Registers trees look like Variables: same colours,
    // header band and column fitting (the columns are always Name-, Type- and
    // Value-like: the first fits its text, the second is capped, the third
    // takes the rest).
    auto makeTree = [&](const char* id, const char* c1, const char* c2, const char* c3,
                        const Color& c2Color) {
        auto t = std::make_shared<UCVariablesTreeView>(id);
        ApplyCoderBoxTreeLook(*t);
        t->SetSelectionMode(TreeSelectionMode::Single);
        t->SetColumns({
            { "name",  c1, 0,   0,  2.0f, TextAlignment::Left, Colors::Transparent, Colors::Transparent, 0, true  },
            { "type",  c2, 128, 0,  1.0f, TextAlignment::Left, c2Color,      Colors::Transparent, 0, false },
            { "value", c3, 0,   48, 1.0f, TextAlignment::Left, Colors::Transparent, Colors::Transparent, 0, false },
        });
        t->SetShowColumnHeader(true);
        t->afterTheme = [this](UltraCanvasColumnsTreeView& tree) { ApplyColorsTo(tree); };
        t->SetFollowTheme(true);
        t->SetShowFirstChildOnExpand(false);
        return t;
    };

    // Watches: Expression | Type | Value. Click "+ Add expression…" to add,
    // double-click a watch to edit it, Delete to remove it.
    watchesTree_ = makeTree("watches_tree", "Expression", "Type", "Value", colors_.typeText);
    watchesTree_->onNodeExpanded  = [this](TreeNode* node) { OnVariableNodeExpanded(watchTree_, node); };
    watchesTree_->onNodeCollapsed = [this](TreeNode* node) { OnVariableNodeCollapsed(watchTree_, node); };
    // The tree is rebuilt after an add / edit / remove, so act once the
    // click that asked for it has been handled (its row is gone after).
    auto later = [](std::function<void()> fn) {
        if (auto* app = UltraCanvasApplicationBase::GetCurrent()) app->PostToUIThread(std::move(fn));
        else fn();
    };
    watchesTree_->onNodeSelected = [this, later](TreeNode* node) {
        if (node && node->data.nodeId == "__add_watch__") later([this] { AskAddWatch(); });
    };
    watchesTree_->onNodeDoubleClicked = [this, later](TreeNode* node) {
        const int idx = WatchIndexOf(node);
        if (idx >= 0) later([this, idx] { EditWatch(static_cast<size_t>(idx)); });
    };
    watchesTree_->onKeyDown = [this, later](const UCEvent& e) {
        if (e.virtualKey != UCKeys::Delete && e.virtualKey != UCKeys::Backspace) return false;
        const int idx = WatchIndexOf(watchesTree_->GetFirstSelectedNode());
        if (idx < 0) return false;
        later([this, idx] { RemoveWatch(static_cast<size_t>(idx)); });
        return true;
    };
    watchTree_.view = watchesTree_;
    watchTree_.idPrefix = "watch#";

    // Registers: Register | Value | Details, in foldable groups.
    registersTree_ = makeTree("registers_tree", "Register", "Value", "Details", Colors::Transparent);
    regGroupOpen_ = { {"grp_ptr", true}, {"grp_gen", true}, {"grp_seg", false} };
    registersTree_->onNodeExpanded  = [this](TreeNode* n) { if (n) regGroupOpen_[n->data.nodeId] = true; };
    registersTree_->onNodeCollapsed = [this](TreeNode* n) { if (n) regGroupOpen_[n->data.nodeId] = false; };

    // Variables / Watches / Registers tabs fill the right-hand pane.
    dataTabs_ = std::make_shared<UltraCanvasTabbedContainer>("debug_data_tabs");
    dataTabs_->AddTab("Variables", variablesTree_);
    watchesTab_    = dataTabs_->AddTab("Watches", watchesTree_);
    registersTab_  = dataTabs_->AddTab("Registers", registersTree_);
    dataTabs_->SetActiveTab(0);
    dataTabs_->onTabSelect = [this](int index) {
        if (index != registersTab_) return;
        registersSeen_ = true;
        if (registersStale_) RefreshRegisters();
    };
    rightPane->layout.SetFlexColumn().SetFlexAlignItems(AlignItems::Stretch);
    dataTabs_->layoutItem.SetFlexGrow(1).SetAlignSelf(AlignSelf::Stretch);
    rightPane->AddChild(dataTabs_);
    RenderWatches();
    RefreshRegisters();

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
        TreeNodeData d("frame_" + std::to_string(i), TreeText(FrameFunctionText(frames_[i])));
        const Color muted = colors_.mutedText;
        if (!user[i]) d.textColor = muted;
        d.SetCell("location", TreeText(FrameLocationText(frames_[i])),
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
            TreeNodeData g(gid, TreeText(ShortFunctionName(frames_[end].functionName)));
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

std::string UCDebugView::AddVarNodeRecursive(VarTree& t, const std::string& parentId, VarNode* n,
                                             const std::string& rowId) {
    const std::string id = rowId.empty() ? t.idPrefix + std::to_string(t.seq++) : rowId;
    // Compose the row for the active display mode. Columns feeds the separate
    // Name / Type / Value columns; Classic has no columns, so fold the value into
    // the displayed name ("name = value").
    std::string vTypeText = n->var.type;
    std::string vValueText = n->var.value;
    std::string vNameText = n->var.name;

    const bool classic = t.view &&
        t.view->GetDisplayMode() == TreeDisplayMode::Classic;

    // Node text (and every column cell) is rendered as pango markup, so escape the
    // dynamic parts before embedding — otherwise a '&' (references), '<'/'>'
    // (templates, "<optimized out>") aborts the markup parse and blanks the row.
    const std::string nameE = TreeText(vNameText);
    const std::string valE  = TreeText(vValueText);
    const std::string typeE = TreeText(vTypeText);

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
    t.view->AddNode(parentId, d);
    t.nodeToVar[id] = n;

    if (n->var.hasChildren) {
        if (n->expanded && n->loaded) {
            // Restore a previously-expanded subtree from cache (no GDB calls).
            for (auto& c : n->children) AddVarNodeRecursive(t, id, c.get());
            if (auto* tn = t.view->FindNode(id)) t.view->ExpandNode(tn);
        } else {
            // Placeholder gives the collapsed node its disclosure triangle; it is
            // swapped for real children on first expand.
            t.view->AddNode(id, TreeNodeData(id + "::__loading__", "…"));
        }
    }
    return id;
}

void UCDebugView::RenderCurrentFrame() {
    if (!variablesTree_) return;

    suppressVarCallback_ = true;   // ExpandNode() below must not re-trigger loads
    varsTree_.Reset();

    variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));
    auto& roots = frameVars_[currentFrame_];

    // Groups mode partitions the top-level variables into sections; it falls back
    // to the flat layout when the backend can't supply lexical-scope info.
    bool grouped = (groupingMode_ == VariableGroupingMode::Groups) &&
                   RenderGroupedFrame(roots);
    if (!grouped) {
        for (auto& n : roots) AddVarNodeRecursive(varsTree_, "__vars__", n.get());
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
        for (VarNode* n : vars) AddVarNodeRecursive(varsTree_, id, n);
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

    // Watches and registers belong to the selected frame too. Registers are
    // fetched while their tab shows (else when it is next opened).
    RefreshWatches();
    registersStale_ = true;
    // Once the tab has been opened, frame 0 is also read at every stop, so the
    // next stop can mark what changed even if the tab was not showing.
    if ((dataTabs_ && dataTabs_->GetActiveTab() == registersTab_) ||
        (registersSeen_ && currentFrame_ == 0)) RefreshRegisters();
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
    varsTree_.Reset();
    currentFrame_ = 0;
    if (variablesTree_) variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));

    // A new stop: what frame 0 showed at the last one is now "before".
    for (auto& kv : watchNow_) watchBefore_[kv.first] = kv.second;
    for (auto& kv : regsNow_)  regsBefore_[kv.first]  = kv.second;
    watchNow_.clear();
    regsNow_.clear();
    registersStale_ = true;
}

void UCDebugView::OnVariableNodeExpanded(VarTree& t, TreeNode* node) {
    if (suppressVarCallback_ || !node) return;
    auto it = t.nodeToVar.find(node->data.nodeId);
    if (it == t.nodeToVar.end()) return;               // group root / not a var
    VarNode* n = it->second;
    if (!n->var.hasChildren) return;
    n->expanded = true;
    if (&t == &watchTree_) expandedWatchPaths_.insert(n->path);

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
            c->path = n->path + "/" + k.name;
            n->children.push_back(std::move(c));
        }
        n->loaded = true;
    }

    // Add real children first, then drop the placeholder, so the node stays
    // Expanded throughout (never momentarily childless). Programmatic adds are
    // suppressed so nested ExpandNode() calls don't re-enter this handler.
    suppressVarCallback_ = true;
    for (auto& c : n->children) AddVarNodeRecursive(t, id, c.get());
    node->RemoveChild(id + "::__loading__");
    suppressVarCallback_ = false;
}

void UCDebugView::OnVariableNodeCollapsed(VarTree& t, TreeNode* node) {
    if (suppressVarCallback_ || !node) return;
    auto it = t.nodeToVar.find(node->data.nodeId);
    if (it == t.nodeToVar.end()) return;
    it->second->expanded = false;
    if (&t == &watchTree_) expandedWatchPaths_.erase(it->second->path);
}

void UCDebugView::Clear() {
    frames_.clear();
    frameVars_.clear();
    varsTree_.Reset();
    currentFrame_ = 0;
    if (callStackTree_) callStackTree_->SetRootNode(TreeNodeData("__stack__", "Frames"));
    if (variablesTree_) variablesTree_->SetRootNode(TreeNodeData("__vars__", "Variables"));

    // The session is over: watches keep their expressions but lose their
    // values; nothing is "changed" at the start of the next session.
    watchNow_.clear();  watchBefore_.clear();
    regsNow_.clear();   regsBefore_.clear();
    RefreshWatches();
    RefreshRegisters();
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

// ===== Watches =====

void UCDebugView::SetWatchExpressions(const std::vector<std::string>& expressions) {
    watchExprs_ = expressions;
    expandedWatchPaths_.clear();
    RefreshWatches();
}

void UCDebugView::AddWatch(const std::string& expression) {
    if (expression.empty()) return;
    watchExprs_.push_back(expression);
    WatchesChanged();
}

void UCDebugView::ShowWatchesTab() {
    if (dataTabs_ && watchesTab_ >= 0) dataTabs_->SetActiveTab(watchesTab_);
}

void UCDebugView::AskAddWatch() {
    if (!onAskExpression) return;
    const std::string expr = onAskExpression("Add Watch", "");
    if (!expr.empty()) AddWatch(expr);
    else RenderWatches();          // drop the selection on the "+ Add" row
}

void UCDebugView::EditWatch(size_t index) {
    if (index >= watchExprs_.size() || !onAskExpression) return;
    const std::string expr = onAskExpression("Edit Watch", watchExprs_[index]);
    if (expr.empty() || expr == watchExprs_[index]) return;
    watchExprs_[index] = expr;
    WatchesChanged();
}

void UCDebugView::RemoveWatch(size_t index) {
    if (index >= watchExprs_.size()) return;
    watchExprs_.erase(watchExprs_.begin() + static_cast<long>(index));
    WatchesChanged();
}

void UCDebugView::WatchesChanged() {
    RefreshWatches();
    if (onWatchesChanged) onWatchesChanged(watchExprs_);
}

int UCDebugView::WatchIndexOf(const TreeNode* node) const {
    // Watch rows sit directly under the root; their ids are "watchrow_<i>".
    if (!node) return -1;
    const std::string& id = node->data.nodeId;
    if (id.rfind("watchrow_", 0) != 0) return -1;
    const int idx = std::atoi(id.c_str() + 9);
    return (idx >= 0 && idx < (int)watchExprs_.size()) ? idx : -1;
}

void UCDebugView::RestoreWatchExpansion(VarNode* n) {
    if (!n || !n->var.hasChildren || n->var.variablesReference <= 0 ||
        !expandedWatchPaths_.count(n->path) || !onExpandVariable) return;
    for (const auto& k : onExpandVariable(n->var.variablesReference)) {
        auto c = std::make_unique<VarNode>();
        c->var = k;
        c->path = n->path + "/" + k.name;
        RestoreWatchExpansion(c.get());
        n->children.push_back(std::move(c));
    }
    n->loaded = n->expanded = true;
}

void UCDebugView::RefreshWatches() {
    watchRoots_.clear();
    watchErrors_.assign(watchExprs_.size(), "");
    // Values exist only while the program is paused (a call stack is shown).
    const bool live = !frames_.empty() && onEvaluateWatch;
    for (size_t i = 0; i < watchExprs_.size(); ++i) {
        const std::string& expr = watchExprs_[i];
        auto n = std::make_unique<VarNode>();
        n->var.name = expr;
        n->path = expr;
        if (live) {
            EvaluationResult r = onEvaluateWatch(expr);
            if (r.success) {
                n->var = r.variable;
                n->var.name = expr;
                RestoreWatchExpansion(n.get());
                if (currentFrame_ == 0) watchNow_[expr] = n->var.value;
            } else {
                watchErrors_[i] = r.errorMessage;
            }
        }
        watchRoots_.push_back(std::move(n));
    }
    RenderWatches();
}

void UCDebugView::RenderWatches() {
    if (!watchesTree_) return;
    suppressVarCallback_ = true;
    watchTree_.Reset();
    watchesTree_->SetRootNode(TreeNodeData("__watches__", "Watches"));

    for (size_t i = 0; i < watchRoots_.size() && i < watchExprs_.size(); ++i) {
        VarNode* n = watchRoots_[i].get();
        // A watch's own row has a fixed id, so Delete / double-click can find
        // the expression behind it.
        TreeNode* row = watchesTree_->FindNode(
            AddVarNodeRecursive(watchTree_, "__watches__", n, "watchrow_" + std::to_string(i)));
        if (!row) continue;

        if (!watchErrors_[i].empty()) {
            row->data.SetCell("value", TreeText(watchErrors_[i]), colors_.errorText);
        } else if (currentFrame_ == 0) {
            auto before = watchBefore_.find(watchExprs_[i]);
            if (before != watchBefore_.end() && before->second != n->var.value)
                row->data.SetCell("value", TreeText(n->var.value), colors_.changedText);
        }
    }

    TreeNodeData add("__add_watch__", "+ Add expression…");
    add.textColor = colors_.mutedText;
    watchesTree_->AddNode("__watches__", add);
    if (auto* root = watchesTree_->GetRootNode()) watchesTree_->ExpandNode(root);
    suppressVarCallback_ = false;

    if (dataTabs_ && watchesTab_ >= 0) {
        dataTabs_->SetTabTitle(watchesTab_, watchExprs_.empty()
            ? std::string("Watches")
            : "Watches (" + std::to_string(watchExprs_.size()) + ")");
    }
}

// ===== Registers =====

void UCDebugView::RefreshRegisters() {
    if (!registersTree_) return;
    registersStale_ = false;
    std::vector<Register> regs = (!frames_.empty() && onFetchRegisters)
                                 ? onFetchRegisters() : std::vector<Register>{};

    // On x86-64 GDB also lists the 32-bit halves (eax, esp, eip, ...) as
    // registers of their own: leave them out, they repeat rax, rsp, rip.
    const bool x86_64 = std::any_of(regs.begin(), regs.end(),
                                    [](const Register& r) { return r.name == "rip"; });
    static const std::regex low32("^e([abcd]x|[sd]i|[sb]p|ip)$");

    std::vector<const Register*> ptr, gen, seg;
    for (const Register& r : regs) {
        if (x86_64 && std::regex_match(r.name, low32)) continue;
        const std::string g = RegisterGroup(r.name);
        if (g == "grp_ptr") ptr.push_back(&r);
        else if (g == "grp_gen") gen.push_back(&r);
        else if (g == "grp_seg") seg.push_back(&r);
    }
    std::stable_sort(ptr.begin(), ptr.end(), [](const Register* a, const Register* b) {
        return PointerOrder(a->name) < PointerOrder(b->name);
    });

    const StackFrame* frame = FindFrame(currentFrame_);
    auto details = [&](const Register& r, unsigned long long v, bool parsed,
                       Color& color) -> std::string {
        color = Colors::Transparent;
        const std::string& n = r.name;
        if (n == "rip" || n == "eip" || n == "pc") {
            if (!frame) return "";
            const std::string loc = FrameLocationText(*frame);
            return FrameFunctionText(*frame) + (loc.empty() ? "" : " — " + loc);
        }
        if (n == "rsp" || n == "esp" || n == "sp") { color = colors_.mutedText; return "stack pointer"; }
        if (n == "rbp" || n == "ebp" || n == "fp") { color = colors_.mutedText; return "frame pointer"; }
        if (n == "eflags" || n == "cpsr") return parsed ? DecodeFlags(n, v) : "";
        if (!parsed) return "";
        // Small numbers read as numbers; big ones are usually addresses.
        if (v > 0xFFFF) color = colors_.mutedText;
        return std::to_string(v);
    };

    suppressVarCallback_ = true;
    registersTree_->SetRootNode(TreeNodeData("__regs__", "Registers"));
    auto addGroup = [&](const char* id, const char* title, const std::vector<const Register*>& list) {
        if (list.empty()) return;
        TreeNodeData g(id, TreeText(title));
        g.textColor = colors_.groupText;
        registersTree_->AddNode("__regs__", g);
        for (const Register* r : list) {
            unsigned long long v = 0;
            const bool parsed = ParseRegisterValue(r->value, v);
            Color dColor;
            const std::string d = details(*r, v, parsed, dColor);
            TreeNodeData row("reg_" + r->name, TreeText(r->name));
            bool changed = false;
            if (currentFrame_ == 0) {
                regsNow_[r->name] = r->value;
                auto before = regsBefore_.find(r->name);
                changed = before != regsBefore_.end() && before->second != r->value;
            }
            row.SetCell("type", TreeText(r->value), changed ? colors_.changedText : Colors::Transparent);
            row.SetCell("value", TreeText(d), dColor);
            registersTree_->AddNode(id, row);
        }
        if (regGroupOpen_[id])
            if (auto* gn = registersTree_->FindNode(id)) registersTree_->ExpandNode(gn);
    };
    addGroup("grp_ptr", "Pointers & flags", ptr);
    addGroup("grp_gen", "General purpose", gen);
    addGroup("grp_seg", "Segment", seg);
    if (auto* root = registersTree_->GetRootNode()) registersTree_->ExpandNode(root);
    suppressVarCallback_ = false;
}

} // namespace CoderBox
} // namespace UltraCanvas
