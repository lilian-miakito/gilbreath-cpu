#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace gb {
struct Counterexample {
    uint64_t row, prime, value;
};

inline uint64_t absoluteDifference(uint64_t a, uint64_t b)
{
    return a >= b ? a - b : b - a;
}

// points contains all odd primes from 3 or at least depth+1 predecessors.
// Cell i is indexed by its right endpoint points[i+1].
inline bool exactTile(const std::vector<uint64_t>& points, size_t history, uint64_t depth)
{
    if (points.empty() || history == points.size()) return true;
    const bool fromOrigin = points.front() == 3;
    if (!fromOrigin && history <= depth)
        throw std::runtime_error("Incomplete predecessor history in exact replay.");
    if (points.size() < 2) return true;

    std::vector<uint64_t> cells(points.size() - 1);
    uint64_t largest = 0, edge = 1; // |3 - 2|
    for (size_t i = 0; i < cells.size(); ++i) {
        cells[i] = (points[i + 1] - points[i]) / 2;
        largest = std::max(largest, cells[i]);
    }
    size_t firstNonzero = 0;
    for (size_t r = 0; r < cells.size() && largest > 1; ++r) {
        if (fromOrigin) {
            edge = absoluteDifference(edge, 2 * cells[r]);
            if (edge != 1) throw Counterexample{r + 2, points[r + 1], edge};
        }
        if (r == depth) {
            const size_t begin = std::max(r, history ? history - 1 : 0);
            return std::all_of(cells.begin() + static_cast<std::ptrdiff_t>(begin), cells.end(), [](uint64_t v){ return v <= 1; });
        }

        // Zeroes before the first nonzero cell stay zero when differenced.
        const size_t begin = std::max(r + 1, firstNonzero);
        firstNonzero = cells.size();
        largest = 0;
        uint64_t left = cells[begin - 1];
        for (size_t i = begin; i < cells.size(); ++i) {
            const uint64_t old = cells[i];
            cells[i] = absoluteDifference(old, left);
            left = old;
            if (cells[i] && firstNonzero == cells.size()) firstNonzero = i;
            largest = std::max(largest, cells[i]);
        }
    }
    // A binary row stays binary. At the true left edge |1-2b|=1.
    return true;
}

// At base+d a nonbinary cell needs a nonbinary ancestor at base among
// its last d+1 columns. Before start the base row has no local guarantee.
template<class Advance, class Check>
bool checkDescendants(uint64_t start, uint64_t stop, uint64_t first, uint64_t last,
                      uint64_t delta, Advance advance, Check check)
{
    const uint64_t boundary = advance(start, delta, stop);
    const uint64_t lo = std::max(start, first);
    const uint64_t hi = advance(last + 1, delta, stop);
    if (lo <= boundary)
        return check(start, std::max(boundary, hi));
    return (start == boundary || check(start, boundary)) && (lo >= hi || check(lo, hi));
}

// stop bounds the number of possible rows even if the entire prefix is needed.
template<class Check>
uint64_t resolveDepth(uint64_t depth, uint64_t stop, Check check)
{
    for (;;) {
        if (check(depth)) return depth;
        if (depth >= stop) throw std::logic_error("Nonbinary row beyond the finite triangle.");
        depth = depth <= stop / 2 ? depth * 2 : stop;
    }
}
} // namespace gb
