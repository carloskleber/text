#include "encoding.hpp"

namespace text {

namespace {

constexpr char32_t kBad = 0xFFFD;

// Lê um caractere UTF-8 em s[i] e avança i. Em erro devolve kBad e avança 1 byte.
// truncated indica que a sequência era válida até o fim de s.
char32_t next8(std::string_view s, size_t& i, bool& ok, bool& truncated) {
    auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    unsigned c = b(i);
    ok = true;
    truncated = false;
    if (c < 0x80) { ++i; return c; }
    int n = c >= 0xC2 && c <= 0xDF ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0;
    if (n) {
        char32_t v = c & (0x3Fu >> n);
        int k = 1;
        for (; k <= n && i + k < s.size(); ++k) {
            unsigned d = b(i + k);
            if ((d & 0xC0) != 0x80) break;
            // Segundo byte: recusa forma longa demais, substitutos e acima de U+10FFFF.
            if (k == 1 && ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) ||
                           (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F))) break;
            v = v << 6 | (d & 0x3F);
        }
        if (k > n) { i += n + 1; return v; }
        truncated = i + k >= s.size();
    }
    ok = false;
    ++i;
    return kBad;
}

void put(std::u16string& out, char32_t c) {
    if (c < 0x10000) {
        out.push_back(static_cast<char16_t>(c));
    } else {
        c -= 0x10000;
        out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
        out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
    }
}

// Windows-1252 de 0x80 a 0x9F; o resto coincide com o Unicode.
constexpr char16_t k1252[32] = {
    0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
    0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178 };

bool starts(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

// Células ocupadas por um caractere em fonte monoespaçada.
uint32_t cells(char32_t c) {
    if (c < 0x300) return 1;
    if (c <= 0x36F || c == 0x200B || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F)) return 0;
    if ((c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) ||
        (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) ||
        (c >= 0x1F300 && c <= 0x1FAFF) || (c >= 0x20000 && c <= 0x3FFFD)) return 2;
    return 1;
}

} // namespace

uint32_t bomSize(std::string_view h, Encoding enc) {
    switch (enc) {
    case Encoding::Utf8:    return starts(h, "\xEF\xBB\xBF") ? 3 : 0;
    case Encoding::Utf16LE: return starts(h, "\xFF\xFE") ? 2 : 0;
    case Encoding::Utf16BE: return starts(h, "\xFE\xFF") ? 2 : 0;
    default:                return 0;
    }
}

Detected detect(std::string_view h) {
    for (Encoding e : { Encoding::Utf8, Encoding::Utf16LE, Encoding::Utf16BE })
        if (uint32_t n = bomSize(h, e)) return { e, n };
    // UTF-16 sem BOM: em texto latino, um de cada dois bytes é zero.
    size_t zero[2] = { 0, 0 };
    for (size_t i = 0; i < h.size(); ++i)
        if (h[i] == 0) ++zero[i & 1];
    size_t pairs = h.size() / 2;
    if (pairs > 1) {
        if (zero[1] * 10 > pairs * 7 && zero[0] * 10 < pairs) return { Encoding::Utf16LE, 0 };
        if (zero[0] * 10 > pairs * 7 && zero[1] * 10 < pairs) return { Encoding::Utf16BE, 0 };
    }
    return { validUtf8(h, true) ? Encoding::Utf8 : Encoding::Cp1252, 0 };
}

bool validUtf8(std::string_view s, bool cut) {
    for (size_t i = 0; i < s.size();) {
        bool ok, truncated;
        next8(s, i, ok, truncated);
        if (!ok) return cut && truncated;
    }
    return true;
}

std::u16string decode(std::string_view s, Encoding enc, bool fallback) {
    std::u16string out;
    if (enc == Encoding::Utf16LE || enc == Encoding::Utf16BE) {
        int hi = enc == Encoding::Utf16LE ? 1 : 0;
        out.reserve(s.size() / 2);
        for (size_t i = 0; i + 1 < s.size(); i += 2)
            out.push_back(static_cast<char16_t>(static_cast<unsigned char>(s[i + hi]) << 8 |
                                                static_cast<unsigned char>(s[i + 1 - hi])));
        return out;
    }
    out.reserve(s.size());
    if (enc == Encoding::Cp1252 || (fallback && !validUtf8(s))) {
        for (char ch : s) {
            unsigned char c = static_cast<unsigned char>(ch);
            out.push_back(c >= 0x80 && c < 0xA0 ? k1252[c - 0x80] : c);
        }
        return out;
    }
    for (size_t i = 0; i < s.size();) {
        bool ok, truncated;
        put(out, next8(s, i, ok, truncated));
    }
    return out;
}

Layout layout(std::u16string_view s, uint32_t tab) {
    Layout l;
    l.text.reserve(s.size());
    l.col.reserve(s.size() + 1);
    uint32_t col = 0;
    l.src.reserve(s.size() + 1);
    size_t i = 0;
    auto add = [&](char16_t c, uint32_t w) {
        l.text.push_back(c);
        l.src.push_back(static_cast<uint32_t>(i));
        l.col.push_back(col);
        col += w;
    };
    for (; i < s.size(); ++i) {
        char16_t c = s[i];
        if (c == u'\t') {
            do add(u' ', 1); while (col % tab);
        } else if (c < 0x20 || (c >= 0x7F && c < 0xA0)) {
            add(u'\u00B7', 1);
        } else if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
            add(c, cells(0x10000 + ((c - 0xD800u) << 10) + (s[i + 1] - 0xDC00u)));
            add(s[++i], 0);
        } else {
            add(c, cells(c));
        }
    }
    l.col.push_back(col);
    l.src.push_back(static_cast<uint32_t>(s.size()));
    return l;
}

std::vector<uint32_t> wrap(const Layout& l, uint32_t cols) {
    std::vector<uint32_t> out{ 0 };
    cols = cols < 2 ? 2 : cols;   // um caractere largo precisa caber
    uint32_t n = static_cast<uint32_t>(l.text.size());
    uint32_t start = 0, space = 0;   // space: unidade após o último espaço da linha visual
    for (uint32_t i = 0; i < n; ++i) {
        if (l.col[i + 1] - l.col[start] > cols) {
            start = space > start ? space : i;
            out.push_back(start);
            i = start;
            if (l.col[i + 1] - l.col[start] > cols) continue;
        }
        if (l.text[i] == u' ') space = i + 1;
    }
    return out;
}

int toCp1252(char16_t c) {
    if (c < 0x80 || (c >= 0xA0 && c <= 0xFF)) return c;
    for (int i = 0; i < 32; ++i)
        if (k1252[i] == c) return 0x80 + i;
    return -1;
}

} // namespace text
