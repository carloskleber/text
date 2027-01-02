#include "change.hpp"
#include <algorithm>

namespace text {

namespace {
constexpr uint64_t kProbe = 4096;

std::string slice(Source& src, uint64_t from, uint64_t to) {
    std::string s(static_cast<size_t>(to - from), '\0');
    s.resize(src.read(from, s.data(), s.size()));
    return s;
}
} // namespace

void Snapshot::take(Source& src, const FileInfo& info, uint64_t end) {
    info_ = info;
    end_ = end;
    uint64_t n = std::min(kProbe, end);
    head_ = slice(src, 0, n);
    tail_ = slice(src, end - n, end);
}

Change Snapshot::compare(Source& src, const FileInfo& now) const {
    if (now == info_) return Change::None;
    if (now.id != info_.id || now.volume != info_.volume || now.size <= info_.size) return Change::Replaced;
    uint64_t n = std::min(kProbe, end_);
    return slice(src, 0, n) == head_ && slice(src, end_ - n, end_) == tail_ ? Change::Grown : Change::Replaced;
}

} // namespace text
