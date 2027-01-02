#include "lineindex.hpp"
#include <algorithm>
#include <cstring>

namespace text {

LineIndex::LineIndex(Encoding enc, uint64_t start) : enc_(enc), at_{ start, start, 0, 0, false } {
    marks_.push_back({ start, 0, 0 });
}

// Percorre p[0..n) e chama onRow(anterior, fim) a cada trecho concluído; s já aponta para o seguinte.
// Devolver false em onRow interrompe.
template <class F>
void LineIndex::split(State& s, const char* p, size_t n, F onRow) const {
    const uint64_t base = s.pos;
    const bool wide = enc_ == Encoding::Utf16LE || enc_ == Encoding::Utf16BE;
    const int lo = enc_ == Encoding::Utf16BE ? 1 : 0;
    if (wide) n &= ~size_t{ 1 };
    size_t i = 0;
    auto byte = [&](size_t k) { return static_cast<unsigned char>(p[k]); };
    while (i < n) {
        uint64_t used = s.pos - s.start;
        bool newline = false;
        if (used < kMaxRow) {
            size_t room = static_cast<size_t>(std::min<uint64_t>(n - i, kMaxRow - used));
            size_t k = i, end = i + room;
            if (wide) {
                while (k < end && !(p[k + lo] == '\n' && p[k + 1 - lo] == 0)) k += 2;
                if (k < end) { newline = true; k += 2; }
            } else {
                const char* q = static_cast<const char*>(std::memchr(p + k, '\n', room));
                if (q) { newline = true; k = static_cast<size_t>(q - p) + 1; } else k = end;
            }
            i = k;
            s.pos = base + i;
            if (!newline) continue;
        } else {
            // Trecho cheio: avança até o começo do próximo caractere e corta. Um LF aqui encerra a linha.
            bool lf = wide ? p[i + lo] == '\n' && p[i + 1 - lo] == 0 : p[i] == '\n';
            bool crlf = wide ? p[i + lo] == '\r' && p[i + 1 - lo] == 0 : p[i] == '\r';
            bool middle = wide ? (byte(i + 1 - lo) & 0xFC) == 0xDC
                               : enc_ == Encoding::Utf8 && (byte(i) & 0xC0) == 0x80;
            if (lf) newline = true;
            if (lf || ((crlf || middle) && used < kMaxRow + 3)) {
                i += wide ? 2 : 1;
                s.pos = base + i;
                if (!lf) continue;
            }
        }
        State prev = s;
        s.start = s.pos;
        ++s.row;
        s.cont = !newline;
        if (newline) ++s.line;
        if (!onRow(prev, s.pos)) return;
    }
}

void LineIndex::feed(const char* p, size_t n) {
    split(at_, p, n, [this](const State&, uint64_t) {
        const Mark& m = marks_.back();
        if (at_.row - m.row >= kRowsPerMark || at_.start - m.off >= kBytesPerMark)
            marks_.push_back({ at_.start, at_.row, at_.line << 1 | (at_.cont ? 1u : 0u) });
        return true;
    });
}

// Parte da última marca em que before() vale e percorre os trechos até match(trecho, fim).
template <class M, class F>
bool LineIndex::locate(Source& src, M before, F match, RowPos& out) const {
    auto it = std::partition_point(marks_.begin() + 1, marks_.end(), before) - 1;
    State s{ it->off, it->off, it->row, it->lineCont >> 1, (it->lineCont & 1) != 0 };
    std::string buf;
    bool found = false;
    while (!found && s.pos < at_.pos) {
        buf.resize(static_cast<size_t>(std::min<uint64_t>(256 * 1024, at_.pos - s.pos)));
        size_t got = src.read(s.pos, buf.data(), buf.size());
        const uint64_t base = s.pos;
        split(s, buf.data(), got, [&](const State& r, uint64_t end) {
            found = match(r, end);
            if (found) out = { r.row, r.start };
            return !found;
        });
        if (s.pos == base) return false;
    }
    if (!found && s.pos > s.start && match(s, s.pos)) {   // última linha, sem quebra no fim
        out = { s.row, s.start };
        found = true;
    }
    return found;
}

bool LineIndex::rowAt(Source& src, uint64_t off, RowPos& out) const {
    return locate(src, [=](const Mark& m) { return m.off <= off; },
                  [=](const State& r, uint64_t end) { return off >= r.start && off < end; }, out);
}

bool LineIndex::rowPos(Source& src, uint64_t row, RowPos& out) const {
    return locate(src, [=](const Mark& m) { return m.row <= row; },
                  [=](const State& r, uint64_t) { return r.row == row; }, out);
}

bool LineIndex::lineStart(Source& src, uint64_t line, RowPos& out) const {
    return locate(src, [=](const Mark& m) { return m.lineCont <= line << 1; },
                  [=](const State& r, uint64_t) { return r.line == line && !r.cont; }, out);
}

std::vector<Row> LineIndex::read(Source& src, uint64_t first, size_t count) const {
    std::vector<Row> out;
    if (first >= rows() || !count) return out;
    auto it = std::upper_bound(marks_.begin(), marks_.end(), first,
                               [](uint64_t r, const Mark& m) { return r < m.row; }) - 1;
    State s{ it->off, it->off, it->row, it->lineCont >> 1, (it->lineCont & 1) != 0 };
    const uint64_t last = first + count;   // exclusivo
    std::string buf, tail;                 // tail: começo do trecho atual, de blocos anteriores
    auto add = [&](const State& r, std::string bytes) {
        // Retira o CRLF ou LF do fim.
        bool wide = enc_ == Encoding::Utf16LE || enc_ == Encoding::Utf16BE;
        size_t u = wide ? 2 : 1, lo = enc_ == Encoding::Utf16BE ? 1 : 0;
        for (char c : { '\n', '\r' }) {
            size_t z = bytes.size();
            if (z >= u && bytes[z - u + lo] == c && (!wide || bytes[z - 1 - lo] == 0)) bytes.resize(z - u);
            else break;
        }
        out.push_back({ std::move(bytes), r.line, r.cont });
    };
    size_t block = 64 * 1024;
    while (s.pos < at_.pos && s.row < last) {
        buf.resize(static_cast<size_t>(std::min<uint64_t>(block, at_.pos - s.pos)));
        size_t got = src.read(s.pos, buf.data(), buf.size());
        const uint64_t base = s.pos;
        split(s, buf.data(), got, [&](const State& r, uint64_t end) {
            if (r.row >= first) {
                size_t a = r.start > base ? static_cast<size_t>(r.start - base) : 0;
                add(r, tail + buf.substr(a, static_cast<size_t>(end - base) - a));
            }
            tail.clear();
            return s.row < last;
        });
        if (s.pos == base) return out;   // fim inesperado: o arquivo mudou ou ficou indisponível
        if (s.row >= first && s.row < last) {
            size_t a = s.start > base ? static_cast<size_t>(s.start - base) : 0;
            tail.append(buf, a, static_cast<size_t>(s.pos - base) - a);
        }
        block = 256 * 1024;
    }
    if (s.row >= first && s.row < last && s.pos > s.start) add(s, tail);
    return out;
}

} // namespace text
