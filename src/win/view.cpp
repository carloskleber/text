// Área do texto: rolagem, quebra de linha, desenho e seleção.
#include "app.hpp"
#include <algorithm>

namespace text {

namespace {

RECT textArea() {
    RECT r;
    GetClientRect(g.pane, &r);
    return r;
}

uint32_t pageCols() {
    return static_cast<uint32_t>(std::max<LONG>(1, (textArea().right - gutter()) / g.cw));
}

uint32_t maxLeft() { return !g.wrap && g.maxWidth > pageCols() ? g.maxWidth - pageCols() : 0; }

// A barra do Windows usa int: acima de 2^30 trechos, cada passo dela vale vários.
uint64_t barScale() { return (g.index.rows() >> 30) + 1; }

// Linhas visuais de cada trecho de [first, first + count).
std::vector<uint32_t> heights(uint64_t first, uint64_t count) {
    std::vector<uint32_t> out;
    File f(g.path);
    uint32_t cols = pageCols();
    if (f.ok())
        for (const Row& r : g.index.read(f, first, static_cast<size_t>(count)))
            out.push_back(static_cast<uint32_t>(wrap(layout(decodeRow(r.bytes)), cols).size()));
    return out;
}

bool highContrast() {
    HIGHCONTRASTW h{ sizeof h };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof h, &h, 0) && (h.dwFlags & HCF_HIGHCONTRASTON);
}

COLORREF colorOf(Style s) {
    // Contraste de pelo menos 5:1 com fundo branco e com os fundos de erro e aviso.
    static const COLORREF c[] = {
        0, RGB(0x0B, 0x5C, 0x9E), RGB(0x7A, 0x3B, 0x93), RGB(0x1E, 0x6B, 0x45), RGB(0x8F, 0x4E, 0x00),
        RGB(0x5A, 0x5A, 0x5A), RGB(0x00, 0x6B, 0x75), RGB(0x8A, 0x52, 0x00), RGB(0xB3, 0x26, 0x1E),
        RGB(0x1A, 0x5F, 0xB4), RGB(0xA5, 0x1D, 0x2D), RGB(0x1E, 0x6B, 0x45), RGB(0x7A, 0x3B, 0x93),
        RGB(0x8F, 0x4E, 0x00), RGB(0x00, 0x6B, 0x75), RGB(0xA8, 0x15, 0x6E), RGB(0x4A, 0x4A, 0x4A) };
    return s == Style::Text ? GetSysColor(COLOR_WINDOWTEXT) : c[static_cast<int>(s)];
}

void readView() {
    if (g.viewValid) return;
    g.view.clear();
    g.lines.clear();
    g.viewValid = true;
    if (!g.index.rows()) return;
    File f(g.path);
    if (!f.ok()) return;
    Mode mode = highContrast() ? Mode::Plain : g.mode;
    // Um campo de CSV entre aspas pode ter começado antes da tela: analisa também as linhas anteriores.
    uint64_t lead = mode == Mode::Csv ? std::min<uint64_t>(g.top.row, g.maxWidth > 2000 ? 8 : 200) : 0;
    uint64_t page = pageLines() + 1;
    std::vector<Row> rows = g.index.read(f, g.top.row - lead, static_cast<size_t>(lead + page));
    CsvState csv;
    std::vector<Style> style;
    uint32_t cols = pageCols();
    for (size_t i = 0; i < rows.size() && g.lines.size() < page; ++i) {
        std::u16string s = decodeRow(rows[i].bytes);
        if (mode == Mode::Csv) colorCsv(s, g.sep, i + 1 < rows.size() && rows[i + 1].continued, csv, style);
        if (i < lead) continue;
        ViewRow v;
        if (mode == Mode::Log) v.level = colorLog(s, style);
        v.text = layout(s);
        v.style = style;
        v.line = rows[i].line;
        v.continued = rows[i].continued;
        g.maxWidth = std::max(g.maxWidth, v.text.width());
        uint32_t n = static_cast<uint32_t>(v.text.text.size());
        size_t index = g.view.size();
        if (g.wrap) {
            std::vector<uint32_t> w = wrap(v.text, cols);
            w.push_back(n);
            for (size_t k = i == lead ? std::min<size_t>(g.top.sub, w.size() - 2) : 0; k + 1 < w.size(); ++k)
                g.lines.push_back({ index, w[k], w[k + 1] });
        } else {
            g.lines.push_back({ index, 0, n });
        }
        g.view.push_back(std::move(v));
    }
}

Caret selMin() { return std::min(g.selFrom, g.selTo); }
Caret selMax() { return std::max(g.selFrom, g.selTo); }

// Intervalo selecionado de um trecho, em unidades originais. Passa do tamanho quando inclui a quebra de linha.
void selectedUnits(uint64_t row, uint32_t& a, uint32_t& b) {
    Caret x = selMin(), y = selMax();
    a = b = 0;
    if (x == y || row < x.row || row > y.row) return;
    a = row == x.row ? x.unit : 0;
    b = row == y.row ? y.unit : UINT32_MAX;
}

void drawLine(HDC dc, const VisualLine& v, int x, int y, int right) {
    const ViewRow& r = g.view[v.row];
    const Layout& l = r.text;
    COLORREF back = r.level == Level::Error ? RGB(0xFD, 0xEC, 0xEA) : r.level == Level::Warning ? RGB(0xFF, 0xF6, 0xDC)
                                                                                                 : GetSysColor(COLOR_WINDOW);
    auto fill = [&](int from, int to, COLORREF c) {
        RECT q{ from, y, to, y + g.ch };
        SetBkColor(dc, c);
        ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &q, nullptr, 0, nullptr);
    };
    if (r.level >= Level::Warning) fill(x, right, back);
    uint32_t base = g.wrap ? l.col[v.a] : g.left;   // coluna na borda esquerda
    auto first = l.col.begin() + v.a, last = l.col.begin() + v.b;
    uint32_t i = static_cast<uint32_t>(std::lower_bound(first, last, base) - l.col.begin());
    uint32_t end = static_cast<uint32_t>(std::lower_bound(first, last, base + pageCols() + 2) - l.col.begin());
    uint32_t sa, sb;
    selectedUnits(g.top.row + v.row, sa, sb);
    auto px = [&](uint32_t unit) { return x + static_cast<int>(l.col[unit] - base) * g.cw; };
    std::vector<INT> dx;
    while (i < end) {
        // Um pedaço com a mesma cor e a mesma seleção.
        auto styleAt = [&](uint32_t k) { return l.src[k] < r.style.size() ? r.style[l.src[k]] : Style::Text; };
        auto selAt = [&](uint32_t k) { return l.src[k] >= sa && l.src[k] < sb; };
        Style s = styleAt(i);
        bool sel = selAt(i);
        uint32_t k = i;
        dx.clear();
        for (; k < end && k - i < 4000 && styleAt(k) == s && selAt(k) == sel; ++k)
            dx.push_back(static_cast<INT>(l.col[k + 1] - l.col[k]) * g.cw);
        if (sel) fill(px(i), px(k), GetSysColor(COLOR_HIGHLIGHT));
        SetTextColor(dc, sel ? GetSysColor(COLOR_HIGHLIGHTTEXT) : colorOf(s));
        ExtTextOutW(dc, px(i), y, 0, nullptr, reinterpret_cast<const wchar_t*>(l.text.data()) + i, k - i, dx.data());
        i = k;
    }
    // Quebra de linha selecionada: um espaço depois do texto.
    if (v.b == l.text.size() && sb > l.src[v.b] && sa <= l.src[v.b] && l.col[v.b] >= base)
        fill(px(v.b), px(v.b) + g.cw, GetSysColor(COLOR_HIGHLIGHT));
}

// Ponto do texto mais próximo de uma posição na área.
Caret hitTest(int x, int y) {
    readView();
    if (g.lines.empty()) return {};
    size_t n = static_cast<size_t>(std::clamp<int>(y / g.ch, 0, static_cast<int>(g.lines.size()) - 1));
    if (y < 0) n = 0;
    const VisualLine& v = g.lines[n];
    const Layout& l = g.view[v.row].text;
    int col = std::max(0, x - gutter() + g.cw / 2) / g.cw;
    uint32_t want = (g.wrap ? l.col[v.a] : g.left) + static_cast<uint32_t>(col);
    auto it = std::lower_bound(l.col.begin() + v.a, l.col.begin() + v.b, want);
    return { g.top.row + v.row, l.src[static_cast<size_t>(it - l.col.begin())] };
}

void repaint() { InvalidateRect(g.pane, nullptr, FALSE); }

} // namespace

std::u16string decodeRow(const std::string& bytes, size_t upTo) {
    // A codificação vale para a linha inteira, mesmo quando só o começo interessa.
    Encoding e = g.enc.enc;
    if (g.autoEnc && e == Encoding::Utf8 && !validUtf8(bytes)) e = Encoding::Cp1252;
    return decode(std::string_view(bytes).substr(0, upTo), e, false);
}

int gutter() {
    if (!g.numbers || g.path.empty()) return g.cw / 2;
    int digits = 1;
    for (uint64_t n = g.index.lines(); n >= 10; n /= 10) ++digits;
    return (std::max(digits, 4) + 2) * g.cw;
}

uint64_t pageLines() { return static_cast<uint64_t>(std::max<LONG>(1, textArea().bottom / g.ch)); }

// Topo que deixa a última linha no pé da tela.
Pos maxTop() {
    uint64_t rows = g.index.rows(), page = pageLines();
    if (!g.wrap) return { rows > page ? rows - page : 0, 0 };
    struct Key {
        uint64_t rows, pos, page, cols;
        bool operator==(const Key&) const = default;
    };
    static Key key{};
    static Pos cached;
    Key now{ rows, g.index.pos(), page, pageCols() };
    if (now == key) return cached;
    key = now;
    cached = {};
    uint64_t first = rows > page ? rows - page : 0;
    std::vector<uint32_t> h = heights(first, rows - first);
    if (h.size() != rows - first) { key = {}; return cached = { first, 0 }; }
    uint64_t need = page;
    for (size_t i = h.size(); i-- > 0;) {
        if (h[i] >= need) { cached = { first + i, static_cast<uint32_t>(h[i] - need) }; break; }
        need -= h[i];
    }
    return cached;
}

void updateBars() {
    SCROLLINFO s{ sizeof s, SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL };
    uint64_t k = barScale(), rows = g.index.rows();
    s.nMax = rows ? static_cast<int>((rows - 1) / k) : 0;
    s.nPage = static_cast<UINT>(std::max<uint64_t>(1, (rows - std::min(rows, maxTop().row)) / k));
    s.nPos = static_cast<int>(g.top.row / k);
    SetScrollInfo(g.pane, SB_VERT, &s, TRUE);
    s.nMax = !g.wrap && g.maxWidth ? static_cast<int>(g.maxWidth - 1) : 0;
    s.nPage = pageCols();
    s.nPos = static_cast<int>(g.left);
    SetScrollInfo(g.pane, SB_HORZ, &s, TRUE);
}

void refresh() {
    g.top = std::min(g.top, maxTop());
    g.viewValid = false;
    readView();
    g.left = std::min(g.left, maxLeft());
    updateBars();
    updateStatus();
    repaint();
}

void relayout() {
    // As linhas visuais mudaram: mantém o mesmo trecho no topo.
    g.anchor.sub = 0;
    g.top = g.follow ? maxTop() : g.anchor;
    refresh();
}

void scrollTo(Pos top) {
    Pos end = maxTop();
    top = std::min(top, end);
    g.goEnd = false;
    g.goLine = 0;
    g.note.clear();
    g.anchor = top;
    g.follow = top > Pos{} && top == end && !g.working;
    if (top == g.top && g.viewValid) { updateStatus(); return; }
    g.top = top;
    refresh();
}

void scrollLines(int64_t d) {
    Pos p = g.top;
    if (!g.wrap) {
        p.row = d < 0 ? p.row - std::min<uint64_t>(p.row, static_cast<uint64_t>(-d)) : p.row + static_cast<uint64_t>(d);
    } else if (d < 0) {
        uint64_t need = static_cast<uint64_t>(-d);
        if (need <= p.sub) {
            p.sub -= static_cast<uint32_t>(need);
        } else {
            need -= p.sub;
            uint64_t first = p.row - std::min(p.row, need);
            std::vector<uint32_t> h = heights(first, p.row - first);
            p = { first, 0 };
            for (size_t i = h.size(); i-- > 0;) {
                if (h[i] >= need) { p = { first + i, static_cast<uint32_t>(h[i] - need) }; break; }
                need -= h[i];
            }
        }
    } else if (d > 0) {
        uint64_t left = static_cast<uint64_t>(d) + p.sub;
        for (uint32_t h : heights(p.row, static_cast<uint64_t>(d) + 1)) {
            if (left < h) break;
            left -= h;
            ++p.row;
        }
        p.sub = static_cast<uint32_t>(left);
    }
    scrollTo(p);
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
    repaint();
}

void onVScroll(int code) {
    int64_t page = static_cast<int64_t>(std::max<uint64_t>(2, pageLines()) - 1);
    switch (code) {
    case SB_LINEUP:   scrollLines(-1); break;
    case SB_LINEDOWN: scrollLines(1); break;
    case SB_PAGEUP:   scrollLines(-page); break;
    case SB_PAGEDOWN: scrollLines(page); break;
    case SB_TOP:      scrollTo({}); break;
    case SB_BOTTOM:   scrollEnd(); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO s{ sizeof s, SIF_ALL };
        GetScrollInfo(g.pane, SB_VERT, &s);
        // No fim da barra, vai ao fim exato, apesar do arredondamento da escala.
        bool end = s.nTrackPos + static_cast<int>(s.nPage) > s.nMax;
        scrollTo(end ? maxTop() : Pos{ static_cast<uint64_t>(s.nTrackPos) * barScale(), 0 });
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
    case SB_LEFT:      scrollCols(0); break;
    case SB_RIGHT:     scrollCols(maxLeft()); break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: {
        SCROLLINFO s{ sizeof s, SIF_TRACKPOS };
        GetScrollInfo(g.pane, SB_HORZ, &s);
        scrollCols(s.nTrackPos);
        break;
    }
    }
}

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
        for (size_t i = 0; i < g.lines.size(); ++i) drawLine(dc, g.lines[i], x, static_cast<int>(i) * g.ch, r.right);
        if (g.path.empty()) {
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            RECT t = r;
            DrawTextW(dc, L"Arraste um arquivo para cá ou use Ctrl+O", -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (g.numbers) {
            RECT m{ 0, 0, x - g.cw / 2, r.bottom };
            FillRect(dc, &m, GetSysColorBrush(COLOR_BTNFACE));
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            SetTextAlign(dc, TA_RIGHT);
            for (size_t i = 0; i < g.lines.size(); ++i) {
                const ViewRow& v = g.view[g.lines[i].row];
                if (g.lines[i].a || v.continued) continue;
                std::wstring s = std::to_wstring(v.line + 1);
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

// ---------------------------------------------------------------- seleção

bool hasSelection() { return g.selFrom != g.selTo; }

void clearSelection() {
    g.selFrom = g.selTo = {};
    g.hitValid = false;
}

void selectAll() {
    if (!g.index.rows()) return;
    g.selFrom = {};
    g.selTo = { g.index.rows() - 1, UINT32_MAX };
    g.hitValid = false;
    repaint();
}

void mouseDown(int x, int y, bool extend) {
    if (!g.index.rows()) return;
    g.selTo = hitTest(x, y);
    if (!extend) g.selFrom = g.selTo;
    g.hitValid = false;
    g.dragging = true;
    SetCapture(g.pane);
    SetTimer(g.wnd, kDragTimer, 50, nullptr);
    repaint();
}

void mouseDrag(int x, int y) {
    if (!g.dragging) return;
    // Fora da área, rola na direção do mouse; quanto mais longe, mais rápido.
    RECT r = textArea();
    int over = y < 0 ? y / g.ch - 1 : y >= r.bottom ? (y - r.bottom) / g.ch + 1 : 0;
    if (over) scrollLines(over);
    if (x > r.right) scrollCols(int64_t{ g.left } + 4);
    else if (x < gutter() && g.left) scrollCols(int64_t{ g.left } - 4);
    Caret c = hitTest(x, std::clamp<int>(y, 0, std::max<int>(0, static_cast<int>(pageLines()) * g.ch - 1)));
    if (c == g.selTo) return;
    g.selTo = c;
    repaint();
}

void mouseUp() {
    if (!g.dragging) return;
    g.dragging = false;
    KillTimer(g.wnd, kDragTimer);
    ReleaseCapture();
}

void mouseDouble(int x, int y) {
    Caret c = hitTest(x - g.cw / 2, y);
    if (g.lines.empty() || c.row < g.top.row || c.row - g.top.row >= g.view.size()) return;
    const Layout& l = g.view[static_cast<size_t>(c.row - g.top.row)].text;
    auto inWord = [&](size_t i) { return IsCharAlphaNumericW(static_cast<wchar_t>(l.text[i])) || l.text[i] == u'_'; };
    size_t i = static_cast<size_t>(std::lower_bound(l.src.begin(), l.src.end(), c.unit) - l.src.begin());
    if (i >= l.text.size() || !inWord(i)) return;
    size_t a = i, b = i;
    while (a > 0 && inWord(a - 1)) --a;
    while (b < l.text.size() && inWord(b)) ++b;
    g.selFrom = { c.row, l.src[a] };
    g.selTo = { c.row, l.src[b] };
    g.hitValid = false;
    repaint();
}

void reveal(Caret from, Caret to) {
    g.selFrom = from;
    g.selTo = to;
    readView();
    auto find = [&](size_t count) -> const VisualLine* {
        for (size_t i = 0; i < std::min(count, g.lines.size()); ++i) {
            const VisualLine& v = g.lines[i];
            const Layout& l = g.view[v.row].text;
            if (g.top.row + v.row == from.row && from.unit >= l.src[v.a] && (from.unit < l.src[v.b] || v.b == l.text.size())) return &v;
        }
        return nullptr;
    };
    if (!find(static_cast<size_t>(pageLines()))) {
        // Deixa a ocorrência a um terço da tela.
        Pos p{ from.row, 0 };
        File f(g.path);
        if (g.wrap && f.ok())
            for (const Row& r : g.index.read(f, from.row, 1)) {
                Layout l = layout(decodeRow(r.bytes));
                std::vector<uint32_t> w = wrap(l, pageCols());
                while (p.sub + 1 < w.size() && l.src[w[p.sub + 1]] <= from.unit) ++p.sub;
            }
        g.top = p;
        g.viewValid = false;
        scrollLines(-static_cast<int64_t>(pageLines() / 3));
    }
    const VisualLine* v = find(g.lines.size());
    if (v && !g.wrap) {
        const Layout& l = g.view[v->row].text;
        auto colAt = [&](uint32_t unit) { return l.col[static_cast<size_t>(std::lower_bound(l.src.begin(), l.src.end(), unit) - l.src.begin())]; };
        uint32_t a = colAt(from.unit), b = to.row == from.row ? colAt(to.unit) : a + 1;
        if (b <= pageCols()) scrollCols(0);
        else if (a < g.left || b > g.left + pageCols()) scrollCols(int64_t{ a } - pageCols() / 3);
    }
    updateStatus();
    repaint();
}

std::u16string selectedText(uint64_t maxBytes, bool& tooBig) {
    std::u16string out;
    tooBig = false;
    File f(g.path);
    if (!hasSelection() || !f.ok()) return out;
    Caret a = selMin(), b = selMax();
    RowPos pa, pb;
    if (!g.index.rowPos(f, a.row, pa) || !g.index.rowPos(f, b.row, pb)) return out;
    if (pb.off - pa.off > maxBytes) { tooBig = true; return out; }
    for (uint64_t row = a.row; row <= b.row;) {
        std::vector<Row> rows = g.index.read(f, row, static_cast<size_t>(std::min<uint64_t>(1000, b.row - row + 1)));
        if (rows.empty()) break;
        for (const Row& r : rows) {
            if (row > a.row && !r.continued) out += u"\r\n";
            std::u16string s = decodeRow(r.bytes);
            size_t from = row == a.row ? std::min<size_t>(a.unit, s.size()) : 0;
            size_t to = row == b.row ? std::min<size_t>(b.unit, s.size()) : s.size();
            out.append(s, from, to - from);
            ++row;
        }
    }
    return out;
}

} // namespace text
