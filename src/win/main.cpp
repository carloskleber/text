// Janela do TextASAP: desenho, rolagem, indexação em fatias e recarga automática.
//
// Tudo roda numa única thread. A indexação avança em fatias de poucos milissegundos quando não há
// mensagens, então a janela continua respondendo enquanto um arquivo grande é percorrido.
#include "file.hpp"
#include "../core/encoding.hpp"
#include "../core/lineindex.hpp"
#include "../core/version.hpp"
#include "../res/resource.h"
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>
#include <memory>

using namespace text;

namespace {

constexpr UINT_PTR kPollTimer = 1, kWorkTimer = 2;
constexpr UINT kPollMs = 500;
constexpr ULONGLONG kSliceMs = 8;
constexpr size_t kBlock = 1024 * 1024;
constexpr uint64_t kAlwaysRebuild = 64ull * 1024 * 1024;   // até este tamanho, refaz o índice a cada mudança
constexpr int kDefaultPt = 11, kMinPt = 6, kMaxPt = 48;

struct ViewRow {
    Layout text;
    uint64_t line;
    bool continued;
};

struct App {
    HINSTANCE inst{};
    HWND wnd{}, pane{}, status{};   // janela, área do texto (com as barras de rolagem) e barra de status
    HFONT font{};
    int dpi = 96, pt = kDefaultPt, cw = 8, ch = 16;
    bool numbers = true;

    std::wstring path;
    bool autoEnc = true;
    Detected enc;

    // Índice em uso e, numa recarga, o novo, que só o substitui quando já cobre a tela.
    LineIndex index;
    std::unique_ptr<LineIndex> next;
    Detected nextEnc;
    bool working = false;        // há indexação em andamento
    bool unavailable = false;
    bool emptied = false;        // a última consulta encontrou o arquivo vazio
    FileInfo target;             // estado do arquivo quando a indexação em andamento começou
    Snapshot snap;

    uint64_t top = 0;            // primeiro trecho na tela
    uint64_t anchor = 0;         // onde o usuário deixou a tela; sobrevive a um arquivo temporariamente menor
    bool follow = false;         // o usuário está no fim: acompanha o crescimento
    bool goEnd = false;          // ir ao fim assim que a indexação terminar
    uint32_t left = 0, maxWidth = 0;   // rolagem horizontal, em colunas
    std::vector<ViewRow> view;
    bool viewValid = false;
    int wheel = 0, hwheel = 0;
} g;

// ---------------------------------------------------------------- utilidades

std::wstring grouped(uint64_t n) {
    std::wstring s = std::to_wstring(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), 1, L'.');
    return s;
}

std::wstring sizeText(uint64_t n) {
    if (n < 1024) return std::to_wstring(n) + L" bytes";
    const wchar_t* unit[] = { L" KB", L" MB", L" GB", L" TB" };
    int u = 0;
    uint64_t tenths = n * 10 / 1024;
    while (tenths >= 10240 && u < 3) { tenths /= 1024; ++u; }
    return grouped(tenths / 10) + L"," + std::to_wstring(tenths % 10) + unit[u];
}

const wchar_t* encodingName(Encoding e) {
    static const wchar_t* n[] = { L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", L"Windows-1252" };
    return n[static_cast<int>(e)];
}

std::wstring errorText(DWORD code) {
    wchar_t buf[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, buf, 512, nullptr);
    return n ? std::wstring(buf, n) : L"Erro " + std::to_wstring(code);
}

// ---------------------------------------------------------------- preferências (%APPDATA%\TextASAP\config.ini)

std::wstring iniPath() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring dir = std::wstring(buf) + L"\\TextASAP";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

int getInt(const wchar_t* key, int def) {
    std::wstring ini = iniPath();
    return ini.empty() ? def : static_cast<int>(GetPrivateProfileIntW(L"exibicao", key, def, ini.c_str()));
}

void putInt(const wchar_t* key, int v) {
    std::wstring ini = iniPath();
    if (!ini.empty()) WritePrivateProfileStringW(L"exibicao", key, std::to_wstring(v).c_str(), ini.c_str());
}

void saveConfig() {
    putInt(L"fonte", g.pt);
    putInt(L"numeros", g.numbers);
    WINDOWPLACEMENT p{ sizeof p };
    if (!GetWindowPlacement(g.wnd, &p)) return;
    putInt(L"largura", p.rcNormalPosition.right - p.rcNormalPosition.left);
    putInt(L"altura", p.rcNormalPosition.bottom - p.rcNormalPosition.top);
    putInt(L"maximizada", p.showCmd == SW_SHOWMAXIMIZED);
}

// ---------------------------------------------------------------- geometria e rolagem

RECT textArea() {
    RECT r;
    GetClientRect(g.pane, &r);
    return r;
}

int gutter() {
    if (!g.numbers || g.path.empty()) return g.cw / 2;
    int digits = 1;
    for (uint64_t n = g.index.lines(); n >= 10; n /= 10) ++digits;
    return (std::max(digits, 4) + 2) * g.cw;
}

uint64_t pageRows() { return static_cast<uint64_t>(std::max<LONG>(1, textArea().bottom / g.ch)); }

uint32_t pageCols() {
    return static_cast<uint32_t>(std::max<LONG>(1, (textArea().right - gutter()) / g.cw));
}

uint64_t maxTop() {
    uint64_t rows = g.index.rows(), page = pageRows();
    return rows > page ? rows - page : 0;
}

uint32_t maxLeft() { return g.maxWidth > pageCols() ? g.maxWidth - pageCols() : 0; }

// A barra do Windows usa int: acima de 2^30 trechos, cada passo dela vale vários.
uint64_t barScale() { return (g.index.rows() >> 30) + 1; }

void updateBars() {
    SCROLLINFO s{ sizeof s, SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL };
    uint64_t k = barScale(), rows = g.index.rows();
    s.nMax = rows ? static_cast<int>((rows - 1) / k) : 0;
    s.nPage = static_cast<UINT>(std::max<uint64_t>(1, pageRows() / k));
    s.nPos = static_cast<int>(g.top / k);
    SetScrollInfo(g.pane, SB_VERT, &s, TRUE);
    s.nMax = g.maxWidth ? static_cast<int>(g.maxWidth - 1) : 0;
    s.nPage = pageCols();
    s.nPos = static_cast<int>(g.left);
    SetScrollInfo(g.pane, SB_HORZ, &s, TRUE);
}

void updateStatus() {
    std::wstring part[4];
    if (!g.path.empty()) {
        uint64_t line = g.viewValid && !g.view.empty() ? g.view[0].line + 1 : 0;
        part[0] = L"Linha " + grouped(line) + L" de " + grouped(g.index.lines());
        part[1] = sizeText(g.target.size);
        part[2] = encodingName(g.enc.enc);
        const LineIndex& ix = g.next ? *g.next : g.index;
        if (g.unavailable) part[3] = L"Arquivo indisponível; tentando de novo";
        else if (g.working && g.target.size)
            part[3] = L"Indexando " + std::to_wstring(std::min<uint64_t>(100, ix.pos() * 100 / g.target.size)) + L"%";
        else if (g.follow) part[3] = L"Acompanhando o fim";
    }
    for (int i = 0; i < 4; ++i) {
        // Só escreve o que mudou, para não piscar.
        wchar_t old[256] = L"";
        if (LOWORD(SendMessageW(g.status, SB_GETTEXTLENGTHW, static_cast<WPARAM>(i), 0)) < 256)
            SendMessageW(g.status, SB_GETTEXTW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(old));
        if (part[i] != old) SendMessageW(g.status, SB_SETTEXTW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(part[i].c_str()));
    }
}

void readView() {
    if (g.viewValid) return;
    g.view.clear();
    g.viewValid = true;
    if (!g.index.rows()) return;
    File f(g.path);
    if (!f.ok()) return;
    for (Row& r : g.index.read(f, g.top, static_cast<size_t>(pageRows() + 1))) {
        std::u16string s = decode(r.bytes, g.enc.enc, g.autoEnc);
        g.view.push_back({ layout(s), r.line, r.continued });
        g.maxWidth = std::max(g.maxWidth, g.view.back().text.width());
    }
}

// Conteúdo ou posição mudou: relê a tela e atualiza barras e status.
void refresh() {
    g.top = std::min(g.top, maxTop());
    g.viewValid = false;
    readView();
    g.left = std::min(g.left, maxLeft());
    updateBars();
    updateStatus();
    InvalidateRect(g.pane, nullptr, FALSE);
}

void scrollTo(uint64_t top) {
    top = std::min(top, maxTop());
    g.goEnd = false;
    g.anchor = top;
    g.follow = top > 0 && top == maxTop() && !g.working;
    if (top == g.top) { updateStatus(); return; }
    g.top = top;
    refresh();
}

void scrollBy(int64_t d) {
    if (d < 0) scrollTo(g.top - std::min<uint64_t>(g.top, static_cast<uint64_t>(-d)));
    else scrollTo(g.top + static_cast<uint64_t>(d));
}

void scrollEnd() {
    scrollTo(maxTop());
    g.goEnd = g.working;
}

void scrollCols(int64_t to) {
    uint32_t v = static_cast<uint32_t>(std::clamp<int64_t>(to, 0, maxLeft()));
    if (v == g.left) return;
    g.left = v;
    updateBars();
    InvalidateRect(g.pane, nullptr, FALSE);
}

// ---------------------------------------------------------------- indexação e recarga

void setWorking(bool on) {
    g.working = on;
    // Durante menus e arraste da barra de rolagem, quem roda é o laço do Windows; o timer mantém o avanço.
    if (on) SetTimer(g.wnd, kWorkTimer, 15, nullptr);
    else KillTimer(g.wnd, kWorkTimer);
}

Detected detectFile(File& f) {
    std::string head(64 * 1024, '\0');
    head.resize(f.read(0, head.data(), head.size()));
    if (g.autoEnc) return detect(head);
    return { g.enc.enc, bomSize(head, g.enc.enc) };
}

// Indexa o arquivo desde o começo. fresh: descarta o que está na tela em vez de trocar no fim.
void startIndex(File& f, const FileInfo& info, bool fresh) {
    Detected d = detectFile(f);
    g.target = info;
    if (fresh) {
        g.enc = d;
        g.index = LineIndex(d.enc, d.bom);
        g.next.reset();
        g.viewValid = false;
        g.maxWidth = 0;
    } else {
        g.nextEnc = d;
        g.next = std::make_unique<LineIndex>(d.enc, d.bom);
    }
    setWorking(true);
}

void swapIndex() {
    g.index = std::move(*g.next);
    g.next.reset();
    g.enc = g.nextEnc;
    g.maxWidth = 0;
}

void finishIndex(File& f) {
    if (g.next) swapIndex();
    g.snap.take(f, g.target, g.index.pos());
    setWorking(false);
    if (g.goEnd || g.follow) {
        g.top = g.anchor = maxTop();
        g.follow = g.top > 0 || g.follow;
    } else {
        g.top = g.anchor;
    }
    g.goEnd = false;
    refresh();
}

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
    bool firstScreen = !g.next && g.index.rows() <= g.top + pageRows();
    do {
        LineIndex& ix = g.next ? *g.next : g.index;
        uint64_t before = ix.pos();
        uint64_t left = g.target.size > before ? g.target.size - before : 0;
        size_t got = f.read(before, buf.data(), static_cast<size_t>(std::min<uint64_t>(left, buf.size())));
        if (f.error()) { giveUp(); return; }
        ix.feed(buf.data(), got);
        if (ix.pos() == before) { finishIndex(f); return; }
        // Numa recarga grande, mostra o conteúdo novo assim que ele alcança a tela.
        if (g.next && !g.follow && !g.goEnd && g.next->rows() > g.anchor + pageRows()) {
            swapIndex();
            g.top = g.anchor;
            refresh();
        }
        if (firstScreen) break;
    } while (GetTickCount64() - t0 < kSliceMs);
    if (firstScreen) refresh();
    static ULONGLONG shown = 0;
    if (GetTickCount64() - shown > 100) {
        shown = GetTickCount64();
        updateBars();
        updateStatus();
        // A coluna de números pode alargar com o total de linhas.
        static int width = 0;
        if (gutter() != width) { width = gutter(); InvalidateRect(g.pane, nullptr, FALSE); }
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
    // Arquivo que cabia na tela e cresceu: o fim estava visível, então continua visível.
    if (c == Change::Grown && maxTop() == 0 && g.anchor == 0) g.goEnd = true;
    if (c == Change::Grown && now.size > kAlwaysRebuild) {
        g.target = now;
        setWorking(true);
    } else {
        startIndex(f, now, false);
    }
}

void reload(bool fresh) {
    if (g.path.empty()) return;
    File f(g.path);
    FileInfo now;
    if (!f.info(now)) { g.unavailable = true; updateStatus(); return; }
    g.unavailable = false;
    startIndex(f, now, fresh);
}

bool openFile(const std::wstring& name) {
    wchar_t full[32768];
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
    startIndex(f, info, true);
    workSlice();
    return true;
}

// Um arquivo por janela: se esta já tem um, abre outra.
void openOrSpawn(const std::wstring& name) {
    if (g.path.empty()) { openFile(name); return; }
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    std::wstring arg = L"\"" + name + L"\"";
    ShellExecuteW(g.wnd, L"open", exe, arg.c_str(), nullptr, SW_SHOWNORMAL);
}

void openDialog() {
    static wchar_t buf[32768];
    buf[0] = 0;
    OPENFILENAMEW o{ sizeof o };
    o.hwndOwner = g.wnd;
    o.lpstrFilter = L"Texto, log e CSV\0*.txt;*.log;*.csv;*.out;*.dat\0Todos os arquivos\0*.*\0";
    o.nFilterIndex = 2;
    o.lpstrFile = buf;
    o.nMaxFile = 32768;
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (GetOpenFileNameW(&o)) openOrSpawn(buf);
}

// ---------------------------------------------------------------- desenho

void makeFont() {
    if (g.font) DeleteObject(g.font);
    g.font = CreateFontW(-MulDiv(g.pt, g.dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    HDC dc = GetDC(g.wnd);
    HGDIOBJ old = SelectObject(dc, g.font);
    TEXTMETRICW m;
    GetTextMetricsW(dc, &m);
    SIZE z;
    GetTextExtentPoint32W(dc, L"0", 1, &z);
    SelectObject(dc, old);
    ReleaseDC(g.wnd, dc);
    g.cw = std::max<int>(1, z.cx);
    g.ch = std::max<int>(1, m.tmHeight + m.tmExternalLeading);
}

void setZoom(int pt) {
    pt = std::clamp(pt, kMinPt, kMaxPt);
    if (pt == g.pt) return;
    g.pt = pt;
    makeFont();
    g.top = g.follow ? maxTop() : g.anchor;
    refresh();
}

void drawRow(HDC dc, const ViewRow& r, int x, int y, uint32_t cols) {
    const Layout& l = r.text;
    size_t n = l.text.size();
    size_t a = static_cast<size_t>(std::lower_bound(l.col.begin(), l.col.end(), g.left) - l.col.begin());
    size_t b = static_cast<size_t>(std::lower_bound(l.col.begin(), l.col.end(), g.left + cols + 1) - l.col.begin());
    b = std::min({ b, n, a + 8000 });   // ExtTextOut aceita até 8192 unidades
    if (a >= b) return;
    std::vector<INT> dx(b - a);
    for (size_t i = a; i < b; ++i) dx[i - a] = static_cast<INT>(l.col[i + 1] - l.col[i]) * g.cw;
    ExtTextOutW(dc, x + static_cast<int>(l.col[a] - g.left) * g.cw, y, 0, nullptr,
                reinterpret_cast<const wchar_t*>(l.text.data()) + a, static_cast<UINT>(b - a), dx.data());
}

void paint() {
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(g.pane, &ps);
    readView();
    RECT r = textArea();
    if (r.right > 0 && r.bottom > 0) {
        HDC dc = CreateCompatibleDC(wdc);
        HBITMAP bmp = CreateCompatibleBitmap(wdc, r.right, r.bottom);
        HGDIOBJ oldBmp = SelectObject(dc, bmp), oldFont = SelectObject(dc, g.font);
        FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
        SetBkMode(dc, TRANSPARENT);
        int x = gutter();
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        uint32_t cols = pageCols();
        for (size_t i = 0; i < g.view.size(); ++i) drawRow(dc, g.view[i], x, static_cast<int>(i) * g.ch, cols);
        if (g.path.empty()) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            RECT t = r;
            DrawTextW(dc, L"Arraste um arquivo para cá ou use Ctrl+O", -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (g.numbers) {
            RECT m{ 0, 0, x - g.cw / 2, r.bottom };
            FillRect(dc, &m, GetSysColorBrush(COLOR_BTNFACE));
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            SetTextAlign(dc, TA_RIGHT);
            for (size_t i = 0; i < g.view.size(); ++i) {
                if (g.view[i].continued) continue;
                std::wstring s = std::to_wstring(g.view[i].line + 1);
                TextOutW(dc, x - g.cw, static_cast<int>(i) * g.ch, s.c_str(), static_cast<int>(s.size()));
            }
        }
        BitBlt(wdc, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldFont);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
    }
    EndPaint(g.pane, &ps);
}

// ---------------------------------------------------------------- mensagens

void onResize() {
    SendMessageW(g.status, WM_SIZE, 0, 0);
    RECT r, s;
    GetClientRect(g.wnd, &r);
    GetWindowRect(g.status, &s);
    MoveWindow(g.pane, 0, 0, r.right, std::max<LONG>(0, r.bottom - (s.bottom - s.top)), FALSE);
    auto px = [](int v) { return MulDiv(v, g.dpi, 96); };
    int parts[4] = { px(260), px(360), px(480), -1 };
    SendMessageW(g.status, SB_SETPARTS, 4, reinterpret_cast<LPARAM>(parts));
    g.top = g.follow ? maxTop() : g.anchor;
    refresh();
}

void onVScroll(int code) {
    int64_t page = static_cast<int64_t>(std::max<uint64_t>(2, pageRows()) - 1);
    switch (code) {
    case SB_LINEUP:   scrollBy(-1); break;
    case SB_LINEDOWN: scrollBy(1); break;
    case SB_PAGEUP:   scrollBy(-page); break;
    case SB_PAGEDOWN: scrollBy(page); break;
    case SB_TOP:      scrollTo(0); break;
    case SB_BOTTOM:   scrollEnd(); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO s{ sizeof s, SIF_ALL };
        GetScrollInfo(g.pane, SB_VERT, &s);
        // No fim da barra, vai ao fim exato, apesar do arredondamento da escala.
        bool end = s.nTrackPos + static_cast<int>(s.nPage) > s.nMax;
        scrollTo(end ? maxTop() : static_cast<uint64_t>(s.nTrackPos) * barScale());
        break;
    }
    }
}

void onHScroll(int code) {
    int64_t page = std::max<int64_t>(1, static_cast<int64_t>(pageCols()) - 4);
    switch (code) {
    case SB_LINELEFT:  scrollCols(int64_t{ g.left } - 4); break;
    case SB_LINERIGHT: scrollCols(int64_t{ g.left } + 4); break;
    case SB_PAGELEFT:  scrollCols(int64_t{ g.left } - page); break;
    case SB_PAGERIGHT: scrollCols(int64_t{ g.left } + page); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO s{ sizeof s, SIF_TRACKPOS };
        GetScrollInfo(g.pane, SB_HORZ, &s);
        scrollCols(s.nTrackPos);
        break;
    }
    }
}

void onWheel(WPARAM w, bool horizontal) {
    int delta = GET_WHEEL_DELTA_WPARAM(w);
    int keys = GET_KEYSTATE_WPARAM(w);
    int& acc = horizontal || (keys & MK_SHIFT) ? g.hwheel : g.wheel;
    acc += delta;
    if (!horizontal && (keys & MK_CONTROL)) {
        int steps = g.wheel / WHEEL_DELTA;
        g.wheel -= steps * WHEEL_DELTA;
        if (steps) setZoom(g.pt + steps);
        return;
    }
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    if (&acc == &g.hwheel) {
        int cols = acc * 8 / WHEEL_DELTA;
        acc -= cols * WHEEL_DELTA / 8;
        scrollCols(int64_t{ g.left } + (horizontal ? cols : -cols));
        return;
    }
    int per = lines == WHEEL_PAGESCROLL ? static_cast<int>(pageRows()) : static_cast<int>(lines);
    if (per <= 0) { acc = 0; return; }
    int rows = acc * per / WHEEL_DELTA;
    acc -= rows * WHEEL_DELTA / per;
    if (rows) scrollBy(-rows);
}

void onKey(WPARAM k) {
    switch (k) {
    case VK_UP:    onVScroll(SB_LINEUP); break;
    case VK_DOWN:  onVScroll(SB_LINEDOWN); break;
    case VK_PRIOR: onVScroll(SB_PAGEUP); break;
    case VK_NEXT:
    case VK_SPACE: onVScroll(SB_PAGEDOWN); break;
    case VK_LEFT:  onHScroll(SB_LINELEFT); break;
    case VK_RIGHT: onHScroll(SB_LINERIGHT); break;
    case VK_HOME:  scrollCols(0); break;
    case VK_END:   scrollCols(maxLeft()); break;
    }
}

void setEncoding(int id) {
    g.autoEnc = id == ID_ENC_AUTO;
    if (!g.autoEnc) g.enc.enc = static_cast<Encoding>(id - ID_ENC_UTF8);
    reload(true);
}

void onCommand(int id) {
    switch (id) {
    case ID_FILE_OPEN:    openDialog(); break;
    case ID_FILE_RELOAD:  reload(false); break;
    case ID_FILE_EXIT:    DestroyWindow(g.wnd); break;
    case ID_VIEW_NUMBERS: g.numbers = !g.numbers; refresh(); break;
    case ID_VIEW_ZOOMIN:  setZoom(g.pt + 1); break;
    case ID_VIEW_ZOOMOUT: setZoom(g.pt - 1); break;
    case ID_VIEW_ZOOM0:   setZoom(kDefaultPt); break;
    case ID_VIEW_TOP:     scrollCols(0); scrollTo(0); break;
    case ID_VIEW_BOTTOM:  scrollEnd(); break;
    case ID_HELP_ABOUT:
        MessageBoxW(g.wnd, L"TextASAP " TEXT_VERSION "\nLeitor de arquivos de texto, as simple as possible.\n\n" TEXT_URL "\nLicença MIT",
                    L"Sobre o TextASAP", MB_ICONINFORMATION);
        break;
    default:
        if (id >= ID_ENC_AUTO && id <= ID_ENC_CP1252) setEncoding(id);
    }
}

void onInitMenu(HMENU m) {
    CheckMenuItem(m, ID_VIEW_NUMBERS, g.numbers ? MF_CHECKED : MF_UNCHECKED);
    int sel = g.autoEnc ? ID_ENC_AUTO : ID_ENC_UTF8 + static_cast<int>(g.enc.enc);
    CheckMenuRadioItem(m, ID_ENC_AUTO, ID_ENC_CP1252, static_cast<UINT>(sel), MF_BYCOMMAND);
    EnableMenuItem(m, ID_FILE_RELOAD, g.path.empty() ? MF_GRAYED : MF_ENABLED);
}

void onDrop(HDROP d) {
    UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::wstring> names;
    for (UINT i = 0; i < n; ++i) {
        std::wstring s(DragQueryFileW(d, i, nullptr, 0), L'\0');
        DragQueryFileW(d, i, s.data(), static_cast<UINT>(s.size() + 1));
        names.push_back(s);
    }
    DragFinish(d);
    for (auto& s : names) openOrSpawn(s);
}

LRESULT CALLBACK paneProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:      paint(); return 0;
    case WM_VSCROLL:    onVScroll(LOWORD(w)); return 0;
    case WM_HSCROLL:    onHScroll(LOWORD(w)); return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_CREATE:
        g.wnd = h;
        g.dpi = static_cast<int>(GetDpiForWindow(h));
        g.pane = CreateWindowExW(0, L"TextASAPView", nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL, 0, 0, 0, 0, h, nullptr, g.inst, nullptr);
        g.status = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, h, nullptr, g.inst, nullptr);
        makeFont();
        DragAcceptFiles(h, TRUE);
        SetTimer(h, kPollTimer, kPollMs, nullptr);
        return 0;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) onResize();
        return 0;
    case WM_DPICHANGED: {
        g.dpi = HIWORD(w);
        makeFont();
        const RECT* r = reinterpret_cast<const RECT*>(l);
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        onResize();
        return 0;
    }
    case WM_SYSCOLORCHANGE: InvalidateRect(g.pane, nullptr, FALSE); return 0;
    case WM_TIMER:
        if (w == kPollTimer) poll();
        else workSlice();
        return 0;
    case WM_MOUSEWHEEL:  onWheel(w, false); return 0;
    case WM_MOUSEHWHEEL: onWheel(w, true); return 0;
    case WM_KEYDOWN:     onKey(w); return 0;
    case WM_COMMAND:     onCommand(LOWORD(w)); return 0;
    case WM_INITMENU:    onInitMenu(reinterpret_cast<HMENU>(w)); return 0;
    case WM_DROPFILES:   onDrop(reinterpret_cast<HDROP>(w)); return 0;
    case WM_DESTROY:
        saveConfig();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    g.inst = inst;
    INITCOMMONCONTROLSEX cc{ sizeof cc, ICC_BAR_CLASSES };
    InitCommonControlsEx(&cc);
    g.pt = std::clamp(getInt(L"fonte", kDefaultPt), kMinPt, kMaxPt);
    g.numbers = getInt(L"numeros", 1) != 0;

    WNDCLASSEXW c{ sizeof c };
    c.lpfnWndProc = wndProc;
    c.hInstance = inst;
    c.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    c.hIconSm = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszMenuName = MAKEINTRESOURCEW(IDM_MAIN);
    c.lpszClassName = L"TextASAP";
    RegisterClassExW(&c);
    WNDCLASSEXW v{ sizeof v };
    v.lpfnWndProc = paneProc;
    v.hInstance = inst;
    v.hCursor = c.hCursor;
    v.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);   // canto entre as barras de rolagem
    v.lpszClassName = L"TextASAPView";
    RegisterClassExW(&v);
    int width = std::max(300, getInt(L"largura", 1000)), height = std::max(200, getInt(L"altura", 700));
    if (!CreateWindowExW(0, L"TextASAP", L"TextASAP", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                         CW_USEDEFAULT, width, height, nullptr, nullptr, inst, nullptr)) return 1;
    if (show == SW_SHOWNORMAL && getInt(L"maximizada", 0)) show = SW_SHOWMAXIMIZED;
    ShowWindow(g.wnd, show);

    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) openOrSpawn(argv[i]);
        LocalFree(argv);
    }

    HACCEL acc = LoadAcceleratorsW(inst, MAKEINTRESOURCEW(IDA_MAIN));
    MSG m;
    for (;;) {
        if (g.working && !PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE)) { workSlice(); continue; }
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) break;
        if (!TranslateAcceleratorW(g.wnd, acc, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return 0;
}
