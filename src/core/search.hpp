// Busca de texto direto nos bytes do arquivo, sem converter cada linha.
#pragma once
#include "encoding.hpp"
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace text {

// Par maiúscula/minúscula de um caractere (latino, grego e cirílico básicos), ou ele mesmo.
char16_t otherCase(char16_t c);

class Pattern {
public:
    static constexpr size_t npos = static_cast<size_t>(-1);

    Pattern() = default;
    Pattern(std::u16string_view needle, Encoding enc, bool matchCase);

    bool empty() const { return chars_.empty(); }
    size_t maxLen() const { return maxLen_; }   // bytes que uma ocorrência pode ocupar

    // Primeira ou última ocorrência que começa em [0, limit) de p[0..n). len recebe o tamanho em bytes.
    // Em UTF-16, p deve começar no início de um caractere.
    size_t first(const char* p, size_t n, size_t limit, size_t& len) const;
    size_t last(const char* p, size_t n, size_t limit, size_t& len) const;

private:
    size_t at(const char* p, size_t n) const;

    std::vector<std::vector<std::string>> chars_;   // formas aceitas de cada caractere
    std::array<bool, 256> start_{};
    size_t maxLen_ = 0, step_ = 1;
};

} // namespace text
