// Busca, cores, quebra de linha e localização de linhas.
#include "check.hpp"
#include "core/color.hpp"
#include "core/lineindex.hpp"
#include "core/search.hpp"
#include <algorithm>
#include <cstring>

using namespace text;

namespace {

struct Mem : Source {
    std::string s;
    explicit Mem(std::string v) : s(std::move(v)) {}
    size_t read(uint64_t off, char* buf, size_t n) override {
        if (off >= s.size()) return 0;
        n = std::min<size_t>(n, s.size() - static_cast<size_t>(off));
        std::memcpy(buf, s.data() + off, n);
        return n;
    }
};

// Estilos como texto, uma letra por unidade.
std::string log(std::u16string_view s, Level* level = nullptr) {
    std::vector<Style> st;
    Level l = colorLog(s, st);
    if (level) *level = l;
    std::string out;
    for (Style x : st) out += ".DSN\"diwe"[static_cast<int>(x)];
    return out;
}

std::string csv(std::u16string_view s, char16_t sep, CsvState& st) {
    std::vector<Style> v;
    colorCsv(s, sep, false, st, v);
    std::string out;
    for (Style x : v) out += static_cast<char>('0' + static_cast<int>(x) - static_cast<int>(Style::Column0));
    return out;
}

Level levelOf(std::u16string_view s) { Level l; log(s, &l); return l; }

} // namespace

TEST_CASE("indice: trecho por byte, numero e linha") {
    std::string s;
    std::vector<uint64_t> start;
    for (int i = 0; i < 5000; ++i) { start.push_back(s.size()); s += "linha " + std::to_string(i) + "\n"; }
    start.push_back(s.size());
    s += std::string(200000, 'x') + "\nfim";
    Mem m(s);
    LineIndex ix;
    ix.feed(s.data(), s.size());
    RowPos r;
    for (uint64_t k : { 0, 1, 1023, 1024, 4999, 5000 }) {
        CHECK(ix.rowPos(m, k, r) && r.row == k && r.off == start[k]);
        CHECK(ix.rowAt(m, start[k], r) && r.row == k);
        CHECK(ix.rowAt(m, start[k] + 5, r) && r.row == k && r.off == start[k]);
        CHECK(ix.lineStart(m, k, r) && r.row == k);
    }
    CHECK(ix.rowAt(m, start[5000] + kMaxRow, r) && r.row == 5001 && r.off == start[5000] + kMaxRow);
    CHECK(ix.lineStart(m, 5001, r) && r.row == ix.rows() - 1);
    CHECK(ix.rowAt(m, s.size() - 1, r) && r.row == ix.rows() - 1);
    CHECK(!ix.rowAt(m, s.size(), r));
    CHECK(!ix.lineStart(m, 5002, r));
    CHECK(!LineIndex().lineStart(m, 0, r));
}

TEST_CASE("busca") {
    size_t len = 0;
    std::string s = "Erro: a\xC3\x87\xC3\x83O e A\xC3\xA7\xC3\xA3o";
    Pattern p(u"ação", Encoding::Utf8, false);
    CHECK(p.first(s.data(), s.size(), s.size(), len) == 6 && len == 6);
    CHECK(p.last(s.data(), s.size(), s.size(), len) == 15 && len == 6);
    CHECK(p.last(s.data(), s.size(), 15, len) == 6);
    CHECK(p.first(s.data(), s.size(), 6, len) == Pattern::npos);
    CHECK(Pattern(u"ação", Encoding::Utf8, true).first(s.data(), s.size(), s.size(), len) == Pattern::npos);
    CHECK(Pattern(u"ERRO", Encoding::Utf8, false).first(s.data(), s.size(), s.size(), len) == 0);
    CHECK(p.first(s.data(), 9, 9, len) == Pattern::npos);   // ocorrência cortada
    std::string c = "a\xE7\xE3o \x80";
    CHECK(Pattern(u"AÇÃO €", Encoding::Cp1252, false).first(c.data(), c.size(), c.size(), len) == 0 && len == 6);
    CHECK(Pattern(u"\u4E00", Encoding::Cp1252, false).first(c.data(), c.size(), c.size(), len) == Pattern::npos);
    std::string w("\0a\0b\0c", 6);   // "abc" em UTF-16 BE; fora de alinhamento pareceria LE
    CHECK(Pattern(u"B", Encoding::Utf16BE, false).last(w.data(), w.size(), w.size(), len) == 2 && len == 2);
    CHECK(Pattern(u"a", Encoding::Utf16LE, false).first(w.data(), w.size(), w.size(), len) == Pattern::npos);
    CHECK(Pattern(u"", Encoding::Utf8, false).empty());
    std::string e = "x\xF0\x9F\x98\x80";
    CHECK(Pattern(u"\U0001F600", Encoding::Utf8, false).first(e.data(), e.size(), e.size(), len) == 1 && len == 4);
    for (char16_t x = 1; x < 0x500; ++x) CHECK(otherCase(otherCase(x)) == x);
}

TEST_CASE("quebra de linha na tela") {
    auto w = [](std::u16string_view s, uint32_t cols) { return wrap(layout(s), cols); };
    using V = std::vector<uint32_t>;
    CHECK(w(u"", 10) == V({ 0 }));
    CHECK(w(u"abc def ghi", 11) == V({ 0 }));
    CHECK(w(u"abc def ghi", 8) == V({ 0, 8 }));
    CHECK(w(u"abc def ghi", 7) == V({ 0, 4 }));
    CHECK(w(u"abcdefghij", 4) == V({ 0, 4, 8 }));
    CHECK(w(u"ab cdefghij", 4) == V({ 0, 3, 7 }));
    for (uint32_t c = 1; c < 12; ++c) {
        Layout l = layout(u"um \u4E00\u4E00\u4E00 dois\ttres  quatrocentos");
        auto v = wrap(l, c);
        v.push_back(static_cast<uint32_t>(l.text.size()));
        for (size_t i = 1; i < v.size(); ++i) CHECK(v[i] > v[i - 1] && l.col[v[i]] - l.col[v[i - 1]] <= std::max(2u, c));
    }
    Layout t = layout(u"a\tb");
    CHECK(t.src[0] == 0 && t.src[1] == 1 && t.src[7] == 1 && t.src[8] == 2 && t.src[9] == 3);
}

TEST_CASE("cores: log") {
    CHECK(log(u"2027-01-01 12:00:00,123 [main] INFO x=15") == "DDDDDDDDDDDDDDDDDDDDDDD..SSSS..iiii...NN");
    CHECK(log(u"2027-01-01T12:00:00.123Z ok") == std::string(24, 'D') + "...");
    CHECK(log(u"Jan  1 12:00:00 host") == std::string(15, 'D') + ".....");
    CHECK(log(u"[10/Oct/2000:13:55:36 -0700] \"GET /\" 200") == "." + std::string(26, 'D') + ".." + std::string(7, '"') + ".NNN");
    CHECK(log(u"[Fri Sep 09 10:42:29.902022 2011]") == "." + std::string(31, 'D') + ".");
    CHECK(log(u"31/12/2026 23:59:59 x") == std::string(19, 'D') + "..");
    CHECK(log(u"r = 1.5D-03 e -2,5e+10") == "....NNNNNNN..." + std::string(8, 'N'));
    CHECK(log(u"ip 10.0.0.1 a1b2 3a7f9 0xFF 15ms") == "...NNNNNNNN............NNNN.NN..");
    CHECK(levelOf(u"[core:error] x") == Level::Error);
    CHECK(levelOf(u"level=warn x") == Level::Warning);
    CHECK(levelOf(u"Erro: arquivo") == Level::Error);
    CHECK(levelOf(u"ATENÇÃO ao nível") == Level::Warning);
    CHECK(levelOf(u"sem nenhum error aqui") == Level::None);
    CHECK(levelOf(u"INFO depois ERROR") == Level::Info);
    CHECK(levelOf(u"ERRORS") == Level::None);
    for (size_t n = 0; n < 40; ++n) log(std::u16string_view(u"[Fri Sep 09 10:42:29.902022 2011] -0x 1e+").substr(0, n));
}

TEST_CASE("cores: CSV") {
    CsvState st;
    CHECK(csv(u"a;1,5;\"x;y\";\"d\"\"e\"", u';', st) == "001111222222333333");
    CHECK(csv(u"a,\"linha 1", u',', st) == "0011111111");
    CHECK(st.quoted && st.column == 1);
    CHECK(csv(u"b, c\",d", u',', st) == "1111112");
    CHECK(!st.quoted && st.column == 0);
    CHECK(csv(u"5\" tubo,x", u',', st) == "000000001");   // aspas no meio do campo são literais
    CHECK(!st.quoted);
    CHECK(csv(u"0,1,2,3,4,5,6,7,8", u',', st) == "00112233445566770");
}

TEST_CASE("cores: escolha do modo") {
    char16_t sep;
    CHECK(guessMode(u".csv", { u"a;b", u"1,5;2,5" }, sep) == Mode::Csv && sep == u';');
    CHECK(guessMode(u".csv", { u"a,b", u"1,2" }, sep) == Mode::Csv && sep == u',');
    CHECK(guessMode(u".csv", { u"a,\"x", u"y\",2", u"c,d,3" }, sep) == Mode::Csv && sep == u',');
    CHECK(guessMode(u".csv", {}, sep) == Mode::Csv && sep == u',');
    CHECK(guessMode(u".log", { u"qualquer" }, sep) == Mode::Log);
    CHECK(guessMode(u".txt", { u"2027-01-01 12:00:00 INFO a", u"2027-01-01 12:00:01 INFO b" }, sep) == Mode::Log);
    CHECK(guessMode(u".txt", { u"a\tb", u"1\t2", u"3\t4" }, sep) == Mode::Csv && sep == u'\t');
    CHECK(guessMode(u".txt", { u"Olá, mundo", u"Sim, claro", u"Não, obrigado" }, sep) == Mode::Plain);
    CHECK(guessMode(u".txt", {}, sep) == Mode::Plain);
    CHECK(guessMode(u".cpp", { u"// 2027-01-01 12:00:00 INFO" }, sep) == Mode::Plain);
}
