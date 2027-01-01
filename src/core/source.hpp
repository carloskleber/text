// Origem de bytes com acesso por posição: arquivo no Windows, memória nos testes.
#pragma once
#include <cstddef>
#include <cstdint>

namespace text {

struct Source {
    virtual ~Source() = default;
    // Lê até n bytes a partir de off. Devolve quantos leu; 0 no fim do arquivo ou em erro.
    virtual size_t read(uint64_t off, char* buf, size_t n) = 0;
};

} // namespace text
