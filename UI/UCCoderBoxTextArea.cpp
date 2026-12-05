// UI/UCCoderBoxTextArea.cpp
#include "UCCoderBoxTextArea.h"
#include "UCCoderBoxTheme.h"
#include <algorithm>
#include <cctype>
#include <set>

namespace UltraCanvas {
namespace CoderBox {

namespace {
bool IsIdentChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Byte offset of the n-th code point of a UTF-8 string.
size_t ByteOffsetOfCodepoint(const std::string& s, int n) {
    size_t i = 0;
    for (int cp = 0; i < s.size() && cp < n; ++cp) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        i += (c < 0x80) ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
    }
    return std::min(i, s.size());
}
} // namespace

bool UCCoderBoxTextArea::OnEvent(const UCEvent& event) {
    // Right-click in the text (not the gutter): offer the editor's menu. The
    // selection is kept, so "Copy" and "Add to Watches" act on it.
    if (event.type == UCEventType::MouseDown && event.button == UCMouseButton::Right &&
        onContextMenu && Contains(event.pointer)) {
        const auto lb = GetLocalBounds();
        if (event.pointer.x >= lb.x + lastGutterWidth_) {
            SetFocus(true);
            const Point2Di local(event.pointer.x, event.pointer.y);
            ContextClick click;
            click.expression = ExpressionAt(local);
            const LineColumnIndex at = PosToLineColumn(local);
            click.line = at.IsValid() ? at.lineIndex + 1 : 0;
            click.multiLineSelection = HasSelection() &&
                                       Trim(GetSelectedText()).find('\n') != std::string::npos;
            click.windowPos = Point2Di(static_cast<int>(GetXInWindow()) + event.pointer.x,
                                       static_cast<int>(GetYInWindow()) + event.pointer.y);
            onContextMenu(click);
            return true;
        }
    }
    return UltraCanvasTextArea::OnEvent(event);
}


std::string UCCoderBoxTextArea::ExpressionAt(const Point2Di& localPoint) {
    if (HasSelection()) {
        const std::string sel = Trim(GetSelectedText());
        if (!sel.empty() && sel.find('\n') == std::string::npos) return sel;
    }

    const LineColumnIndex at = PosToLineColumn(localPoint);
    if (!at.IsValid()) return "";
    const std::string line = GetLine(at.lineIndex);
    size_t pos = ByteOffsetOfCodepoint(line, at.columnIndex);
    // The click can land just after the name (on its right half's edge).
    if ((pos >= line.size() || !IsIdentChar(line[pos])) && pos > 0 && IsIdentChar(line[pos - 1])) --pos;
    if (pos >= line.size() || !IsIdentChar(line[pos])) return "";

    size_t end = pos;
    while (end < line.size() && IsIdentChar(line[end])) ++end;
    size_t start = pos;
    while (start > 0 && IsIdentChar(line[start - 1])) --start;

    // Take in the qualifiers on the left: a.b, a->b, ns::b (one name each).
    for (;;) {
        size_t sep = 0;
        if (start >= 1 && line[start - 1] == '.') sep = 1;
        else if (start >= 2 && line.compare(start - 2, 2, "->") == 0) sep = 2;
        else if (start >= 2 && line.compare(start - 2, 2, "::") == 0) sep = 2;
        if (sep == 0 || start < sep + 1 || !IsIdentChar(line[start - sep - 1])) break;
        start -= sep;
        while (start > 0 && IsIdentChar(line[start - 1])) --start;
    }

    const std::string expr = line.substr(start, end - start);
    static const std::set<std::string> keywords = {
        "auto", "bool", "break", "case", "char", "class", "const", "constexpr", "continue",
        "default", "delete", "do", "double", "else", "enum", "false", "float", "for", "if",
        "int", "long", "namespace", "new", "nullptr", "private", "protected", "public",
        "return", "short", "signed", "sizeof", "static", "struct", "switch", "template",
        "true", "typedef", "typename", "unsigned", "using", "virtual", "void",
        "volatile", "while", "include", "define" };
    if (std::isdigit(static_cast<unsigned char>(expr[0])) || keywords.count(expr)) return "";
    return expr;
}

int UCCoderBoxTextArea::GetGutterWidth(IRenderContext* ctx) {
    // Reserve a breakpoint column to the LEFT of the (right-aligned) line numbers.
    lastGutterWidth_ = kBreakpointColumn + UltraCanvasTextArea::GetGutterWidth(ctx);
    return lastGutterWidth_;
}

void UCCoderBoxTextArea::DrawGutterDecorations(IRenderContext* ctx, int logicalLine,
                                              const Rect2Dd& r) {
    const float col = static_cast<float>(kBreakpointColumn);
    const float cy  = r.y + r.height * 0.5f;
    const float cx  = r.x + col * 0.5f;

    // Breakpoint: filled red circle in the breakpoint column.
    if (breakpointLines_.count(logicalLine)) {
        float rad = std::min(col, static_cast<float>(r.height)) * 0.5f - 2.0f;
        if (rad < 3.0f) rad = 3.0f;
        ctx->DrawFilledCircle({cx, cy}, rad,
                              Color(220, 70, 70, 255), Color(150, 30, 30, 255), 1.0f);
    }

    // Current execution line: small yellow right-pointing arrow in the same column.
    if (logicalLine == execLine_) {
        float ah   = r.height * 0.4f;
        float ax   = r.x + 2.0f;
        float atip = r.x + col - 2.0f;
        ctx->ClearPath();
        ctx->MoveTo(ax,   cy - ah * 0.5f);
        ctx->LineTo(atip, cy);
        ctx->LineTo(ax,   cy + ah * 0.5f);
        ctx->SetFillPaint(Color(240, 200, 60, 255));
        ctx->FillPathPreserve();
        ctx->ClearPath();
    }
}

void UCCoderBoxTextArea::DrawLineOverlays(IRenderContext* ctx) {
    if (execLine_ <= 0) return;
    Rect2Dd row;
    if (!GetLogicalLineContentRect(execLine_, row)) return;
    ctx->PushState();
    // Translucent green wash over the whole stopped line...
    ctx->SetFillPaint(Color(46, 160, 67, 70));
    ctx->FillRectangle(row);
    // ...plus a solid accent bar at the left edge for clear visibility.
    ctx->SetFillPaint(Color(46, 160, 67, 220));
    ctx->FillRectangle(Rect2Dd(row.x, row.y, 3.0, row.height));
    ctx->PopState();
}

bool UCCoderBoxTextArea::OnGutterClicked(int logicalLine) {
    if (onGutterClicked) {
        onGutterClicked(logicalLine);
        return true;
    }
    return false;
}

void UCCoderBoxTextArea::ApplyTheme(const UltraCanvasTheme& theme) {
    UltraCanvasTextArea::ApplyTheme(theme);
    TextAreaStyle& s = GetStyle();
    s.currentLineHighlightColor =
        theme.Role(Roles::CurrentLine, theme.roles.ink.WithAlpha(theme.dark ? 14 : 10));
    // Punctuation in the ink, assembly as keywords and registers as constants:
    // an UltraCanvasTextArea before 3.24.0 left them black, and ',' ';' '?'
    // ':' vanished on the dark ground.
    s.tokenStyles.punctuationStyle.color = theme.roles.ink;
    s.tokenStyles.assemblyStyle.color = s.tokenStyles.keywordStyle.color;
    s.tokenStyles.registerStyle.color = s.tokenStyles.constantStyle.color;
}

} // namespace CoderBox
} // namespace UltraCanvas
