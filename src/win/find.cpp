// Barra de busca e de "ir para linha", e a busca em fatias.
#include "app.hpp"
#include "../res/resource.h"
#include <algorithm>

namespace text {

namespace {

int px(int v) { return MulDiv(v, g.dpi, 96); }

void setNote(const wchar_t* s) {
    g.note = s;
    updateStatus();
}

std::wstring editText() {
    std::wstring s(static_cast<size_t>(GetWindowTextLengthW(g.edit)) + 1, L'\0');
    s.resize(static_cast<size_t>(GetWindowTextW(g.edit, s.data(), static_cast<int>(s.size()))));
    return s;
}

Caret caretAt(File& f, uint64_t off) {
    // off é o fim ou o começo de uma ocorrência; o byte anterior ao fim está no mesmo trecho.
    RowPos r;
    if (!g.index.rowAt(f, off, r)) return {};
    std::vector<Row> row = g.index.read(f, r.row, 1);
    if (row.empty()) return {};
    return { r.row, static_cast<uint32_t>(decodeRow(row[0].bytes, static_cast<size_t>(off - r.off)).size()) };
}

void found(File& f, uint64_t off, size_t len) {
    bool wrapped = g.find.wrapped;
    cancelFind();
    Caret a = caretAt(f, off), b;
    RowPos ra, rb;
    size_t unit = g.enc.enc == Encoding::Utf16LE || g.enc.enc == Encoding::Utf16BE ? 2 : 1;
    if (g.index.rowAt(f, off + len - unit, rb) && g.index.rowAt(f, off, ra)) {
        std::vector<Row> row = g.index.read(f, rb.row, 1);
        if (!row.empty()) b = { rb.row, static_cast<uint32_t>(decodeRow(row[0].bytes, static_cast<size_t>(off + len - rb.off)).size()) };
    }
    reveal(a, b);
    g.hitOff = off;
    g.hitValid = true;
    setNote(wrapped ? (g.find.back ? L"Continuou do fim" : L"Continuou do começo") : L"");
}

} // namespace

void createBar() {
    auto make = [](const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
        return CreateWindowExW(0, cls, text, WS_CHILD | style, 0, 0, 0, 0, g.wnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g.inst, nullptr);
    };
    g.label = make(L"STATIC", L"", SS_RIGHT | SS_CENTERIMAGE, IDC_BAR_LABEL);
    g.edit = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_BAR_EDIT);
    g.matchCase = make(L"BUTTON", L"Diferenciar maiúsculas", WS_TABSTOP | BS_AUTOCHECKBOX, IDC_BAR_CASE);
    g.go = make(L"BUTTON", L"", WS_TABSTOP, IDC_BAR_GO);
}

int barHeight() { return g.barOpen ? px(34) : 0; }

void placeBar(int width, int bottom) {
    int y = bottom - barHeight() + px(5), h = px(24), x = px(6);
    auto put = [&](HWND w, int cx, bool show) {
        SetWindowPos(w, nullptr, x, y, cx, h, SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        if (show) x += cx + px(8);
    };
    int edit = g.barGoto ? px(120) : std::clamp(width - px(390), px(80), px(420));
    put(g.label, px(90), g.barOpen);
    put(g.edit, edit, g.barOpen);
    put(g.go, px(80), g.barOpen);
    put(g.matchCase, px(170), g.barOpen && !g.barGoto);
}

void openBar(bool gotoLine) {
    if (g.path.empty()) return;
    bool change = !g.barOpen || g.barGoto != gotoLine;
    g.barOpen = true;
    g.barGoto = gotoLine;
    SetWindowTextW(g.label, gotoLine ? L"Ir para linha:" : L"Localizar:");
    SetWindowTextW(g.go, gotoLine ? L"Ir" : L"Próxima");
    if (change) SetWindowTextW(g.edit, L"");
    // Aproveita uma seleção curta, dentro de uma linha.
    if (!gotoLine && hasSelection() && g.selFrom.row == g.selTo.row) {
        bool big;
        std::u16string s = selectedText(kMaxRow, big);
        if (!s.empty() && s.size() <= 200) SetWindowTextW(g.edit, reinterpret_cast<const wchar_t*>(s.c_str()));
    }
    RECT r;
    GetClientRect(g.wnd, &r);
    SendMessageW(g.wnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(r.right, r.bottom));
    SetFocus(g.edit);
    SendMessageW(g.edit, EM_SETSEL, 0, -1);
}

void closeBar() {
    if (g.find.active) { cancelFind(); setNote(L"Busca cancelada"); return; }
    if (!g.barOpen) return;
    g.barOpen = false;
    SetFocus(g.wnd);
    RECT r;
    GetClientRect(g.wnd, &r);
    SendMessageW(g.wnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(r.right, r.bottom));
}

void barEnter(bool back) {
    if (!g.barGoto) { findNext(back); return; }
    uint64_t n = 0;
    for (wchar_t c : editText())
        if (c >= L'0' && c <= L'9' && n < (1ull << 58)) n = n * 10 + static_cast<uint64_t>(c - L'0');
    if (!n) return;
    closeBar();
    gotoLine(n);
}

void gotoLine(uint64_t line) {
    g.goLine = 0;
    if (!g.index.lines()) return;
    if (line > g.index.lines() && g.working) {
        g.goLine = line;   // ainda não indexada: workSlice e finishIndex voltam aqui
        g.goEnd = false;
        setNote(L"Indo para a linha; aguardando a indexação");
        return;
    }
    File f(g.path);
    RowPos r;
    if (!g.index.lineStart(f, std::min(line, g.index.lines()) - 1, r)) return;
    clearSelection();
    std::vector<Row> row = g.index.read(f, r.row, 1);
    if (row.empty()) return;
    reveal({ r.row, 0 }, { r.row, static_cast<uint32_t>(decodeRow(row[0].bytes).size()) });
}

void findNext(bool back) {
    if (g.path.empty()) return;
    std::wstring s = g.barGoto ? L"" : editText();
    if (s.empty()) { openBar(false); return; }
    FindJob& j = g.find;
    j.pattern = Pattern({ reinterpret_cast<const char16_t*>(s.data()), s.size() }, g.enc.enc,
                        SendMessageW(g.matchCase, BM_GETCHECK, 0, 0) == BST_CHECKED);
    j.back = back;
    j.wrapped = false;
    // Parte da última ocorrência; se a seleção mudou, da linha dela; sem seleção, do topo da tela.
    uint64_t step = g.enc.enc == Encoding::Utf16LE || g.enc.enc == Encoding::Utf16BE ? 2 : 1;
    if (g.hitValid) {
        j.origin = back ? g.hitOff : g.hitOff + step;
    } else {
        File f(g.path);
        RowPos r;
        if (!g.index.rowPos(f, hasSelection() ? std::min(g.selFrom, g.selTo).row : g.top.row, r)) { setNote(L"Não encontrado"); return; }
        j.origin = r.off;
    }
    j.at = j.origin;
    j.active = true;
    g.note.clear();
    updateWorkTimer();
    findSlice();
}

void cancelFind() {
    g.find.active = false;
    updateWorkTimer();
}

// Avança a busca por alguns milissegundos.
void findSlice() {
    FindJob& j = g.find;
    if (!j.active) return;
    ULONGLONG t0 = GetTickCount64();
    File f(g.path);
    if (!f.ok()) { cancelFind(); setNote(L"Busca interrompida: arquivo indisponível"); return; }
    static std::vector<char> buf;
    const uint64_t start = g.enc.bom, over = j.pattern.maxLen();
    do {
        const uint64_t end = g.index.pos();
        size_t len = 0;
        if (!j.back) {
            // Examina inícios em [at, stop).
            uint64_t stop = j.wrapped ? std::min(j.origin, end) : end;
            if (j.at >= stop) {
                if (j.wrapped) { cancelFind(); setNote(L"Não encontrado"); return; }
                if (g.working) break;   // espera a indexação
                j.wrapped = true;
                j.at = start;
                continue;
            }
            uint64_t n = std::min<uint64_t>(kBlock, stop - j.at);
            buf.resize(static_cast<size_t>(std::min(n + over, end - j.at)));
            size_t got = f.read(j.at, buf.data(), buf.size());
            size_t i = j.pattern.first(buf.data(), got, static_cast<size_t>(n), len);
            if (i != Pattern::npos) { found(f, j.at + i, len); return; }
            j.at += n;
        } else {
            // Examina inícios em [floor, at), do fim para o começo.
            uint64_t floor = j.wrapped ? j.origin : start;
            if (j.at <= floor) {
                if (j.wrapped) { cancelFind(); setNote(L"Não encontrado"); return; }
                if (g.working) break;
                j.wrapped = true;
                j.at = end;
                continue;
            }
            uint64_t n = std::min<uint64_t>(kBlock, j.at - floor), a = j.at - n;
            buf.resize(static_cast<size_t>(std::min(n + over, end - a)));
            size_t got = f.read(a, buf.data(), buf.size());
            size_t i = j.pattern.last(buf.data(), got, static_cast<size_t>(n), len);
            if (i != Pattern::npos) { found(f, a + i, len); return; }
            j.at = a;
        }
    } while (GetTickCount64() - t0 < kSliceMs);
    updateStatus();
}

} // namespace text
