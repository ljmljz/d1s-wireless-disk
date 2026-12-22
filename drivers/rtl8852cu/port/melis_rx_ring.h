#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

/* Fixed-slot RX ring between the USB bulk-IN parser thread and the main AWDL
 * loop.  A slot is handed to the consumer by pointer and stays reserved until
 * consume() is called, avoiding a second full-frame copy on every frame. */
template<class Meta, size_t Count, size_t SlotBytes>
class MelisRxRing {
    Meta slots_[Count];
    uint8_t bytes_[Count][SlotBytes];
    size_t head_ = 0, count_ = 0;
    bool reserved_ = false;

public:
    size_t size() const { return count_; }
    size_t capacity() const { return Count; }
    size_t slot_bytes() const { return SlotBytes; }

    size_t push(const Meta &meta, const uint8_t *data) {
        const size_t n = meta.len;
        if (!n || n > SlotBytes)
            return 1;
        size_t drops = 0;
        if (count_ == Count) {
            if (reserved_)
                return 1;
            head_ = (head_ + 1) % Count;
            --count_;
            ++drops;
        }
        const size_t tail = (head_ + count_) % Count;
        slots_[tail] = meta;
        std::memcpy(bytes_[tail], data, n);
        ++count_;
        return drops;
    }

    /* Consumer-only: reserve the oldest slot without copying its bytes. */
    bool peek(Meta &meta, const uint8_t **data) {
        if (!count_ || reserved_)
            return false;
        meta = slots_[head_];
        *data = bytes_[head_];
        reserved_ = true;
        return true;
    }

    void consume() {
        if (!reserved_)
            return;
        reserved_ = false;
        head_ = (head_ + 1) % Count;
        --count_;
    }

    /* Compatibility copy-pop helper for host tests. */
    template<size_t Capacity>
    bool pop(Meta &meta, uint8_t (&out)[Capacity]) {
        if (!count_ || slots_[head_].len > Capacity)
            return false;
        meta = slots_[head_];
        std::memcpy(out, bytes_[head_], meta.len);
        reserved_ = false;
        head_ = (head_ + 1) % Count;
        --count_;
        return true;
    }
};
