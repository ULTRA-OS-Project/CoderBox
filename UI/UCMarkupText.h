// UI/UCMarkupText.h
// CoderBox - the text of a tree view's rows, and CoderBox's look on a tree.
//
// UltraCanvas tree views parsed every row's text - a node's text, a cell, a
// column title - as Pango markup until UltraCanvasTreeView 1.21.0, which made
// it plain text unless SetTextIsMarkup(true). Under markup a raw '&', '<' or
// '>' - a template ("std::vector<int>"), a reference type ("Order&"),
// "<optimized out>", a file named "R&D.txt" - is not what the row shows (an
// older UltraCanvas drew the row blank). TreeText gives a row's text the form
// the UltraCanvas in use takes: escaped for one that parses markup, as it is
// for one that does not. Once CoderBox's UltraCanvas has SetTextIsMarkup the
// escaping is gone without a change here, and this part can be deleted.
#pragma once

#include "UltraCanvasTreeView.h"
#include <string>
#include <type_traits>
#include <utility>

namespace UltraCanvas {
namespace CoderBox {

inline std::string EscapeMarkup(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;";  break;
            case '>': out += "&gt;";  break;
            default:  out += c;       break;
        }
    }
    return out;
}

// The text EscapeMarkup was given back.
inline std::string UnescapeMarkup(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            if (s.compare(i, 5, "&amp;") == 0) { out += '&'; i += 4; continue; }
            if (s.compare(i, 4, "&lt;") == 0)  { out += '<'; i += 3; continue; }
            if (s.compare(i, 4, "&gt;") == 0)  { out += '>'; i += 3; continue; }
        }
        out += s[i];
    }
    return out;
}

// Whether a tree view takes plain text: it has SetTextIsMarkup (whose
// default is off).
template <typename Tree, typename = void>
struct TreeTakesPlainText : std::false_type {};
template <typename Tree>
struct TreeTakesPlainText<Tree, std::void_t<decltype(std::declval<Tree&>().SetTextIsMarkup(false))>>
    : std::true_type {};
inline constexpr bool kTreesTakePlainText = TreeTakesPlainText<UltraCanvasTreeView>::value;

// A row's text as the tree view in use wants it (see the top of this file).
inline std::string TreeText(const std::string& s) {
    if constexpr (kTreesTakePlainText) return s;
    else return EscapeMarkup(s);
}

// What a row whose text TreeText made shows, for a plain-text measure.
inline std::string ShownTreeText(const std::string& s) {
    if constexpr (kTreesTakePlainText) return s;
    else return UnescapeMarkup(s);
}

// CoderBox's look on a tree: no connector lines, and a selected row's text in
// whichever of black and white reads on the selection (black on the
// debugger's light one) - the theme's fixed white does not.
inline void ApplyCoderBoxTreeLook(UltraCanvasTreeView& tree) {
    tree.SetLineStyle(TreeLineStyle::NoLine);
    tree.SetSelectionTextColor(Colors::Transparent);
}

} // namespace CoderBox
} // namespace UltraCanvas
