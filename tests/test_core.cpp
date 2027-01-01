#include "check.hpp"
#include "core/change.hpp"
#include "core/encoding.hpp"
#include "core/lineindex.hpp"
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

LineIndex build(const std::string& s, size_t chunk, Encoding e = Encoding::Utf8, uint64_t start = 0) {
    LineIndex ix(e, start);
    while (ix.pos() < s.size()) {
        uint64_t before = ix.pos();
        ix.feed(s.data() + before, std::min<size_t>(chunk, s.size() - static_cast<size_t>(before)));
        if (ix.pos() == before) break;
    }
    return ix;
}

std::string utf16(std::u16string_view t, bool be) {
    std::string s;
    for (char16_t c : t) {
        char hi = static_cast<char>(c >> 8), lo = static_cast<char>(c & 0xFF);
        s += be ? hi : lo;
        s += be ? lo : hi;
    }
    return s;
}

} // namespace

TEST_CASE("indice: finais de linha") {
    for (size_t chunk : { 1, 2, 3, 100 }) {
        Mem m("um\r\ndois\n\ntr\r\xC3\xAAs");
        LineIndex ix = build(m.s, chunk);
        CHECK(ix.rows() == 4);
        CHECK(ix.lines() == 4);
        auto r = ix.read(m, 0, 10);
        REQUIRE(r.size() == 4);
        CHECK(r[0].bytes == "um");
        CHECK(r[1].bytes == "dois");
        CHECK(r[2].bytes.empty());
        CHECK(r[3].bytes == "tr\r\xC3\xAAs");
        CHECK(r[3].line == 3);
    }
    CHECK(build("", 1).rows() == 0);
    CHECK(build("a\n", 1).rows() == 1);
    CHECK(build("\n", 1).rows() == 1);
}

TEST_CASE("indice: qualquer linha de um arquivo maior") {
    std::string s;
    std::vector<std::string> want;
    for (int i = 0; i < 20000; ++i) {
        want.push_back("linha " + std::to_string(i) + std::string(static_cast<size_t>(i * 7 % 90), 'x'));
        s += want.back() + (i % 3 ? "\n" : "\r\n");
    }
    Mem m(s);
    LineIndex ix = build(s, 4099);
    CHECK(ix.rows() == 20000);
    for (uint64_t first : { 0, 1, 1023, 1024, 1025, 9999, 19990 }) {
        auto r = ix.read(m, first, 50);
        CHECK(r.size() == std::min<uint64_t>(50, 20000 - first));
        for (size_t k = 0; k < r.size(); ++k) CHECK(r[k].bytes == want[first + k] && r[k].line == first + k);
    }
    CHECK(ix.read(m, 20000, 5).empty());
}

TEST_CASE("indice: linha longa dividida sem partir caractere") {
    // 1 byte + 2 por caractere: o limite de 64 KB cai no meio de um "é".
    std::string big = "x";
    for (int i = 0; i < 100000; ++i) big += "\xC3\xA9";
    Mem m("a\n" + big + "\r\nfim\n");
    for (size_t chunk : { 1000, 65536, 1 << 20 }) {
        LineIndex ix = build(m.s, chunk);
        CHECK(ix.lines() == 3);
        auto r = ix.read(m, 0, 100);
        REQUIRE(r.size() == ix.rows());
        std::string joined;
        for (auto& x : r) {
            CHECK(validUtf8(x.bytes));
            CHECK(x.bytes.size() <= kMaxRow + 3);
            if (x.line == 1) joined += x.bytes;
        }
        CHECK(joined == big);
        CHECK(!r[1].continued);
        CHECK(r[2].continued);
        CHECK(r.back().bytes == "fim" && r.back().line == 2 && !r.back().continued);
        CHECK(ix.read(m, 3, 1).at(0).bytes == r[3].bytes);
    }
    // Quebra exatamente no limite: não cria um trecho vazio.
    for (const char* nl : { "\n", "\r\n" }) {
        std::string s = std::string(kMaxRow, 'a') + nl + "b";
        CHECK(build(s, 777).rows() == 2);
        CHECK(build(s, 777).lines() == 2);
        Mem e(s);
        CHECK(build(s, 777).read(e, 0, 1).at(0).bytes.size() == kMaxRow);
    }
}

TEST_CASE("indice: crescimento equivale a indexar tudo") {
    std::string s;
    for (int i = 0; i < 3000; ++i) s += "registro " + std::to_string(i) + "\n";
    for (size_t cut : { size_t{ 0 }, size_t{ 5 }, size_t{ 11 }, s.size() / 2, s.size() - 1 }) {
        LineIndex ix = build(s.substr(0, cut), 500);
        ix.feed(s.data() + cut, s.size() - cut);
        Mem m(s);
        CHECK(ix.rows() == 3000);
        CHECK(ix.read(m, 2999, 1).at(0).bytes == "registro 2999");
    }
}

TEST_CASE("indice: UTF-16") {
    for (bool be : { false, true }) {
        // U+0A00 e U+000D0A contêm o byte 0x0A sem ser quebra de linha.
        Mem m((be ? "\xFE\xFF" : "\xFF\xFE") + utf16(u"a\u0A0Ab\r\n\u010A\u0A00c\nfim", be) + "z");
        Encoding e = be ? Encoding::Utf16BE : Encoding::Utf16LE;
        for (size_t chunk : { 2, 3, 64 }) {
            LineIndex ix = build(m.s, chunk, e, 2);
            CHECK(ix.pos() == m.s.size() - 1);
            auto r = ix.read(m, 0, 9);
            REQUIRE(r.size() == 3);
            CHECK(decode(r[0].bytes, e, true) == u"a\u0A0Ab");
            CHECK(decode(r[1].bytes, e, true) == u"\u010A\u0A00c");
            CHECK(decode(r[2].bytes, e, true) == u"fim");
        }
    }
}

TEST_CASE("indice: arquivo encolheu depois de indexado") {
    std::string s;
    for (int i = 0; i < 1000; ++i) s += "abc\n";
    LineIndex ix = build(s, 999);
    Mem m(s.substr(0, 10));
    CHECK(ix.read(m, 500, 10).empty());
    CHECK(ix.read(m, 0, 10).size() < 10);
}

TEST_CASE("codificacao: deteccao") {
    CHECK(detect("").enc == Encoding::Utf8);
    CHECK(detect("abc").enc == Encoding::Utf8);
    CHECK(detect("\xEF\xBB\xBF" "abc").bom == 3);
    CHECK(detect("a\xE7\xE3o").enc == Encoding::Cp1252);
    CHECK(detect("a\xC3\xA7\xC3\xA3o").enc == Encoding::Utf8);
    CHECK(detect("a\xC3\xA7\xC3").enc == Encoding::Utf8);   // amostra cortada no meio
    CHECK(detect(utf16(u"texto sem BOM", false)).enc == Encoding::Utf16LE);
    CHECK(detect(utf16(u"texto sem BOM", true)).enc == Encoding::Utf16BE);
}

TEST_CASE("codificacao: conversao") {
    CHECK(decode("a\xC3\xA7\xC3\xA3o \xE2\x82\xAC \xF0\x9F\x98\x80", Encoding::Utf8, true) == u"ação € \U0001F600");
    CHECK(decode("a\xE7\xE3o \x80", Encoding::Utf8, true) == u"ação €");
    CHECK(decode("a\xE7\xE3o", Encoding::Utf8, false) == u"a\uFFFD\uFFFDo");
    CHECK(!validUtf8("\xC0\x80"));
    CHECK(!validUtf8("\xED\xA0\x80"));
    CHECK(!validUtf8("\xF4\x90\x80\x80"));
}

TEST_CASE("desenho: colunas") {
    Layout l = layout(u"a\tb\x01");
    CHECK(l.text == u"a       b\u00B7");
    CHECK(l.width() == 10);
    CHECK(layout(u"12345678\tx").width() == 17);
    Layout w = layout(u"\U0001F600x");
    CHECK(w.col[2] == 2);
    CHECK(layout(u"e\u0301").width() == 1);
    CHECK(layout(u"").width() == 0);
}

TEST_CASE("mudancas no arquivo") {
    std::string a(10000, 'a');
    a += "fim\n";
    Mem m(a);
    FileInfo i{ a.size(), 1, 7, 1 };
    Snapshot s;
    s.take(m, i, a.size());
    CHECK(s.compare(m, i) == Change::None);
    m.s += "novo\n";
    FileInfo g{ m.s.size(), 2, 7, 1 };
    CHECK(s.compare(m, g) == Change::Grown);
    FileInfo other = g;
    other.id = 8;
    CHECK(s.compare(m, other) == Change::Replaced);
    m.s[a.size() - 2] = 'X';
    CHECK(s.compare(m, g) == Change::Replaced);
    FileInfo touched = i;
    touched.time = 9;
    CHECK(s.compare(m, touched) == Change::Replaced);
    Snapshot e;
    Mem z("");
    e.take(z, FileInfo{ 0, 1, 7, 1 }, 0);
    z.s = "x";
    CHECK(e.compare(z, FileInfo{ 1, 2, 7, 1 }) == Change::Grown);
}
