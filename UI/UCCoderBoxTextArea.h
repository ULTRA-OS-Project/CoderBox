// UI/UCCoderBoxTextArea.h
// IDE code editor: UltraCanvasTextArea + breakpoint gutter + execution-line marker.
// All debug-related editor visuals live here; the base framework class stays generic.
#pragma once

#include "UltraCanvasTextArea.h"
#include <set>
#include <string>
#include <functional>

namespace UltraCanvas {
namespace CoderBox {

class UCCoderBoxTextArea : public UltraCanvasTextArea {
public:
    // Follows the theme from the start (the base's constructor themes only its
    // own part).
    UCCoderBoxTextArea(const std::string& id, float x, float y, float width, float height)
        : UltraCanvasTextArea(id, x, y, width, height) { ApplyThemeIfFollowing(); }
    ~UCCoderBoxTextArea() override = default;

    // The theme (syntax colours, ground, gutter), then the caret line's wash
    // (coderbox.current-line: a faint yellow on light, a faint white on dark).
    void ApplyTheme(const UltraCanvasTheme& theme) override;

    // ----- Breakpoints (1-based line numbers) -----
    void SetBreakpointLines(const std::set<int>& lines) { breakpointLines_ = lines; RequestRedraw(); }
    const std::set<int>& GetBreakpointLines() const { return breakpointLines_; }

    // ----- Current execution line (1-based; <= 0 clears) -----
    void SetCurrentExecutionLine(int line) { execLine_ = (line > 0) ? line : -1; RequestRedraw(); }
    void ClearCurrentExecutionLine() { SetCurrentExecutionLine(-1); }
    int  GetCurrentExecutionLine() const { return execLine_; }

    // Fired when the user clicks the gutter; argument is the 1-based line.
    std::function<void(int line)> onGutterClicked;

    // What a right-click in the text points at, for the editor's menu.
    struct ContextClick {
        std::string expression;        // see ExpressionAt; "" for none
        int  line = 0;                 // 1-based line clicked
        bool multiLineSelection = false;  // a selection spanning lines (not used as the expression)
        Point2Di windowPos;            // the click, in window coordinates
    };
    std::function<void(const ContextClick&)> onContextMenu;

    // The expression a right-click at a local point refers to: the selection
    // when there is a one-line selection, else the name under the point with
    // what qualifies it on the left ("a.price", "p->next", "std::cout").
    // "" for a keyword, a number or nothing.
    std::string ExpressionAt(const Point2Di& localPoint);

    bool OnEvent(const UCEvent& event) override;

protected:
    int  GetGutterWidth(IRenderContext* ctx) override;
    void DrawGutterDecorations(IRenderContext* ctx, int logicalLine,
                               const Rect2Dd& gutterLineRect) override;
    void DrawLineOverlays(IRenderContext* ctx) override;
    bool OnGutterClicked(int logicalLine) override;

private:
    static constexpr int kBreakpointColumn = 16;   // px reserved left of the line numbers

    std::set<int> breakpointLines_;
    int execLine_ = -1;
    int lastGutterWidth_ = 0;   // px, as last laid out (right-clicks left of it are the gutter)
};

} // namespace CoderBox
} // namespace UltraCanvas
