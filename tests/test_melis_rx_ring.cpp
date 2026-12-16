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
    size_t bytes = 0;
    uint8_t out[47];
    Header h;
    for (unsigned seq = 0; seq < 10000; ++seq) {
        if (rng() % 3 == 0) {
            assert(ring.pop(h, out) == !expected.empty());
            if (expected.empty()) continue;
            const auto &item = expected.front();
            assert(h.seq == item.first && h.len == item.second.size());
            assert(std::memcmp(out, item.second.data(), h.len) == 0);
            bytes -= h.len;
            expected.pop_front();
        } else {
            const size_t n = rng() % 49;
            std::vector<uint8_t> data(n);
            for (auto &v : data) v = rng();
            size_t dropped = 0;
            if (!n || n > sizeof(out)) {
                ++dropped;
            } else {
                expected.emplace_back(seq, data);
                bytes += n;
                while (bytes > sizeof(out) || expected.size() > 5) {
                    bytes -= expected.front().second.size();
                    expected.pop_front();
                    ++dropped;
                }
            }
            assert(ring.push({n, seq}, data.data()) == dropped);
        }
        assert(ring.size() == expected.size());
    }
}
