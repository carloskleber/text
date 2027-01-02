// Cores de logs (por regras gerais) e de CSV (uma por coluna).
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace text {

enum class Mode : uint8_t { Plain, Log, Csv };

enum class Level : uint8_t { None, Debug, Info, Warning, Error };

enum class Style : uint8_t {
    Text, Date, Source, Number, String, Debug, Info, Warning, Error,
    Column0, ColumnLast = Column0 + 7   // ciclo de 8 cores para as colunas do CSV
};

// Estilo de cada unidade da linha. O nível é o da primeira palavra de nível encontrada.
Level colorLog(std::u16string_view line, std::vector<Style>& out);

// Situação no começo de uma linha do CSV: um campo entre aspas pode atravessar linhas.
struct CsvState {
    bool quoted = false;
    uint32_t column = 0;
};

// Colore uma linha e deixa em st a situação da seguinte. more: a linha continua no próximo trecho.
void colorCsv(std::u16string_view line, char16_t sep, bool more, CsvState& st, std::vector<Style>& out);

// Separador usado de forma regular nas primeiras linhas, ou 0. Ponto e vírgula tem precedência sobre vírgula,
// que pode ser a decimal.
char16_t csvSeparator(const std::vector<std::u16string>& lines);

// Modo para o arquivo. ext: extensão em minúsculas, com ponto. sep recebe o separador quando o modo é CSV.
Mode guessMode(std::u16string_view ext, const std::vector<std::u16string>& lines, char16_t& sep);

} // namespace text
