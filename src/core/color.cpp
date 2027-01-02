#include "color.hpp"
#include "search.hpp"
#include <algorithm>

namespace text {

namespace {

using View = std::u16string_view;

bool digit(char16_t c) { return c >= u'0' && c <= u'9'; }
char16_t lower(char16_t c) { return (c >= u'A' && c <= u'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ? static_cast<char16_t>(c + 32) : c; }
bool letter(char16_t c) { return (lower(c) >= u'a' && lower(c) <= u'z') || (c >= 0xC0 && c != 0xD7 && c != 0xF7 && c < 0x2000); }
bool word(char16_t c) { return letter(c) || digit(c) || c == u'_'; }
char16_t get(View s, size_t i) { return i < s.size() ? s[i] : u'\0'; }

// Compara com um formato: 'd' dígito, 'a' letra, 's' dígito ou espaço; o resto é literal. Devolve o tamanho ou 0.
size_t shape(View s, size_t i, std::string_view f) {
    for (size_t k = 0; k < f.size(); ++k) {
        char16_t c = get(s, i + k);
        bool ok = f[k] == 'd' ? digit(c) : f[k] == 'a' ? letter(c) : f[k] == 's' ? digit(c) || c == u' '
                : c == static_cast<char16_t>(f[k]);
        if (!ok) return 0;
    }
    return f.size();
}

bool month(View s, size_t i) {
    static constexpr View names = u"jan feb mar apr may jun jul aug sep oct nov dec fev abr mai ago set out dez ";
    char16_t m[3] = { lower(get(s, i)), lower(get(s, i + 1)), lower(get(s, i + 2)) };
    return letter(m[0]) && letter(m[1]) && letter(m[2]) && names.find(View(m, 3)) != View::npos;
}

// hh:mm[:ss[.,fração]][Z|+hhmm|+hh:mm]
size_t timeAt(View s, size_t i) {
    size_t n = shape(s, i, "dd:dd:dd");
    if (!n) return 0;
    if ((get(s, i + n) == u'.' || get(s, i + n) == u',') && digit(get(s, i + n + 1)))
        for (++n; digit(get(s, i + n));) ++n;
    if (get(s, i + n) == u'Z') return n + 1;
    for (const char* f : { "+dd:dd", "-dd:dd", "+dddd", "-dddd", " +dddd", " -dddd" })
        if (size_t z = shape(s, i + n, f)) return n + z;
    return n;
}

size_t dateAt(View s, size_t i) {
    size_t n = 0;
    for (const char* f : { "dddd-dd-dd", "dddd/dd/dd", "dd/dd/dddd", "dd-dd-dddd", "dd.dd.dddd" })
        if ((n = shape(s, i, f)) != 0) break;
    if (!n && (n = shape(s, i, "dd/aaa/dddd")) != 0 && !month(s, i + 3)) n = 0;
    if (n) {
        char16_t c = get(s, i + n);
        if (c == u'T' || c == u' ' || c == u':')
            if (size_t t = timeAt(s, i + n + 1)) return n + 1 + t;
        return digit(c) ? 0 : n;
    }
    // "Jan  1 12:00:00", com dia da semana antes ou ano depois.
    size_t w = shape(s, i, "aaa aaa sd ") && month(s, i + 4) ? 4 : 0;
    if (month(s, i + w) && shape(s, i + w, "aaa sd "))
        if (size_t t = timeAt(s, i + w + 7)) {
            n = w + 7 + t;
            return n + shape(s, i + n, " dddd");
        }
    return timeAt(s, i);
}

struct Word { View name; Level level; };
constexpr Word kLevels[] = {
    { u"trace", Level::Debug }, { u"verbose", Level::Debug }, { u"debug", Level::Debug },
    { u"info", Level::Info }, { u"information", Level::Info }, { u"informa\u00E7\u00E3o", Level::Info }, { u"notice", Level::Info },
    { u"warn", Level::Warning }, { u"warning", Level::Warning }, { u"aviso", Level::Warning }, { u"aten\u00E7\u00E3o", Level::Warning },
    { u"alerta", Level::Warning },
    { u"error", Level::Error }, { u"err", Level::Error }, { u"erro", Level::Error }, { u"fatal", Level::Error },
    { u"critical", Level::Error }, { u"crit", Level::Error }, { u"cr\u00EDtico", Level::Error }, { u"severe", Level::Error },
    { u"alert", Level::Error }, { u"emerg", Level::Error }, { u"panic", Level::Error }, { u"falha", Level::Error },
};

// Em maiúsculas, vale em qualquer lugar; senão só junto de um delimitador: "[error]", "level=warn", "Erro:".
Level levelAt(View s, size_t a, size_t b) {
    if (b - a > 11) return Level::None;
    bool upper = true;
    std::u16string w;
    for (size_t i = a; i < b; ++i) {
        w.push_back(lower(s[i]));
        upper = upper && w.back() != s[i];
    }
    if (!upper) {
        char16_t before = a ? s[a - 1] : u'\0', after = get(s, b);
        if (after != u':' && after != u']' && before != u'=' && before != u'[') return Level::None;
    }
    for (const Word& l : kLevels)
        if (l.name == w) return l.level;
    return Level::None;
}

Style styleOf(Level l) { return static_cast<Style>(static_cast<int>(Style::Debug) + static_cast<int>(l) - 1); }

// Número isolado: inteiro, decimal, com expoente, hexadecimal com 0x ou endereço IP.
size_t numberAt(View s, size_t i) {
    size_t k = i;
    if ((s[k] == u'-' || s[k] == u'+') && digit(get(s, k + 1))) ++k;
    if (!digit(get(s, k))) return 0;
    if (s[k] == u'0' && lower(get(s, k + 1)) == u'x') {
        size_t h = k + 2;
        while (digit(get(s, h)) || (lower(get(s, h)) >= u'a' && lower(get(s, h)) <= u'f')) ++h;
        return h > k + 2 && !word(get(s, h)) ? h - i : 0;
    }
    while (digit(get(s, k)) || ((s[k] == u'.' || s[k] == u',') && digit(get(s, k + 1)))) if (++k >= s.size()) break;
    char16_t e = lower(get(s, k));
    if (e == u'e' || e == u'd') {   // "d" é o expoente de precisão dupla do Fortran
        size_t x = k + 1;
        if (get(s, x) == u'+' || get(s, x) == u'-') ++x;
        if (digit(get(s, x))) {
            while (digit(get(s, x))) ++x;
            k = x;
        }
    }
    // Aceita unidade logo depois ("15ms", "3%"), mas não um identificador ("3a7f").
    size_t u = k;
    while (letter(get(s, u))) ++u;
    return u - k <= 3 && !digit(get(s, u)) && get(s, u) != u'_' ? k - i : 0;
}

} // namespace

Level colorLog(View s, std::vector<Style>& out) {
    out.assign(s.size(), Style::Text);
    Level level = Level::None;
    auto paint = [&](size_t a, size_t b, Style st) { std::fill(out.begin() + static_cast<ptrdiff_t>(a), out.begin() + static_cast<ptrdiff_t>(b), st); };
    size_t bracket = 0;   // fim do trecho entre colchetes em que estamos
    for (size_t i = 0; i < s.size();) {
        char16_t c = s[i];
        bool fresh = i == 0 || !word(s[i - 1]);
        size_t n = 0;
        if (fresh && (digit(c) || letter(c)) && (n = dateAt(s, i)) != 0) {
            paint(i, i + n, Style::Date);
        } else if (letter(c)) {
            for (n = 1; word(get(s, i + n));) ++n;
            Level l = levelAt(s, i, i + n);
            if (l != Level::None) {
                paint(i, i + n, styleOf(l));
                if (level == Level::None) level = l;
            } else if (i < bracket) {
                paint(i, i + n, Style::Source);
            }
        } else if (c == u'"') {
            size_t e = s.find(u'"', i + 1);
            if (e != View::npos) {
                n = e + 1 - i;
                paint(i, i + n, Style::String);
            }
        } else if (c == u'[') {
            size_t e = s.find(u']', i + 1);
            if (e != View::npos && e - i <= 80) bracket = e;
        } else if (fresh && (n = numberAt(s, i)) != 0) {
            paint(i, i + n, i < bracket ? Style::Source : Style::Number);
        } else if (digit(c)) {
            for (n = 1; word(get(s, i + n));) ++n;   // identificador que começa com dígito
        }
        i += n ? n : 1;
    }
    return level;
}

void colorCsv(View s, char16_t sep, bool more, CsvState& st, std::vector<Style>& out) {
    out.resize(s.size());
    bool start = !st.quoted;   // as aspas só abrem um campo no começo dele
    for (size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<Style>(static_cast<uint32_t>(Style::Column0) + st.column % 8);
        if (st.quoted) {
            if (s[i] != u'"') continue;
            if (get(s, i + 1) == u'"') { out[i + 1] = out[i]; ++i; }
            else st.quoted = false;
        } else if (s[i] == sep) {
            ++st.column;
            start = true;
        } else {
            if (s[i] == u'"' && start) st.quoted = true;
            if (s[i] != u' ') start = false;
        }
    }
    if (!st.quoted && !more) st.column = 0;
}

char16_t csvSeparator(const std::vector<std::u16string>& lines) {
    std::vector<Style> tmp;
    for (char16_t sep : { u'\t', u';', u'|', u',' }) {
        // Colunas por registro, contando só os registros completos.
        std::vector<uint32_t> cols;
        CsvState st;
        uint32_t n = 0;
        for (const auto& l : lines) {
            if (l.empty() && !st.quoted) continue;
            colorCsv(l, sep, true, st, tmp);
            n = st.column;
            if (!st.quoted) { cols.push_back(n); st = CsvState(); }
        }
        if (cols.empty()) continue;
        std::vector<uint32_t> sorted = cols;
        std::nth_element(sorted.begin(), sorted.begin() + static_cast<ptrdiff_t>(sorted.size() / 2), sorted.end());
        uint32_t usual = sorted[sorted.size() / 2];
        auto same = static_cast<size_t>(std::count(cols.begin(), cols.end(), usual));
        if (usual && same * 10 >= cols.size() * 8) return sep;
    }
    return 0;
}

Mode guessMode(View ext, const std::vector<std::u16string>& lines, char16_t& sep) {
    sep = 0;
    if (ext == u".csv" || ext == u".tsv" || ext == u".tab") {
        sep = csvSeparator(lines);
        if (!sep) sep = ext == u".csv" ? u',' : u'\t';
        return Mode::Csv;
    }
    if (ext == u".log") return Mode::Log;
    if (!ext.empty() && ext != u".txt" && ext != u".out" && ext != u".dat" && ext != u".err") return Mode::Plain;
    size_t filled = 0, dated = 0;
    std::vector<Style> st;
    for (const auto& l : lines) {
        if (l.empty()) continue;
        ++filled;
        Level level = colorLog(l, st);
        size_t head = std::min<size_t>(st.size(), 40);
        if (level != Level::None || std::find(st.begin(), st.begin() + static_cast<ptrdiff_t>(head), Style::Date) != st.begin() + static_cast<ptrdiff_t>(head)) ++dated;
    }
    sep = filled >= 3 ? csvSeparator(lines) : u'\0';
    // Uma vírgula por linha é comum em texto corrido.
    if (sep == u',' && std::count(lines[0].begin(), lines[0].end(), u',') < 2) sep = 0;
    if (sep) return Mode::Csv;
    return filled && dated * 2 >= filled ? Mode::Log : Mode::Plain;
}

} // namespace text
