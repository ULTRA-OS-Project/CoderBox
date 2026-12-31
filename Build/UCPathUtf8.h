// Build/UCPathUtf8.h
// UTF-8 <-> std::filesystem::path for CoderBox's build code, whatever the
// Windows code page.
//
// CoderBox's strings are UTF-8. On Windows `std::filesystem::path(std::string)`,
// `path::string()`, `std::ifstream(std::string)` and `std::getenv` all go
// through the ANSI code page instead: a project in "C:\Users\José\Projekte"
// names another folder, or none, as soon as it leaves a std::string. So a
// path the build code holds as a string is opened, made or tested through
// PathFromUtf8, and read back with PathToUtf8:
//     std::ifstream in(PathFromUtf8(sourceFile));
//     const std::string name = PathToUtf8(entry.path().filename());
//
// The same names as UltraCanvas's UltraCanvasPathUtf8.h, which the build code
// cannot include: it builds and is tested without UltraCanvas
// (CODERBOX_BUILD_APP=OFF). Through char8_t (C++20), which every standard
// library converts as UTF-8; never throws - a malformed sequence (bytes a
// program printed in another code page) becomes U+FFFD first.
// An environment variable as UTF-8: GetEnvVar (UCBuildManager.h).
// Version: 1.0.0
// Last Modified: 2026-12-29
// Author: UltraCanvas Framework / CoderBox
#pragma once

#include <filesystem>
#include <string>

namespace UltraCanvas {
namespace CoderBox {

namespace PathUtf8Detail {
// @p text with each byte that does not belong to a well-formed UTF-8
// sequence as U+FFFD (EF BF BD)
inline std::string WellFormedUtf8(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
    const size_t size = text.size();
    for (size_t i = 0; i < size;) {
        const unsigned char lead = bytes[i];
        size_t length = 0;
        unsigned char low = 0x80, high = 0xBF;   // the second byte's range
        if (lead < 0x80) length = 1;
        else if (lead >= 0xC2 && lead <= 0xDF) length = 2;
        else if (lead == 0xE0) { length = 3; low = 0xA0; }
        else if (lead >= 0xE1 && lead <= 0xEC) length = 3;
        else if (lead == 0xED) { length = 3; high = 0x9F; }   // no surrogates
        else if (lead >= 0xEE && lead <= 0xEF) length = 3;
        else if (lead == 0xF0) { length = 4; low = 0x90; }
        else if (lead >= 0xF1 && lead <= 0xF3) length = 4;
        else if (lead == 0xF4) { length = 4; high = 0x8F; }
        bool ok = length > 0 && i + length <= size;
        for (size_t k = 1; ok && k < length; ++k) {
            const unsigned char c = bytes[i + k];
            ok = k == 1 ? (c >= low && c <= high) : (c >= 0x80 && c <= 0xBF);
        }
        if (ok) {
            result.append(text, i, length);
            i += length;
        } else {
            result += "\xEF\xBF\xBD";
            ++i;
        }
    }
    return result;
}
} // namespace PathUtf8Detail

// Whether @p text is well-formed UTF-8
inline bool IsUtf8(const std::string& text) {
    return PathUtf8Detail::WellFormedUtf8(text) == text;
}

// A UTF-8 string as the path that names that file on every platform
inline std::filesystem::path PathFromUtf8(const std::string& utf8) {
    const std::string wellFormed = PathUtf8Detail::WellFormedUtf8(utf8);
    return std::filesystem::path(std::u8string(wellFormed.begin(), wellFormed.end()));
}
inline std::filesystem::path PathFromUtf8(const char* utf8) {
    return PathFromUtf8(std::string(utf8 ? utf8 : ""));
}
// A path already names its file
inline const std::filesystem::path& PathFromUtf8(const std::filesystem::path& path) {
    return path;
}

// A path's name as UTF-8
inline std::string PathToUtf8(const std::filesystem::path& path) {
    try {
        const std::u8string utf8 = path.u8string();
        return std::string(utf8.begin(), utf8.end());
    } catch (...) {
        // Windows: a name NTFS holds with an unpaired surrogate, which no
        // UTF-8 spells; its generic string, as near as the code page gets
        try {
            return path.string();
        } catch (...) {
            return {};
        }
    }
}

} // namespace CoderBox
} // namespace UltraCanvas
