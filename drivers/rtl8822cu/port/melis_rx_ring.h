#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "airdrop_fast_copy.h"

/* Fixed-slot single-producer/single-consumer RX ring between the USB bulk-IN
 * parser thread and the main AWDL loop.  A slot is handed to the consumer by
 * pointer and stays reserved until consume() is called, avoiding a second
 * full-frame copy on every frame.  head_/tail_ are monotonic counters: the
 * producer publishes with release, the consumer observes with acquire; no
 * mutex is needed because there is exactly one producer (RX thread) and one
 * consumer (main loop).  If the ring is full the newest frame is dropped
 * (return 1) instead of moving head_ under a concurrent peek(). */
template<class Meta, size_t Count, size_t SlotBytes>
class MelisRxRing {
    Meta slots_[Count];
    uint8_t bytes_[Count][SlotBytes];
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};
    bool reserved_ = false;
    size_t reserved_head_ = 0;

public:
    size_t size() const {
        size_t t = tail_.load(std::memory_order_acquire);
        size_t h = head_.load(std::memory_order_relaxed);
        return t >= h ? t - h : 0;
    }
    size_t capacity() const { return Count; }
    size_t slot_bytes() const { return SlotBytes; }

    size_t push(const Meta &meta, const uint8_t *data) {
        const size_t n = meta.len;
        if (!n || n > SlotBytes)
            return 1;
        const size_t tail = tail_.load(std::memory_order_relaxed);
        const size_t head = head_.load(std::memory_order_acquire);
        if (tail - head >= Count)
            return 1;
        const size_t idx = tail % Count;
        slots_[idx] = meta;
        airdrop_fast_copy(bytes_[idx], data, n);
        tail_.store(tail + 1, std::memory_order_release);
        return 0;
    }

    /* Consumer-only: reserve the oldest slot without copying its bytes. */
    bool peek(Meta &meta, const uint8_t **data) {
        if (reserved_)
            return false;
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t tail = tail_.load(std::memory_order_acquire);
        if (head == tail)
            return false;
        const size_t idx = head % Count;
        meta = slots_[idx];
        *data = bytes_[idx];
        reserved_ = true;
        reserved_head_ = head;
        return true;
    }

    void consume() {
        if (!reserved_)
            return;
        head_.store(reserved_head_ + 1, std::memory_order_release);
        reserved_ = false;
    }

    /* Compatibility copy-pop helper for host tests. */
    template<size_t Capacity>
    bool pop(Meta &meta, uint8_t (&out)[Capacity]) {
        if (reserved_)
            return false;
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t tail = tail_.load(std::memory_order_acquire);
        if (head == tail)
            return false;
        const size_t idx = head % Count;
        if (slots_[idx].len > Capacity)
            return false;
        meta = slots_[idx];
        std::memcpy(out, bytes_[idx], meta.len);
        head_.store(head + 1, std::memory_order_release);
        return true;
    }
};
