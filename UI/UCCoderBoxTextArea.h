// UI/UCCoderBoxTextArea.h
// IDE code editor: UltraCanvasTextArea + breakpoint gutter + execution-line marker.
// All debug-related editor visuals live here; the base framework class stays generic.
#pragma once

#include "UltraCanvasTextArea.h"
#include <set>
#include <functional>

namespace UltraCanvas {
namespace CoderBox {

class UCCoderBoxTextArea : public UltraCanvasTextArea {
public:
    UCCoderBoxTextArea(const std::string& id, float x, float y, float width, float height)
        : UltraCanvasTextArea(id, x, y, width, height) {}
    ~UCCoderBoxTextArea() override = default;

    // ----- Breakpoints (1-based line numbers) -----
    void SetBreakpointLines(const std::set<int>& lines) { breakpointLines_ = lines; RequestRedraw(); }
    const std::set<int>& GetBreakpointLines() const { return breakpointLines_; }

    // ----- Current execution line (1-based; <= 0 clears) -----
    void SetCurrentExecutionLine(int line) { execLine_ = (line > 0) ? line : -1; RequestRedraw(); }
    void ClearCurrentExecutionLine() { SetCurrentExecutionLine(-1); }
    int  GetCurrentExecutionLine() const { return execLine_; }

    // Fired when the user clicks the gutter; argument is the 1-based line.
    std::function<void(int line)> onGutterClicked;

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
};

} // namespace CoderBox
} // namespace UltraCanvas
