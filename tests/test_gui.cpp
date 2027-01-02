// Teste da janela: abre o text.exe, muda o arquivo de várias formas e confere a barra de status.
// Uso: text_gui_tests <text.exe> [MB do arquivo grande]
#include "res/resource.h"
#include <windows.h>
#include <psapi.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

int failures = 0;
std::wstring exe, dir;

struct Child {
    PROCESS_INFORMATION pi{};
    HWND wnd{};
};

BOOL CALLBACK findWnd(HWND h, LPARAM p) {
    Child* c = reinterpret_cast<Child*>(p);
    DWORD pid;
    wchar_t cls[32];
    GetWindowThreadProcessId(h, &pid);
    GetClassNameW(h, cls, 32);
    if (pid != c->pi.dwProcessId || wcscmp(cls, L"TextASAP") != 0) return TRUE;
    c->wnd = h;
    return FALSE;
}

Child start(const std::wstring& file) {
    Child c;
    std::wstring cmd = L"\"" + exe + L"\" \"" + file + L"\"";
    STARTUPINFOW si{ sizeof si };
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &c.pi)) return c;
    for (int i = 0; i < 1000 && !c.wnd; ++i) {
        EnumWindows(findWnd, reinterpret_cast<LPARAM>(&c));
        if (!c.wnd) Sleep(10);
    }
    return c;
}

void stop(Child& c) {
    PostMessageW(c.wnd, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(c.pi.hProcess, 5000) != WAIT_OBJECT_0) {
        std::printf("FALHOU: o programa nao fechou\n");
        ++failures;
        TerminateProcess(c.pi.hProcess, 1);
    }
    CloseHandle(c.pi.hProcess);
    CloseHandle(c.pi.hThread);
}

// A primeira parte da barra de status: "Linha 1 de 1.234".
std::wstring status(const Child& c) {
    wchar_t buf[256] = L"";
    DWORD_PTR r;
    HWND s = FindWindowExW(c.wnd, nullptr, L"msctls_statusbar32", nullptr);
    SendMessageTimeoutW(s, WM_GETTEXT, 256, reinterpret_cast<LPARAM>(buf), SMTO_NORMAL, 2000, &r);
    return buf;
}

bool waitStatus(const char* what, const Child& c, const std::wstring& want, DWORD ms = 5000) {
    ULONGLONG t0 = GetTickCount64();
    std::wstring s;
    ULONGLONG worst = 0;   // maior tempo que a janela levou para responder
    do {
        ULONGLONG a = GetTickCount64();
        s = status(c);
        if (GetTickCount64() - a > worst) worst = GetTickCount64() - a;
        if (s == want) { std::printf("[ ok ] %s (%llu ms; janela parada por ate %llu ms)\n", what, GetTickCount64() - t0, worst); return true; }
        Sleep(10);
    } while (GetTickCount64() - t0 < ms);
    std::printf("[FALHA] %s: esperado \"%ls\", obtido \"%ls\"\n", what, want.c_str(), s.c_str());
    ++failures;
    return false;
}

void check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "[ ok ]" : "[FALHA]", what);
    if (!ok) ++failures;
}

HANDLE create(const std::wstring& p, DWORD disposition) {
    return CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, disposition, 0, nullptr);
}

bool put(HANDLE h, const std::string& s) {
    DWORD n;
    // SetFilePointer sem a parte alta falha acima de 4 GB, e a gravacao iria para o comeco do arquivo.
    return SetFilePointerEx(h, LARGE_INTEGER{}, nullptr, FILE_END) && WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &n, nullptr) && n == s.size();
}

std::string lines(int from, int to) {
    std::string s;
    for (int i = from; i <= to; ++i) s += "2027-01-01 12:00:00 INFO registro " + std::to_string(i) + " a\xC3\xA7\xC3\xA3o\r\n";
    return s;
}

void writeAll(const std::wstring& p, const std::string& s) {
    HANDLE h = create(p, CREATE_ALWAYS);
    put(h, s);
    CloseHandle(h);
}

std::wstring dots(uint64_t n) {
    std::wstring s = std::to_wstring(n);
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), 1, L'.');
    return s;
}

std::wstring at(uint64_t line, uint64_t total) { return L"Linha " + dots(line) + L" de " + dots(total); }

// Linhas visiveis: vai ao fim, le a primeira linha da tela e volta ao comeco.
uint64_t rowsPerPage(const Child& c, uint64_t total) {
    SendMessageW(c.wnd, WM_COMMAND, ID_VIEW_BOTTOM, 0);
    uint64_t first = 0;
    for (wchar_t ch : status(c).substr(6)) {
        if (ch == L' ') break;
        if (ch != L'.') first = first * 10 + static_cast<uint64_t>(ch - L'0');
    }
    SendMessageW(c.wnd, WM_COMMAND, ID_VIEW_TOP, 0);
    return total - first + 1;
}

void reloadTests() {
    std::wstring p = dir + L"recarga a\u00E7\u00E3o.log";
    writeAll(p, lines(1, 1000));
    Child c = start(p);
    if (!waitStatus("abre o arquivo", c, at(1, 1000))) { stop(c); return; }
    uint64_t page = rowsPerPage(c, 1000);

    SendMessageW(FindWindowExW(c.wnd, nullptr, L"TextASAPView", nullptr), WM_VSCROLL, SB_PAGEDOWN, 0);
    std::wstring there = at(page, 1000);
    waitStatus("rola uma pagina", c, there);

    HANDLE h = create(p, OPEN_EXISTING);
    check("outro programa abre para gravar", h != INVALID_HANDLE_VALUE);
    put(h, lines(1001, 1100));
    waitStatus("cresce com o arquivo aberto por outro: mantem a posicao", c, at(page, 1100));
    SendMessageW(c.wnd, WM_COMMAND, ID_VIEW_BOTTOM, 0);
    waitStatus("vai ao fim", c, at(1100 - page + 1, 1100));
    bool wrote = true;
    for (int i = 1101; i <= 1130; ++i) { wrote = put(h, lines(i, i)) && wrote; Sleep(100); }
    check("grava 10 vezes por segundo sem erro", wrote);
    waitStatus("no fim, acompanha o crescimento", c, at(1130 - page + 1, 1130), 1500);
    CloseHandle(h);

    SendMessageW(FindWindowExW(c.wnd, nullptr, L"TextASAPView", nullptr), WM_VSCROLL, SB_TOP, 0);
    SendMessageW(FindWindowExW(c.wnd, nullptr, L"TextASAPView", nullptr), WM_VSCROLL, SB_PAGEDOWN, 0);
    waitStatus("volta ao comeco", c, at(page, 1130));
    std::wstring tmp = p + L".tmp";
    writeAll(tmp, lines(5001, 5900));
    check("outro programa substitui o arquivo", MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING) != 0);
    waitStatus("substituido: conteudo novo, mesma linha", c, at(page, 900));

    writeAll(p, "");
    waitStatus("esvaziado", c, L"Linha 0 de 0");
    writeAll(p, lines(1, 2000));
    waitStatus("regravado depois de esvaziado: volta a mesma linha", c, at(page, 2000));
    check("outro programa apaga o arquivo", DeleteFileW(p.c_str()) != 0);
    Sleep(1200);
    check("apagado: mantem a tela", status(c) == at(page, 2000));
    writeAll(p, lines(1, 1500));
    waitStatus("recriado", c, at(page, 1500));
    stop(c);

    // Arquivo que cabe na tela e cresce, como um log recem-criado.
    writeAll(p, "");
    c = start(p);
    waitStatus("abre arquivo vazio", c, L"Linha 0 de 0");
    writeAll(p, lines(1, 300));
    waitStatus("log novo: acompanha o fim", c, at(300 - page + 1, 300));
    stop(c);

    std::string one(150 * 1000 * 1000, 'x');
    writeAll(p, "a\n" + one + "\nb");
    c = start(p);
    waitStatus("linha de 150 MB", c, at(1, 3), 20000);
    stop(c);
    DeleteFileW(p.c_str());
}

void command(const Child& c, int id) { SendMessageW(c.wnd, WM_COMMAND, static_cast<WPARAM>(id), 0); }

void setEdit(const Child& c, const wchar_t* text) {
    SendMessageW(GetDlgItem(c.wnd, IDC_BAR_EDIT), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text));
}

std::wstring copied(const Child& c) {
    command(c, ID_EDIT_COPY);
    std::wstring s;
    for (int i = 0; i < 50 && !OpenClipboard(nullptr); ++i) Sleep(20);
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        s = static_cast<const wchar_t*>(GlobalLock(h));
        GlobalUnlock(h);
    }
    CloseClipboard();
    return s;
}

// Copia o que esta selecionado, com nova tentativa enquanto a busca nao termina.
void waitCopy(const char* what, const Child& c, const std::wstring& want, DWORD ms = 5000) {
    ULONGLONG t0 = GetTickCount64();
    std::wstring s;
    do {
        s = copied(c);
        if (s == want) { std::printf("[ ok ] %s (%llu ms)\n", what, GetTickCount64() - t0); return; }
        Sleep(50);
    } while (GetTickCount64() - t0 < ms);
    std::printf("[FALHA] %s: %zu unidades, esperadas %zu: \"%ls\"\n", what, s.size(), want.size(), s.substr(0, 80).c_str());
    ++failures;
}

void editTests() {
    std::wstring p = dir + L"busca.log";
    std::string text = lines(1, 3000);
    text += "ponto A\tcom tabula\xC3\xA7\xC3\xA3o\r\n" + lines(3002, 6000);
    writeAll(p, text);
    Child c = start(p);
    if (!waitStatus("abre para busca", c, at(1, 6000))) { stop(c); return; }
    uint64_t page = rowsPerPage(c, 6000);

    command(c, ID_EDIT_GOTO);
    setEdit(c, L"3.001");
    command(c, IDC_BAR_GO);
    waitStatus("vai para a linha", c, at(3001 - page / 3, 6000));
    waitCopy("seleciona a linha", c, L"ponto A\tcom tabula\u00E7\u00E3o");

    command(c, ID_VIEW_TOP);
    command(c, ID_EDIT_FIND);
    setEdit(c, L"TABULA\u00C7\u00C3O");
    command(c, ID_EDIT_NEXT);
    // A barra aberta tira linhas da tela.
    waitCopy("busca sem diferenciar maiusculas", c, L"tabula\u00E7\u00E3o");
    setEdit(c, L"registro 5999 ");
    command(c, ID_EDIT_NEXT);
    waitCopy("busca para frente", c, L"registro 5999 ");
    setEdit(c, L"registro 12 ");
    command(c, ID_EDIT_NEXT);
    waitCopy("busca continua do comeco", c, L"registro 12 ");
    setEdit(c, L"registro 5998 ");
    command(c, ID_EDIT_PREV);
    waitCopy("busca para tras continua do fim", c, L"registro 5998 ");
    setEdit(c, L"nao existe");
    command(c, ID_EDIT_NEXT);
    Sleep(200);
    check("sem resultado: mantem a selecao", copied(c) == L"registro 5998 ");

    command(c, ID_EDIT_ALL);
    std::wstring all;
    all.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0)));
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), all.data(), static_cast<int>(all.size()));
    waitCopy("seleciona e copia tudo", c, all.substr(0, all.size() - 2));

    HANDLE h = create(p, OPEN_EXISTING);
    put(h, lines(6001, 6001));
    CloseHandle(h);
    Sleep(1000);
    check("cresceu: mantem a selecao", copied(c).size() == all.size() - 2);
    stop(c);

    // Linhas bem mais largas que a janela, com quebra ligada.
    std::string wide;
    for (int i = 1; i <= 200; ++i) wide += std::to_string(i) + std::string(2000, 'w') + "\n";
    writeAll(p, wide);
    c = start(p);
    waitStatus("abre linhas largas", c, at(1, 200));
    command(c, ID_VIEW_WRAP);
    command(c, ID_VIEW_BOTTOM);
    std::wstring end = status(c);
    SendMessageW(FindWindowExW(c.wnd, nullptr, L"TextASAPView", nullptr), WM_VSCROLL, SB_LINEDOWN, 0);
    check("quebra de linha: o fim e mesmo o fim", status(c) == end && end != at(1, 200));
    uint64_t steps = 0;
    while (status(c) != at(1, 200) && ++steps < 2000) SendMessageW(FindWindowExW(c.wnd, nullptr, L"TextASAPView", nullptr), WM_VSCROLL, SB_PAGEUP, 0);
    check("quebra de linha: volta ao comeco pagina por pagina", steps > 50 && steps < 2000);
    command(c, ID_VIEW_WRAP);
    stop(c);
    DeleteFileW(p.c_str());
}

void bigTest(int mb) {
    std::wstring p = dir + L"grande.log";
    std::string block;
    while (block.size() < (1u << 20)) block += "2027-01-01 12:00:00,123 [main] INFO modulo: valor de exemplo 0123456789\n";
    uint64_t perBlock = 0;
    for (char ch : block) perBlock += ch == '\n';
    HANDLE h = create(p, CREATE_ALWAYS);
    for (int i = 0; i < mb; ++i) put(h, block);
    // Sem isto, o Windows ainda estaria gravando os GB em disco durante as medidas.
    FlushFileBuffers(h);
    CloseHandle(h);
    uint64_t total = perBlock * static_cast<uint64_t>(mb);
    ULONGLONG t0 = GetTickCount64();
    Child c = start(p);
    // A tela aparece antes do indice completo.
    while (status(c).rfind(L"Linha 1 de ", 0) != 0 && GetTickCount64() - t0 < 10000) Sleep(5);
    std::printf("       primeira tela de %d MB: %llu ms\n", mb, GetTickCount64() - t0);
    check("primeira tela em menos de 2 s", GetTickCount64() - t0 < 2000);
    ULONGLONG worst = 0;
    while (status(c) != at(1, total) && GetTickCount64() - t0 < 300000) {
        ULONGLONG a = GetTickCount64();
        status(c);
        worst = worst > GetTickCount64() - a ? worst : GetTickCount64() - a;
        Sleep(20);
    }
    std::printf("       indice completo: %llu ms; maior espera da janela: %llu ms\n", GetTickCount64() - t0, worst);
    if (!waitStatus("conta todas as linhas", c, at(1, total))) { stop(c); return; }
    uint64_t page = rowsPerPage(c, total);
    SendMessageW(c.wnd, WM_COMMAND, ID_VIEW_BOTTOM, 0);
    waitStatus("fim do arquivo grande", c, at(total - page + 1, total));
    h = create(p, OPEN_EXISTING);
    check("acrescenta no arquivo grande", put(h, "novo\n"));
    CloseHandle(h);
    waitStatus("arquivo grande cresce: indexa so o novo", c, at(total - page + 2, total + 1), 1500);
    h = create(p, OPEN_EXISTING);
    check("acrescenta no arquivo grande", put(h, "outro\n"));
    CloseHandle(h);
    waitStatus("cresce de novo", c, at(total - page + 3, total + 2), 1500);
    command(c, ID_VIEW_TOP);
    command(c, ID_EDIT_FIND);
    setEdit(c, L"OUTRO");   // so existe na ultima linha
    command(c, ID_EDIT_NEXT);
    waitCopy("busca no arquivo grande inteiro", c, L"outro", 60000);
    PROCESS_MEMORY_COUNTERS m{ sizeof m };
    K32GetProcessMemoryInfo(c.pi.hProcess, &m, sizeof m);
    std::printf("       pico de memoria: %llu MB\n", static_cast<unsigned long long>(m.PeakWorkingSetSize >> 20));
    check("memoria abaixo de 50 MB", m.PeakWorkingSetSize < (50u << 20));
    stop(c);
    DeleteFileW(p.c_str());
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) return 2;
    exe = argv[1];
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    dir = std::wstring(tmp) + L"textasap-teste-" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    CreateDirectoryW(dir.c_str(), nullptr);
    reloadTests();
    editTests();
    bigTest(argc > 2 ? _wtoi(argv[2]) : 300);
    RemoveDirectoryW(dir.c_str());
    std::printf("\n%d falha(s)\n", failures);
    return failures ? 1 : 0;
}
