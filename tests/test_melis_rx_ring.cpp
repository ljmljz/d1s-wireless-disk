#include "melis_rx_ring.h"
#include <cassert>
#include <deque>
#include <random>
#include <vector>

int main() {
    struct Header { size_t len; unsigned seq; };
    MelisRxRing<Header, 5, 47> ring;
    std::deque<std::pair<unsigned, std::vector<uint8_t>>> expected;
    std::mt19937 rng(38);
    uint8_t out[47];
    Header h;
    for (unsigned seq = 0; seq < 10000; ++seq) {
        if (rng() % 3 == 0) {
            if (!expected.empty() && rng() & 1) {
                const uint8_t *ptr = nullptr;
                assert(ring.peek(h, &ptr));
                const auto &item = expected.front();
                assert(h.seq == item.first && h.len == item.second.size());
                assert(std::memcmp(ptr, item.second.data(), h.len) == 0);
                ring.consume();
                expected.pop_front();
            } else {
                bool got = ring.pop(h, out);
                assert(got == !expected.empty());
                if (expected.empty()) continue;
                const auto &item = expected.front();
                assert(h.seq == item.first && h.len == item.second.size());
                assert(std::memcmp(out, item.second.data(), h.len) == 0);
                expected.pop_front();
            }
        } else {
            const size_t n = rng() % 49;
            std::vector<uint8_t> data(n);
            for (auto &v : data) v = rng();
            size_t dropped = 0;
            if (!n || n > sizeof(out)) {
                ++dropped;
            } else {
                expected.emplace_back(seq, data);
                while (expected.size() > 5) {
                    expected.pop_front();
                    ++dropped;
                }
            }
            assert(ring.push({n, seq}, data.data()) == dropped);
        }
        assert(ring.size() == expected.size());
    }
}
