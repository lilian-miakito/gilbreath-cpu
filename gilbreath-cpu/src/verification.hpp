#pragma once

#include "exact.hpp"
#include "offsets.hpp"
#include <primesieve/iterator.hpp>

namespace gb {
inline Result scanSlice(const PrimeTable& table, uint64_t start, uint64_t stop)
{
    const uint64_t maxSpan = start - 7;
    uint64_t span = std::min(maxSpan, hybrid_warm_span(start));
    for (;;) {
        hybrid_begin(start);
        segments(table, start - span, stop, [](const Word* bits, size_t n, uint64_t base) {
            decodeOffsets(bits, n, base, hybrid_feed_offsets);
        });
        const auto v = hybrid_end();
        if (v.status == HYBRID_OK)
            return {v.primes, v.failures, v.first, v.warm, v.last};
        if (v.status == HYBRID_NEED_EXACT || span == maxSpan) return Result::needsExact();
        span = std::min(2 * span, maxSpan);
    }
}

inline uint64_t afterPrimes(uint64_t from, uint64_t count, uint64_t stop)
{
    if (!count || from >= stop) return std::min(from, stop);
    primesieve::iterator it(from, stop - 1);
    uint64_t p;
    do {
        p = it.next_prime();
        if (p >= stop - 1) return stop;
    } while (--count);
    return p + 1;
}

inline bool exactRange(uint64_t start, uint64_t stop, uint64_t depth, uint64_t& count)
{
    constexpr size_t tileSize = 65536;
    count = start <= 2 && 2 < stop ? 1 : 0;
    primesieve::iterator forward(std::max<uint64_t>(3, start), stop - 1);
    uint64_t p = forward.next_prime();
    if (p >= stop) return true;

    std::vector<uint64_t> points;
    if (p > 3) {
        primesieve::iterator back(p - 1);
        do {
            points.push_back(back.prev_prime());
        } while (points.back() != 3 && points.size() <= depth);
        std::reverse(points.begin(), points.end());
    }
    while (p < stop) {
        const size_t history = points.size();
        do {
            points.push_back(p);
            p = forward.next_prime();
        } while (p < stop && points.size() - history < tileSize);
        count += points.size() - history;
        if (!exactTile(points, history, depth)) return false;
        if (p < stop && points.size() - 1 > depth)
            points.erase(points.begin(), points.end() - static_cast<std::ptrdiff_t>(depth) - 1);
    }
    return true;
}
} // namespace gb
