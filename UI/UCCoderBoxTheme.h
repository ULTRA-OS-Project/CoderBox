// UI/UCCoderBoxTheme.h
// CoderBox - its look as an UltraCanvas theme.
//
// CoderBox does not colour its elements by hand: it gives UltraCanvas one
// theme (ThemePolicy::Own with a provider) and every menu, toolbar, tab strip,
// split pane, tree and text area follows it, at start and on every change -
// the View > Theme menu, or the desktop switching between light and dark
// while CoderBox follows it. The theme is UltraCanvas's light or dark preset
// with CoderBox's colours in the shared roles (its VS Code-like greys, its
// blue), the desktop's fonts, and CoderBox's own colours - the status bar,
// the debugger's types, folded frames, changed and failed values - as named
// element roles ("coderbox.…"), so a high-contrast theme, which names none of
// them, falls back to colours derived from its roles.
#pragma once

#include "UltraCanvasTheme.h"
#include "UltraCanvasHostAppearance.h"
#include "UltraCanvasToolbar.h"

#include <string>

namespace UltraCanvas {
namespace CoderBox {

// The look a person chose (View > Theme, saved as theme= in the settings).
enum class CoderBoxLook { System, Light, Dark };

inline const char* LookName(CoderBoxLook look) {
    switch (look) {
        case CoderBoxLook::Light: return "light";
        case CoderBoxLook::Dark:  return "dark";
        default:                  return "system";
    }
}

inline CoderBoxLook LookFromName(const std::string& name) {
    if (name == "light") return CoderBoxLook::Light;
    if (name == "dark")  return CoderBoxLook::Dark;
    return CoderBoxLook::System;
}

// CoderBox's element roles.
namespace Roles {
inline constexpr const char* StatusBar        = "coderbox.status-bar";
inline constexpr const char* OnStatusBar      = "coderbox.on-status-bar";
inline constexpr const char* CurrentLine      = "coderbox.current-line";     // the editor's caret line wash
inline constexpr const char* DebugType        = "coderbox.debug.type";       // the Type / Location columns
inline constexpr const char* DebugGroup       = "coderbox.debug.group";      // Current Line / Block / Function
inline constexpr const char* DebugHeader      = "coderbox.debug.header";     // the Name / Type / Value band
inline constexpr const char* DebugMuted       = "coderbox.debug.muted";      // library frames, stack pointers
inline constexpr const char* DebugChanged     = "coderbox.debug.changed";    // a value that changed in the last step
inline constexpr const char* DebugError       = "coderbox.debug.error";      // a watch that cannot be evaluated
inline constexpr const char* SearchFound      = "coderbox.search.found";     // the search bar's match count
} // namespace Roles

// The hairline under a toolbar, in the theme's divider colour. A flat bar
// has no border, and UltraCanvas clears its borders again on every theme
// change, so this follows each one (UCCoderBoxApplication::ApplyCoderBoxColors).
inline void ApplyCoderBoxToolbarEdge(UltraCanvasToolbar& bar, const UltraCanvasTheme& theme) {
    bar.SetBorderBottom(1, theme.roles.line);
}

// CoderBox's toolbars: flat - no frame around a button until the pointer is
// over it - and following the theme (SetAppearance alone would stop that),
// with a hairline under the bar. Call it once the bar's buttons are added.
inline void ApplyCoderBoxToolbarLook(UltraCanvasToolbar& bar) {
    ToolbarAppearance look = bar.GetAppearance();
    look.style = ToolbarStyle::Flat;
    bar.SetAppearance(look);
    bar.SetFollowTheme(true);
    ApplyCoderBoxToolbarEdge(bar, UltraCanvasTheme::Current());
    // A click on a button leaves the keyboard where it was (the editor): on
    // a flat bar the focus ring is the only frame, and it stayed on the
    // last button clicked.
    for (int i = 0; i < bar.GetItemCount(); ++i) {
        if (auto b = std::dynamic_pointer_cast<UltraCanvasButton>(bar.GetWidgetAt(i))) b->SetAcceptsFocus(false);
    }
}

// The theme for a look on a host: dark when the look says so, or follows a
// dark desktop; high contrast when asked (--highcontrast) or the desktop asks.
inline UltraCanvasTheme MakeCoderBoxTheme(CoderBoxLook look, bool highContrast, const HostAppearance& host) {
    const bool dark = look == CoderBoxLook::Dark || (look == CoderBoxLook::System && host.dark);
    const bool contrast = highContrast || (look == CoderBoxLook::System && host.highContrast);

    UltraCanvasTheme t;
    if (contrast) {
        // UltraCanvas's black on white or white on black, every ink at 7:1;
        // CoderBox's own colours fall back to ones derived from its roles.
        t = dark ? UltraCanvasTheme::DarkHighContrast() : UltraCanvasTheme::LightHighContrast();
        t.name = dark ? "CoderBox Dark High Contrast" : "CoderBox Light High Contrast";
        t.TakeHostFonts(host);
        return t;
    }

    if (dark) {
        t = UltraCanvasTheme::Dark();
        t.name = "CoderBox Dark";
        ThemeRoles& r = t.roles;
        r.ground      = Color(30, 30, 30);     // the window, between the panels
        r.panel       = Color(37, 37, 38);     // the panels
        r.well        = Color(30, 30, 30);     // the editor, the trees, the output
        r.raised      = Color(51, 51, 53);     // the menu bar, toolbars, tab strips
        r.hover       = Color(62, 62, 66);
        r.pressed     = Color(78, 78, 82);
        r.line        = Color(60, 60, 60);
        r.lineStrong  = Color(128, 128, 128);
        r.ink         = Color(212, 212, 212);
        r.inkMuted    = Color(180, 180, 180);
        r.inkFaint    = Color(160, 160, 160);
        r.accent      = Color(0, 122, 204);
        r.accentHover = Color(28, 140, 220);
        r.accentSoft  = Color(9, 71, 113);     // a selected row
        r.onAccent    = Color(255, 255, 255);
        r.focus       = Color(55, 148, 255);   // 3:1 on the raised bars too
        r.danger      = Color(244, 135, 113);
        t.SetRole("tree.selection", r.accentSoft);
        t.SetRole("tree.on-selection", Color(255, 255, 255));
        t.SetRole(Roles::CurrentLine,  Color(255, 255, 255, 14));
        t.SetRole(Roles::DebugType,    Color(78, 201, 176));
        t.SetRole(Roles::DebugGroup,   Color(255, 190, 130));
        t.SetRole(Roles::DebugHeader,  Color(51, 51, 53));
        t.SetRole(Roles::DebugMuted,   Color(140, 140, 140));
        t.SetRole(Roles::DebugChanged, Color(255, 166, 87));
        t.SetRole(Roles::DebugError,   Color(244, 135, 113));
        t.SetRole(Roles::SearchFound,  Color(110, 200, 120));
    } else {
        t = UltraCanvasTheme::Light();
        t.name = "CoderBox Light";
        ThemeRoles& r = t.roles;
        r.ground      = Color(245, 245, 245);
        r.panel       = Color(255, 255, 255);
        r.well        = Color(255, 255, 255);
        r.raised      = Color(240, 240, 240);
        r.line        = Color(210, 210, 210);
        r.ink         = Color(40, 40, 40);
        r.accent      = Color(0, 122, 204);
        r.accentHover = Color(0, 106, 180);
        r.accentSoft  = Color(204, 232, 255);
        r.onAccent    = Color(255, 255, 255);
        r.focus       = Color(0, 122, 204);
        // The debugger's pale blue selection with the ink on it, as before.
        t.SetRole("tree.selection", r.accentSoft);
        t.SetRole("tree.on-selection", r.ink);
        t.SetRole(Roles::CurrentLine,  Color(255, 255, 0, 30));
        t.SetRole(Roles::DebugType,    Color(38, 127, 153));
        t.SetRole(Roles::DebugGroup,   Color(0, 102, 170));
        t.SetRole(Roles::DebugHeader,  Color(240, 240, 240));
        t.SetRole(Roles::DebugMuted,   Color(112, 112, 112));
        t.SetRole(Roles::DebugChanged, Color(194, 65, 12));
        t.SetRole(Roles::DebugError,   Color(185, 28, 28));
        t.SetRole(Roles::SearchFound,  Color(30, 120, 40));
    }
    t.SetRole(Roles::StatusBar,   Color(0, 122, 204));
    t.SetRole(Roles::OnStatusBar, Color(255, 255, 255));
    t.TakeHostFonts(host);
    return t;
}

} // namespace CoderBox
} // namespace UltraCanvas
