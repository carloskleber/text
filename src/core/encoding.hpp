// Codificação: detecção, conversão para UTF-16 e largura das células na tela.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace text {

enum class Encoding : uint8_t { Utf8, Utf16LE, Utf16BE, Cp1252 };

struct Detected {
    Encoding enc = Encoding::Utf8;
    uint32_t bom = 0;   // bytes do BOM a pular
};

// Examina o começo do arquivo. Sem BOM, um trecho que não é UTF-8 válido é Windows-1252.
Detected detect(std::string_view head);

// Tamanho do BOM de enc no começo do arquivo (para quando a codificação é escolhida à mão).
uint32_t bomSize(std::string_view head, Encoding enc);

// cut: o fim do trecho pode ter partido um caractere, o que não conta como erro.
bool validUtf8(std::string_view s, bool cut = false);

// Converte uma linha. Com fallback, uma linha que não é UTF-8 válido é lida como Windows-1252.
std::u16string decode(std::string_view s, Encoding enc, bool fallback);

// Linha pronta para desenhar: tabulações viram espaços e controles viram "·".
struct Layout {
    std::u16string text;
    std::vector<uint32_t> src;   // posição, na linha original, de cada unidade de text; o último item é o tamanho dela
    std::vector<uint32_t> col;   // coluna de cada unidade de text; o último item é a largura total
    uint32_t width() const { return col.empty() ? 0 : col.back(); }
};
Layout layout(std::u16string_view s, uint32_t tab = 8);

// Quebra de linha na tela: unidade em que começa cada linha visual de até cols colunas (a primeira é 0).
// Prefere quebrar depois de um espaço.
std::vector<uint32_t> wrap(const Layout& l, uint32_t cols);

// Byte de um caractere em Windows-1252, ou -1 se não existe nela.
int toCp1252(char16_t c);

} // namespace text
