#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

/* Caller serializes access. Metadata and bytes wrap independently; a pop
 * copies the payload before the producer can reuse it during the callback. */
template<class Meta, size_t Count, size_t Bytes>
class MelisRxRing {
    Meta slots_[Count];
    uint8_t bytes_[Bytes];
    size_t head_ = 0, count_ = 0, start_ = 0, used_ = 0;

    void discard() {
        const size_t n = slots_[head_].len;
        start_ = (start_ + n) % Bytes;
        used_ -= n;
        head_ = (head_ + 1) % Count;
        --count_;
    }

public:
    size_t size() const { return count_; }

    size_t push(const Meta &meta, const uint8_t *data) {
        const size_t n = meta.len;
        if (!n || n > Bytes)
            return 1;
        size_t drops = 0;
        while (count_ == Count || n > Bytes - used_) {
            discard();
            ++drops;
        }
        const size_t pos = (start_ + used_) % Bytes;
        const size_t first = n < Bytes - pos ? n : Bytes - pos;
        std::memcpy(bytes_ + pos, data, first);
        std::memcpy(bytes_, data + first, n - first);
        slots_[(head_ + count_) % Count] = meta;
        used_ += n;
        ++count_;
        return drops;
    }

    template<size_t Capacity>
    bool pop(Meta &meta, uint8_t (&out)[Capacity]) {
        if (!count_ || slots_[head_].len > Capacity)
            return false;
        meta = slots_[head_];
        const size_t n = meta.len;
        const size_t first = n < Bytes - start_ ? n : Bytes - start_;
        std::memcpy(out, bytes_ + start_, first);
        std::memcpy(out + first, bytes_, n - first);
        discard();
        return true;
    }
};
