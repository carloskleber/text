// Índice esparso de linhas: posição de uma a cada 1024, para abrir arquivos de vários GB sem carregá-los.
//
// "Linha" é a do arquivo (terminada em LF). "Trecho" (row) é a unidade de exibição e de rolagem:
// quase sempre a linha inteira; linhas acima de 64 KB são divididas em vários trechos.
#pragma once
#include "encoding.hpp"
#include "source.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace text {

constexpr uint64_t kMaxRow = 64 * 1024;         // bytes por trecho (até 3 a mais, para não partir caractere)
constexpr uint64_t kRowsPerMark = 1024;
constexpr uint64_t kBytesPerMark = 1024 * 1024;

struct Row {
    std::string bytes;       // sem CR/LF
    uint64_t line = 0;       // número da linha, a partir de 0
    bool continued = false;  // continuação de uma linha longa
};

class LineIndex {
public:
    LineIndex() : LineIndex(Encoding::Utf8, 0) {}
    LineIndex(Encoding enc, uint64_t start);

    // Recebe os próximos bytes do arquivo, a partir de pos(). Em UTF-16, um byte ímpar no fim não é consumido.
    void feed(const char* p, size_t n);

    uint64_t pos() const { return at_.pos; }
    uint64_t rows() const { return at_.row + (at_.pos > at_.start); }
    uint64_t lines() const { return at_.line + (at_.cont || at_.pos > at_.start); }
    size_t memory() const { return marks_.capacity() * sizeof(Mark); }

    // Lê count trechos a partir de first. Devolve menos no fim do arquivo ou se a leitura falhar.
    std::vector<Row> read(Source& src, uint64_t first, size_t count) const;

private:
    struct State {
        uint64_t pos, start;   // próximo byte e começo do trecho atual
        uint64_t row, line;    // números do trecho atual
        bool cont;             // o trecho atual continua uma linha longa
    };
    struct Mark { uint64_t off, row, lineCont; };

    template <class F> void split(State& s, const char* p, size_t n, F onRow) const;

    Encoding enc_;
    State at_;
    std::vector<Mark> marks_;
};

} // namespace text
