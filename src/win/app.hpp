// Estado do programa e funções compartilhadas entre os arquivos da janela.
//
// Tudo roda numa única thread. Indexação e busca avançam em fatias de poucos milissegundos quando não há
// mensagens, então a janela continua respondendo enquanto um arquivo grande é percorrido.
#pragma once
#include "file.hpp"
#include "../core/color.hpp"
#include "../core/encoding.hpp"
#include "../core/lineindex.hpp"
#include "../core/search.hpp"
#include <compare>
#include <memory>
#include <string>
#include <vector>

namespace text {

constexpr UINT_PTR kPollTimer = 1, kWorkTimer = 2, kDragTimer = 3;
constexpr ULONGLONG kSliceMs = 8;
constexpr size_t kBlock = 1024 * 1024;
constexpr int kDefaultPt = 11, kMinPt = 6, kMaxPt = 48;

// Topo da tela: trecho e, com quebra de linha, a linha visual dentro dele.
struct Pos {
    uint64_t row = 0;
    uint32_t sub = 0;
    auto operator<=>(const Pos&) const = default;
};

// Ponto do texto: trecho e unidade UTF-16 dentro dele.
struct Caret {
    uint64_t row = 0;
    uint32_t unit = 0;
    auto operator<=>(const Caret&) const = default;
};

struct ViewRow {
    Layout text;
    std::vector<Style> style;   // por unidade original; vazio sem cores
    Level level = Level::None;
    uint64_t line = 0;
    bool continued = false;
};

// Linha visual: unidades [a, b) de view[row].
struct VisualLine {
    size_t row;
    uint32_t a, b;
};

struct FindJob {
    Pattern pattern;
    bool active = false, back = false, wrapped = false;
    uint64_t at = 0, origin = 0;   // próximo byte a examinar e ponto de partida
};

struct App {
    HINSTANCE inst{};
    HWND wnd{}, pane{}, status{};   // janela, área do texto (com as barras de rolagem) e barra de status
    HWND label{}, edit{}, matchCase{}, go{};   // barra de busca
    HFONT font{}, uiFont{};
    int dpi = 96, pt = kDefaultPt, cw = 8, ch = 16;
    bool numbers = true, wrap = false;
    bool barOpen = false, barGoto = false;

    std::wstring path;
    bool autoEnc = true, autoMode = true;
    Detected enc;
    Mode mode = Mode::Plain;
    char16_t sep = u',';

    // Índice em uso e, numa recarga, o novo, que só o substitui quando já cobre a tela.
    LineIndex index;
    std::unique_ptr<LineIndex> next;
    Detected nextEnc;
    Mode nextMode = Mode::Plain;
    char16_t nextSep = u',';
    bool working = false;        // há indexação em andamento
    bool onlyGrew = false;       // a recarga em andamento só acrescenta: seleção e busca continuam válidas
    bool unavailable = false;
    bool emptied = false;        // a última consulta encontrou o arquivo vazio
    FileInfo target;             // estado do arquivo quando a indexação em andamento começou
    Snapshot snap;

    Pos top, anchor;             // anchor: onde o usuário deixou a tela; sobrevive a um arquivo temporariamente menor
    bool follow = false;         // o usuário está no fim: acompanha o crescimento
    bool goEnd = false;          // ir ao fim assim que a indexação terminar
    uint64_t goLine = 0;         // ir a esta linha assim que for indexada; 0 = nenhuma
    uint32_t left = 0, maxWidth = 0;   // rolagem horizontal, em colunas
    std::vector<ViewRow> view;
    std::vector<VisualLine> lines;
    bool viewValid = false;

    Caret selFrom, selTo;        // de onde o arraste partiu e onde está
    bool dragging = false;
    uint64_t hitOff = 0;         // última ocorrência encontrada
    bool hitValid = false;
    FindJob find;
    std::wstring note;           // aviso na barra de status até a próxima ação
};

extern App g;

// main.cpp
void updateStatus();
void updateWorkTimer();

// view.cpp
int gutter();
uint64_t pageLines();
Pos maxTop();
void updateBars();
void refresh();                  // conteúdo ou posição mudou: relê a tela e atualiza barras e status
void relayout();                 // largura, fonte ou quebra mudou
void scrollTo(Pos top);
void scrollLines(int64_t d);
void scrollEnd();
void scrollCols(int64_t to);
void onVScroll(int code);
void onHScroll(int code);
void makeFont();
void paint();
void mouseDown(int x, int y, bool extend);
void mouseDrag(int x, int y);
void mouseUp();
void mouseDouble(int x, int y);
bool hasSelection();
void clearSelection();
void selectAll();
void reveal(Caret from, Caret to);   // seleciona e traz para a tela
std::u16string selectedText(uint64_t maxBytes, bool& tooBig);
std::u16string decodeRow(const std::string& bytes, size_t upTo = static_cast<size_t>(-1));

// reload.cpp
bool openFile(const std::wstring& name);
void workSlice();
void poll();
void reload(bool fresh);

// find.cpp
void createBar();
void placeBar(int width, int bottom);
int barHeight();
void openBar(bool gotoLine);
void closeBar();
void barEnter(bool back);
void findNext(bool back);
void findSlice();
void cancelFind();
void gotoLine(uint64_t line);   // a partir de 1

} // namespace text
