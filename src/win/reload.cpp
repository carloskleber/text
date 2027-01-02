// Indexação em fatias e recarga automática.
#include "app.hpp"
#include <algorithm>

namespace text {

namespace {

constexpr uint64_t kAlwaysRebuild = 64ull * 1024 * 1024;   // até este tamanho, refaz o índice a cada mudança

std::wstring errorText(DWORD code) {
    wchar_t buf[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, buf, 512, nullptr);
    return n ? std::wstring(buf, n) : L"Erro " + std::to_wstring(code);
}

void setWorking(bool on) {
    g.working = on;
    updateWorkTimer();
}

// Modo de cor pelo nome e pelas primeiras linhas.
Mode pickMode(const std::string& head, Detected d, char16_t& sep) {
    std::u16string t = decode(std::string_view(head).substr(std::min<size_t>(d.bom, head.size())), d.enc, true);
    std::vector<std::u16string> lines;
    for (size_t a = 0; a < t.size() && lines.size() < 50;) {
        size_t b = t.find(u'\n', a);
        if (b == std::u16string::npos) {
            if (head.size() == 64 * 1024 && !lines.empty()) break;   // última linha cortada
            b = t.size();
        }
        lines.push_back(t.substr(a, b - a));
        if (!lines.back().empty() && lines.back().back() == u'\r') lines.back().pop_back();
        a = b + 1;
    }
    std::u16string ext;
    size_t dot = g.path.find_last_of(L".\\/");
    if (dot != std::wstring::npos && g.path[dot] == L'.')
        for (wchar_t c : g.path.substr(dot)) ext.push_back(static_cast<char16_t>(c >= L'A' && c <= L'Z' ? c + 32 : c));
    Mode m = guessMode(ext, lines, sep);
    if (g.autoMode) return m;
    if (g.mode == Mode::Csv && !sep) sep = csvSeparator(lines);
    if (!sep) sep = u',';
    return g.mode;
}

// Indexa o arquivo desde o começo. fresh: descarta o que está na tela em vez de trocar no fim.
void startIndex(File& f, const FileInfo& info, bool onlyGrew, bool fresh) {
    std::string head(64 * 1024, '\0');
    head.resize(f.read(0, head.data(), head.size()));
    Detected d = g.autoEnc ? detect(head) : Detected{ g.enc.enc, bomSize(head, g.enc.enc) };
    char16_t sep = 0;
    Mode mode = pickMode(head, d, sep);
    g.target = info;
    g.onlyGrew = onlyGrew;
    if (fresh) {
        cancelFind();
        clearSelection();
        g.enc = d;
        g.mode = mode;
        g.sep = sep;
        g.index = LineIndex(d.enc, d.bom);
        g.next.reset();
        g.viewValid = false;
        g.maxWidth = 0;
    } else {
        g.nextEnc = d;
        g.nextMode = mode;
        g.nextSep = sep;
        g.next = std::make_unique<LineIndex>(d.enc, d.bom);
    }
    setWorking(true);
}

void swapIndex() {
    if (!g.onlyGrew || g.enc.enc != g.nextEnc.enc) {
        cancelFind();
        clearSelection();
    }
    g.index = std::move(*g.next);
    g.next.reset();
    g.enc = g.nextEnc;
    g.mode = g.nextMode;
    g.sep = g.nextSep;
    g.maxWidth = 0;
}

void finishIndex(File& f) {
    if (g.next) swapIndex();
    g.snap.take(f, g.target, g.index.pos());
    setWorking(false);
    if (g.goLine) {
        gotoLine(g.goLine);
    } else if (g.goEnd || g.follow) {
        g.top = g.anchor = maxTop();
        g.follow = g.top > Pos{} || g.follow;
    } else {
        g.top = g.anchor;
    }
    g.goEnd = false;
    refresh();
}

} // namespace

void workSlice() {
    if (!g.working) return;
    ULONGLONG t0 = GetTickCount64();
    File f(g.path);
    // Ficou ilegível no meio da leitura: desiste desta passagem; a consulta periódica recomeça.
    auto giveUp = [] {
        g.next.reset();
        setWorking(false);
        g.snap = Snapshot();
        g.unavailable = true;
        updateStatus();
    };
    if (!f.ok()) { giveUp(); return; }
    static std::vector<char> buf(kBlock);
    bool firstScreen = !g.next && g.index.rows() <= g.top.row + pageLines();
    do {
        LineIndex& ix = g.next ? *g.next : g.index;
        uint64_t before = ix.pos();
        uint64_t left = g.target.size > before ? g.target.size - before : 0;
        size_t got = f.read(before, buf.data(), static_cast<size_t>(std::min<uint64_t>(left, buf.size())));
        if (f.error()) { giveUp(); return; }
        ix.feed(buf.data(), got);
        if (ix.pos() == before) { finishIndex(f); return; }
        // Numa recarga grande, mostra o conteúdo novo assim que ele alcança a tela.
        if (g.next && !g.follow && !g.goEnd && g.next->rows() > g.anchor.row + pageLines()) {
            swapIndex();
            g.top = g.anchor;
            refresh();
        }
        if (firstScreen) break;
    } while (GetTickCount64() - t0 < kSliceMs);
    if (firstScreen) refresh();
    if (g.goLine && !g.next && g.index.lines() > g.goLine) gotoLine(g.goLine);
    static ULONGLONG shown = 0;
    if (GetTickCount64() - shown > 100) {
        shown = GetTickCount64();
        // A coluna de números pode alargar com o total de linhas.
        static int width = 0;
        if (gutter() != width) {
            width = gutter();
            if (g.wrap) refresh(); else InvalidateRect(g.pane, nullptr, FALSE);
        }
        updateBars();
        updateStatus();
    }
}

void poll() {
    if (g.path.empty() || g.working) return;
    File f(g.path);
    FileInfo now;
    if (!f.info(now)) {
        if (!g.unavailable) { g.unavailable = true; updateStatus(); }
        return;
    }
    if (g.unavailable) { g.unavailable = false; updateStatus(); }
    Change c = g.snap.compare(f, now);
    if (c == Change::None) { g.emptied = false; return; }
    // Quem regrava costuma truncar antes: espera mais uma consulta antes de aceitar o arquivo vazio.
    if (now.size == 0 && g.index.rows() && !g.emptied) { g.emptied = true; return; }
    g.emptied = false;
    bool grew = c == Change::Grown;
    // Arquivo que cabia na tela e cresceu: o fim estava visível, então continua visível.
    if (grew && maxTop() == Pos{} && g.anchor == Pos{}) g.goEnd = true;
    if (grew && now.size > kAlwaysRebuild) {
        g.target = now;
        setWorking(true);
    } else {
        startIndex(f, now, grew, false);
    }
}

void reload(bool fresh) {
    if (g.path.empty()) return;
    File f(g.path);
    FileInfo now;
    if (!f.info(now)) { g.unavailable = true; updateStatus(); return; }
    g.unavailable = false;
    startIndex(f, now, false, fresh);
}

bool openFile(const std::wstring& name) {
    static wchar_t full[32768];
    DWORD n = GetFullPathNameW(name.c_str(), 32768, full, nullptr);
    std::wstring path = n && n < 32768 ? full : name;
    File f(path);
    FileInfo info;
    if (!f.info(info)) {
        DWORD e = f.error() ? f.error() : GetLastError();
        MessageBoxW(g.wnd, (L"Não foi possível abrir o arquivo:\n" + path + L"\n\n" + errorText(e)).c_str(), L"TextASAP", MB_ICONWARNING);
        return false;
    }
    g.path = path;
    size_t slash = path.find_last_of(L"\\/");
    SetWindowTextW(g.wnd, (path.substr(slash == std::wstring::npos ? 0 : slash + 1) + L" - TextASAP").c_str());
    startIndex(f, info, false, true);
    workSlice();
    return true;
}

} // namespace text
