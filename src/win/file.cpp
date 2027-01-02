#include "file.hpp"
#include <algorithm>

namespace text {

File::File(const std::wstring& path)
    : h_(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {
    if (!ok()) error_ = GetLastError();
}

bool File::info(FileInfo& out) const {
    BY_HANDLE_FILE_INFORMATION i;
    if (!ok() || !GetFileInformationByHandle(h_, &i)) return false;
    auto join = [](DWORD hi, DWORD lo) { return static_cast<uint64_t>(hi) << 32 | lo; };
    out.size = join(i.nFileSizeHigh, i.nFileSizeLow);
    out.time = join(i.ftLastWriteTime.dwHighDateTime, i.ftLastWriteTime.dwLowDateTime);
    out.id = join(i.nFileIndexHigh, i.nFileIndexLow);
    out.volume = i.dwVolumeSerialNumber;
    return true;
}

size_t File::read(uint64_t off, char* buf, size_t n) {
    size_t total = 0;
    while (ok() && total < n) {
        uint64_t at = off + total;
        OVERLAPPED o{};
        o.Offset = static_cast<DWORD>(at);
        o.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD got = 0;
        if (!ReadFile(h_, buf + total, static_cast<DWORD>(std::min<size_t>(n - total, 1u << 30)), &got, &o)) {
            if (GetLastError() != ERROR_HANDLE_EOF) error_ = GetLastError();
            break;
        }
        if (!got) break;
        total += got;
    }
    return total;
}

} // namespace text
