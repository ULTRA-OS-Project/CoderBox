// UI/UCMarkupText.h
// CoderBox - text for widgets that draw their text as Pango markup.
//
// UltraCanvas's tree views (and tooltips) always parse their text as markup, so
// a raw '&', '<' or '>' - a template ("std::vector<int>"), a reference type
// ("Order&"), "<optimized out>", a file named "R&D.txt" - breaks the parse and
// the row is drawn blank. Escape any text that did not come from CoderBox
// itself before handing it to them.
#pragma once

#include <string>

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

// The text EscapeMarkup was given back, e.g. to measure the width it is drawn
// at with a plain-text measure.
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

} // namespace CoderBox
} // namespace UltraCanvas
