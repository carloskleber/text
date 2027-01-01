// Detecção de mudanças no arquivo, sem depender de notificações do sistema.
#pragma once
#include "source.hpp"
#include <cstdint>
#include <string>

namespace text {

struct FileInfo {
    uint64_t size = 0;
    uint64_t time = 0;       // última gravação
    uint64_t id = 0;         // identidade no volume: muda quando o arquivo é substituído
    uint32_t volume = 0;
    bool operator==(const FileInfo&) const = default;
};

enum class Change { None, Grown, Replaced };

// O que foi lido: dados do arquivo e cópia das pontas, para saber se ele só cresceu.
class Snapshot {
public:
    // end: até onde o arquivo foi indexado.
    void take(Source& src, const FileInfo& info, uint64_t end);
    Change compare(Source& src, const FileInfo& now) const;
    const FileInfo& info() const { return info_; }

private:
    FileInfo info_;
    uint64_t end_ = 0;
    std::string head_, tail_;
};

} // namespace text
