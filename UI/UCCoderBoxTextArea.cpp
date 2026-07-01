// UI/UCCoderBoxTextArea.cpp
#include "UCCoderBoxTextArea.h"
#include <algorithm>

namespace UltraCanvas {
namespace CoderBox {

int UCCoderBoxTextArea::GetGutterWidth(IRenderContext* ctx) {
    // Reserve a breakpoint column to the LEFT of the (right-aligned) line numbers.
    return kBreakpointColumn + UltraCanvasTextArea::GetGutterWidth(ctx);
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

} // namespace CoderBox
} // namespace UltraCanvas
