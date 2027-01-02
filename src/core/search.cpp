#include "search.hpp"
#include <algorithm>
#include <cstring>

namespace text {

char16_t otherCase(char16_t c) {
    auto in = [c](int a, int b) { return c >= a && c <= b; };
    if (in('a', 'z') || (in(0xE0, 0xFE) && c != 0xF7) || (in(0x3B1, 0x3C9) && c != 0x3C2) || in(0x430, 0x44F))
        return static_cast<char16_t>(c - 32);
    if (in('A', 'Z') || (in(0xC0, 0xDE) && c != 0xD7) || (in(0x391, 0x3A9) && c != 0x3A2) || in(0x410, 0x42F))
        return static_cast<char16_t>(c + 32);
    if (c == 0xFF) return 0x178;
    if (c == 0x178) return 0xFF;
    if (in(0x100, 0x137) || in(0x14A, 0x177)) return c ^ 1;                                        // par = maiúscula
    if (in(0x139, 0x148) || in(0x179, 0x17E)) return static_cast<char16_t>(c & 1 ? c + 1 : c - 1);   // ímpar = maiúscula
    return c;
}

namespace {
// Devolve vazio se o caractere não existe na codificação.
std::string encode(char32_t c, Encoding enc) {
    std::string s;
    auto add = [&](unsigned b) { s.push_back(static_cast<char>(b)); };
    if (enc == Encoding::Cp1252) {
        int b = c < 0x10000 ? toCp1252(static_cast<char16_t>(c)) : -1;
        if (b >= 0) add(static_cast<unsigned>(b));
    } else if (enc == Encoding::Utf8) {
        if (c < 0x80) add(c);
        else if (c < 0x800) { add(0xC0 | c >> 6); add(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { add(0xE0 | c >> 12); add(0x80 | (c >> 6 & 0x3F)); add(0x80 | (c & 0x3F)); }
        else { add(0xF0 | c >> 18); add(0x80 | (c >> 12 & 0x3F)); add(0x80 | (c >> 6 & 0x3F)); add(0x80 | (c & 0x3F)); }
    } else {
        auto unit = [&](unsigned u) {
            if (enc == Encoding::Utf16LE) { add(u & 0xFF); add(u >> 8); } else { add(u >> 8); add(u & 0xFF); }
        };
        if (c < 0x10000) unit(c);
        else { unit(0xD800 + ((c - 0x10000) >> 10)); unit(0xDC00 + ((c - 0x10000) & 0x3FF)); }
    }
    return s;
}
} // namespace

Pattern::Pattern(std::u16string_view t, Encoding enc, bool matchCase) {
    step_ = enc == Encoding::Utf16LE || enc == Encoding::Utf16BE ? 2 : 1;
    for (size_t i = 0; i < t.size(); ++i) {
        char32_t c = t[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < t.size()) c = 0x10000 + ((c - 0xD800) << 10) + (t[++i] - 0xDC00u);
        std::vector<std::string> forms;
        size_t longest = 0;
        auto add = [&](char32_t v) {
            std::string s = encode(v, enc);
            if (s.empty()) return;
            longest = std::max(longest, s.size());
            forms.push_back(std::move(s));
        };
        add(c);
        if (!matchCase && c < 0x10000 && otherCase(static_cast<char16_t>(c)) != c) add(otherCase(static_cast<char16_t>(c)));
        maxLen_ += longest;
        chars_.push_back(std::move(forms));
    }
    if (!chars_.empty())
        for (const std::string& f : chars_[0]) start_[static_cast<unsigned char>(f[0])] = true;
}

size_t Pattern::at(const char* p, size_t n) const {
    size_t i = 0;
    for (const auto& forms : chars_) {
        size_t used = 0;
        for (const std::string& f : forms)
            if (f.size() <= n - i && std::memcmp(p + i, f.data(), f.size()) == 0) { used = f.size(); break; }
        if (!used) return 0;
        i += used;
    }
    return i;
}

size_t Pattern::first(const char* p, size_t n, size_t limit, size_t& len) const {
    limit = std::min(limit, n);
    for (size_t i = 0; i < limit; i += step_)
        if (start_[static_cast<unsigned char>(p[i])] && (len = at(p + i, n - i)) != 0) return i;
    return npos;
}

size_t Pattern::last(const char* p, size_t n, size_t limit, size_t& len) const {
    limit = std::min(limit, n);
    for (size_t i = (limit + step_ - 1) / step_ * step_; i >= step_;) {
        i -= step_;
        if (start_[static_cast<unsigned char>(p[i])] && (len = at(p + i, n - i)) != 0) return i;
    }
    return npos;
}

} // namespace text
