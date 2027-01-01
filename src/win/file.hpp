// Arquivo aberto só para leitura, sem impedir que outros programas o gravem, renomeiem ou apaguem.
// O programa o abre a cada operação e fecha em seguida.
#pragma once
#include "../core/change.hpp"
#include "../core/source.hpp"
#include <windows.h>
#include <string>

namespace text {

class File : public Source {
public:
    explicit File(const std::wstring& path);
    ~File() override { if (ok()) CloseHandle(h_); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    bool ok() const { return h_ != INVALID_HANDLE_VALUE; }
    DWORD error() const { return error_; }   // falha ao abrir ou ao ler; 0 se não houve
    bool info(FileInfo& out) const;
    size_t read(uint64_t off, char* buf, size_t n) override;

private:
    HANDLE h_;
    DWORD error_ = 0;
};

} // namespace text
