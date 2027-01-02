// Janela principal, comandos e preferências.
#include "app.hpp"
#include "../core/version.hpp"
#include "../res/resource.h"
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>
#include <cstring>

using namespace text;

namespace text {
App g;
}

namespace {

constexpr UINT kPollMs = 500;
constexpr uint64_t kMaxCopy = 100ull * 1024 * 1024;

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
    putInt(L"quebra", g.wrap);
    WINDOWPLACEMENT p{ sizeof p };
    if (!GetWindowPlacement(g.wnd, &p)) return;
    putInt(L"largura", p.rcNormalPosition.right - p.rcNormalPosition.left);
    putInt(L"altura", p.rcNormalPosition.bottom - p.rcNormalPosition.top);
    putInt(L"maximizada", p.showCmd == SW_SHOWMAXIMIZED);
}

// Um arquivo por janela: se esta já tem um, abre outra.
void openOrSpawn(const std::wstring& name) {
    if (g.path.empty()) { openFile(name); return; }
    static wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    std::wstring arg = L"\"" + name + L"\"";
    ShellExecuteW(g.wnd, L"open", exe, arg.c_str(), nullptr, SW_SHOWNORMAL);
}

void openDialog() {
    static wchar_t buf[32768];
    buf[0] = 0;
    OPENFILENAMEW o{ sizeof o };
    o.hwndOwner = g.wnd;
    o.lpstrFilter = L"Texto, log e CSV\0*.txt;*.log;*.csv;*.tsv;*.out;*.dat\0Todos os arquivos\0*.*\0";
    o.nFilterIndex = 2;
    o.lpstrFile = buf;
    o.nMaxFile = 32768;
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (GetOpenFileNameW(&o)) openOrSpawn(buf);
}

// ---------------------------------------------------------------- comandos

void setZoom(int pt) {
    pt = std::clamp(pt, kMinPt, kMaxPt);
    if (pt == g.pt) return;
    g.pt = pt;
    makeFont();
    relayout();
}

void copySelection() {
    if (!hasSelection()) return;
    bool tooBig;
    std::u16string s = selectedText(kMaxCopy, tooBig);
    if (tooBig) {
        MessageBoxW(g.wnd, L"A seleção passa de 100 MB. Selecione um trecho menor para copiar.", L"TextASAP", MB_ICONINFORMATION);
        return;
    }
    size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!m) return;
    std::memcpy(GlobalLock(m), s.c_str(), bytes);
    GlobalUnlock(m);
    bool ok = false;
    if (OpenClipboard(g.wnd)) {
        EmptyClipboard();
        ok = SetClipboardData(CF_UNICODETEXT, m) != nullptr;
        CloseClipboard();
    }
    if (!ok) GlobalFree(m);
    g.note = ok ? L"Copiado" : L"Não foi possível copiar";
    updateStatus();
}

void onWheel(WPARAM w, bool horizontal) {
    static int wheel = 0, hwheel = 0;   // frações de passo acumuladas
    int delta = GET_WHEEL_DELTA_WPARAM(w);
    int keys = GET_KEYSTATE_WPARAM(w);
    int& acc = horizontal || (keys & MK_SHIFT) ? hwheel : wheel;
    acc += delta;
    if (!horizontal && (keys & MK_CONTROL)) {
        int steps = wheel / WHEEL_DELTA;
        wheel -= steps * WHEEL_DELTA;
        if (steps) setZoom(g.pt + steps);
        return;
    }
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    if (&acc == &hwheel) {
        int cols = acc * 8 / WHEEL_DELTA;
        acc -= cols * WHEEL_DELTA / 8;
        scrollCols(int64_t{ g.left } + (horizontal ? cols : -cols));
        return;
    }
    int per = lines == WHEEL_PAGESCROLL ? static_cast<int>(pageLines()) : static_cast<int>(lines);
    if (per <= 0) { acc = 0; return; }
    int rows = acc * per / WHEEL_DELTA;
    acc -= rows * WHEEL_DELTA / per;
    if (rows) scrollLines(-rows);
}

void onKey(WPARAM k) {
    switch (k) {
    case VK_UP:     onVScroll(SB_LINEUP); break;
    case VK_DOWN:   onVScroll(SB_LINEDOWN); break;
    case VK_PRIOR:  onVScroll(SB_PAGEUP); break;
    case VK_NEXT:
    case VK_SPACE:  onVScroll(SB_PAGEDOWN); break;
    case VK_LEFT:   onHScroll(SB_LINELEFT); break;
    case VK_RIGHT:  onHScroll(SB_LINERIGHT); break;
    case VK_HOME:   onHScroll(SB_LEFT); break;
    case VK_END:    onHScroll(SB_RIGHT); break;
    case VK_ESCAPE: closeBar(); break;
    }
}

void setEncoding(int id) {
    g.autoEnc = id == ID_ENC_AUTO;
    if (!g.autoEnc) g.enc.enc = static_cast<Encoding>(id - ID_ENC_UTF8);
    reload(true);
}

void setMode(int id) {
    g.autoMode = id == ID_MODE_AUTO;
    if (!g.autoMode) g.mode = static_cast<Mode>(id - ID_MODE_PLAIN);
    reload(false);   // o modo e o separador saem do começo do arquivo
}

void onCommand(int id) {
    switch (id) {
    case ID_FILE_OPEN:    openDialog(); break;
    case ID_FILE_RELOAD:  reload(false); break;
    case ID_FILE_EXIT:    DestroyWindow(g.wnd); break;
    case ID_EDIT_COPY:    copySelection(); break;
    case ID_EDIT_ALL:     selectAll(); break;
    case ID_EDIT_FIND:    openBar(false); break;
    case ID_EDIT_NEXT:    findNext(false); break;
    case ID_EDIT_PREV:    findNext(true); break;
    case ID_EDIT_GOTO:    openBar(true); break;
    case IDC_BAR_GO:      SetFocus(g.edit); barEnter(false); break;
    case ID_VIEW_NUMBERS: g.numbers = !g.numbers; relayout(); break;
    case ID_VIEW_WRAP:    g.wrap = !g.wrap; g.left = 0; relayout(); break;
    case ID_VIEW_ZOOMIN:  setZoom(g.pt + 1); break;
    case ID_VIEW_ZOOMOUT: setZoom(g.pt - 1); break;
    case ID_VIEW_ZOOM0:   setZoom(kDefaultPt); break;
    case ID_VIEW_TOP:     scrollCols(0); scrollTo({}); break;
    case ID_VIEW_BOTTOM:  scrollEnd(); break;
    case ID_HELP_ABOUT:
        MessageBoxW(g.wnd, L"TextASAP " TEXT_VERSION "\nLeitor de arquivos de texto, as simple as possible.\n\n" TEXT_URL "\nLicença MIT",
                    L"Sobre o TextASAP", MB_ICONINFORMATION);
        break;
    default:
        if (id >= ID_ENC_AUTO && id <= ID_ENC_CP1252) setEncoding(id);
        if (id >= ID_MODE_AUTO && id <= ID_MODE_CSV) setMode(id);
    }
}

void onInitMenu(HMENU m) {
    CheckMenuItem(m, ID_VIEW_NUMBERS, g.numbers ? MF_CHECKED : MF_UNCHECKED);
    CheckMenuItem(m, ID_VIEW_WRAP, g.wrap ? MF_CHECKED : MF_UNCHECKED);
    int enc = g.autoEnc ? ID_ENC_AUTO : ID_ENC_UTF8 + static_cast<int>(g.enc.enc);
    CheckMenuRadioItem(m, ID_ENC_AUTO, ID_ENC_CP1252, static_cast<UINT>(enc), MF_BYCOMMAND);
    int mode = g.autoMode ? ID_MODE_AUTO : ID_MODE_PLAIN + static_cast<int>(g.mode);
    CheckMenuRadioItem(m, ID_MODE_AUTO, ID_MODE_CSV, static_cast<UINT>(mode), MF_BYCOMMAND);
    UINT open = g.path.empty() ? MF_GRAYED : MF_ENABLED;
    for (UINT id : { ID_FILE_RELOAD, ID_EDIT_ALL, ID_EDIT_FIND, ID_EDIT_NEXT, ID_EDIT_PREV, ID_EDIT_GOTO }) EnableMenuItem(m, id, open);
    EnableMenuItem(m, ID_EDIT_COPY, hasSelection() ? MF_ENABLED : MF_GRAYED);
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

// ---------------------------------------------------------------- mensagens

void onDpi() {
    makeFont();
    if (g.uiFont) DeleteObject(g.uiFont);
    NONCLIENTMETRICSW n{ sizeof n };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof n, &n, 0, static_cast<UINT>(g.dpi));
    g.uiFont = CreateFontIndirectW(&n.lfMessageFont);
    for (HWND w : { g.label, g.edit, g.matchCase, g.go }) SendMessageW(w, WM_SETFONT, reinterpret_cast<WPARAM>(g.uiFont), TRUE);
}

void onResize() {
    SendMessageW(g.status, WM_SIZE, 0, 0);
    RECT r, s;
    GetClientRect(g.wnd, &r);
    GetWindowRect(g.status, &s);
    int bottom = r.bottom - (s.bottom - s.top);
    MoveWindow(g.pane, 0, 0, r.right, std::max(0, bottom - barHeight()), TRUE);
    placeBar(r.right, bottom);
    auto px = [](int v) { return MulDiv(v, g.dpi, 96); };
    int parts[4] = { px(260), px(360), px(480), -1 };
    SendMessageW(g.status, SB_SETPARTS, 4, reinterpret_cast<LPARAM>(parts));
    relayout();
}

LRESULT CALLBACK paneProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
    switch (msg) {
    case WM_ERASEBKGND:     return 1;
    case WM_PAINT:          paint(); return 0;
    case WM_VSCROLL:        onVScroll(LOWORD(w)); return 0;
    case WM_HSCROLL:        onHScroll(LOWORD(w)); return 0;
    case WM_LBUTTONDOWN:    SetFocus(g.wnd); mouseDown(x, y, (w & MK_SHIFT) != 0); return 0;
    case WM_LBUTTONDBLCLK:  mouseDouble(x, y); return 0;
    case WM_MOUSEMOVE:      mouseDrag(x, y); return 0;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED: mouseUp(); return 0;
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
        createBar();
        onDpi();
        DragAcceptFiles(h, TRUE);
        SetTimer(h, kPollTimer, kPollMs, nullptr);
        return 0;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) onResize();
        return 0;
    case WM_DPICHANGED: {
        g.dpi = HIWORD(w);
        onDpi();
        const RECT* r = reinterpret_cast<const RECT*>(l);
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        onResize();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE: g.viewValid = false; InvalidateRect(g.pane, nullptr, FALSE); return 0;
    case WM_TIMER:
        if (w == kPollTimer) {
            poll();
        } else if (w == kDragTimer) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(g.pane, &p);
            mouseDrag(p.x, p.y);
        } else {
            workSlice();
            findSlice();
        }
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

// Teclas da barra de busca. Devolve true se a mensagem já foi tratada.
bool barMessage(MSG& m) {
    if (!g.barOpen || (m.hwnd != g.edit && m.hwnd != g.go && m.hwnd != g.matchCase)) return false;
    if (m.message == WM_KEYDOWN) {
        if (m.wParam == VK_ESCAPE) { closeBar(); return true; }
        if (m.wParam == VK_RETURN) { barEnter(GetKeyState(VK_SHIFT) < 0); return true; }
        // Na caixa de texto, estas combinações são dela.
        bool own = m.wParam == 'C' || m.wParam == 'A' || m.wParam == VK_INSERT || m.wParam == VK_HOME || m.wParam == VK_END;
        if (m.hwnd == g.edit && own && GetKeyState(VK_CONTROL) < 0) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
            return true;
        }
    }
    return false;
}

} // namespace

namespace text {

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
        else if (g.find.active) {
            uint64_t start = g.enc.bom, all = std::max<uint64_t>(1, g.index.pos() - start), at = g.find.at - start, from = g.find.origin - start;
            uint64_t done = g.find.back ? (at <= from ? from - at : from + all - at) : (at >= from ? at - from : all - from + at);
            part[3] = L"Buscando " + std::to_wstring(std::min<uint64_t>(100, done * 100 / all)) + L"% (Esc cancela)";
        } else if (!g.note.empty()) part[3] = g.note;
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

void updateWorkTimer() {
    // Durante menus e arraste da barra de rolagem, quem roda é o laço do Windows; o timer mantém o avanço.
    if (g.working || g.find.active) SetTimer(g.wnd, kWorkTimer, 15, nullptr);
    else KillTimer(g.wnd, kWorkTimer);
}

} // namespace text

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    g.inst = inst;
    INITCOMMONCONTROLSEX cc{ sizeof cc, ICC_BAR_CLASSES };
    InitCommonControlsEx(&cc);
    g.pt = std::clamp(getInt(L"fonte", kDefaultPt), kMinPt, kMaxPt);
    g.numbers = getInt(L"numeros", 1) != 0;
    g.wrap = getInt(L"quebra", 0) != 0;

    WNDCLASSEXW c{ sizeof c };
    c.lpfnWndProc = wndProc;
    c.hInstance = inst;
    c.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    c.hIconSm = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);   // fundo da barra de busca
    c.lpszMenuName = MAKEINTRESOURCEW(IDM_MAIN);
    c.lpszClassName = L"TextASAP";
    RegisterClassExW(&c);
    WNDCLASSEXW v{ sizeof v };
    v.style = CS_DBLCLKS;
    v.lpfnWndProc = paneProc;
    v.hInstance = inst;
    v.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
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
        if ((g.working || g.find.active) && !PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE)) {
            workSlice();
            findSlice();
            continue;
        }
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) break;
        if (barMessage(m) || TranslateAcceleratorW(g.wnd, acc, &m)) continue;
        if (g.barOpen && IsChild(g.wnd, m.hwnd) && m.hwnd != g.pane && m.hwnd != g.status && IsDialogMessageW(g.wnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
