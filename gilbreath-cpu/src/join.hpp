#pragma once

#include "verification.hpp"
#include "workers.hpp"
#include <sstream>

namespace gb {
struct Interval {
    uint64_t start, stop, primes, depth;

    // A certified prefix stays binary at every greater depth, including its left edge.
    bool extend(const Interval& next)
    {
        if (depth != next.depth && !(start == 2 && depth < next.depth)) return false;
        stop = next.stop;
        primes += next.primes;
        depth = next.depth;
        return true;
    }
};

inline std::vector<Interval> readIntervals(std::istream& input)
{
    std::vector<Interval> intervals;
    std::string line;
    while (std::getline(input, line)) {
        if (input.eof()) throw std::runtime_error("Truncated verifier output.");
        std::istringstream fields(line);
        std::string kind, bounds, field;
        if (!(fields >> kind) || kind == "summary") continue;
        fields >> bounds;
        const auto comma = bounds.find(',');
        if ((kind != "prefix" && kind != "window") || bounds.empty() || bounds.front() != '[' ||
            bounds.back() != ')' || comma == std::string::npos)
            throw std::runtime_error("Expected verifier interval output.");
        Interval w{number(bounds.substr(1, comma - 1)), number(bounds.substr(comma + 1, bounds.size() - comma - 2)), 0, 0};
        bool counted = false, verified = false, initial = false;
        while (fields >> field) {
            if (field.compare(0, 7, "primes=") == 0) {
                if (counted) throw std::runtime_error("Duplicate prime count.");
                w.primes = number(field.substr(7));
                counted = true;
            } else if (field.compare(0, 6, "depth=") == 0) {
                if (w.depth) throw std::runtime_error("Duplicate depth.");
                w.depth = number(field.substr(6));
                if (!w.depth) throw std::runtime_error("Invalid depth.");
            } else if (field.compare(0, 9, "failures=") == 0) {
                if (verified || number(field.substr(9)) != 0) throw std::runtime_error("Invalid failure count.");
                verified = true;
            } else if (field.compare(0, 17, "initial_failures=") == 0) {
                if (initial || kind != "prefix" || number(field.substr(17)) != 0)
                    throw std::runtime_error("Invalid initial failure count.");
                initial = true;
            }
        }
        constexpr uint64_t limit = uint64_t{1} << 62;
        if (!verified || !counted || !w.depth || w.depth >= limit || w.start < 2 || w.start >= w.stop ||
            w.stop >= limit || w.primes > w.stop - w.start || (kind == "prefix") != (w.start == 2))
            throw std::runtime_error("Invalid or unsuccessful interval.");
        intervals.push_back(w);
    }
    if (input.bad() || !input.eof() || intervals.empty()) throw std::runtime_error("Incomplete or empty interval input.");
    std::sort(intervals.begin(), intervals.end(), [](const Interval& a, const Interval& b) { return a.start < b.start; });
    for (size_t i = 1; i < intervals.size(); ++i)
        if (intervals[i - 1].stop != intervals[i].start)
            throw std::runtime_error("Intervals must be contiguous and disjoint.");
    return intervals;
}

inline Interval joinIntervals(std::vector<Interval> intervals, uint64_t workers)
{
    for (;;) {
        size_t groups = 0;
        uint64_t target = 0;
        for (const Interval w : intervals) {
            target = std::max(target, w.depth);
            if (!groups || !intervals[groups - 1].extend(w)) intervals[groups++] = w;
        }
        intervals.resize(groups);
        if (groups == 1) return intervals.front();

        const auto pending = std::count_if(intervals.begin(), intervals.end(), [target](const Interval& w) {
            return w.start != 2 && w.depth < target;
        });
        WorkerPool pool(static_cast<unsigned>(std::min(workers, static_cast<uint64_t>(pending))));
        std::vector<std::future<void>> repairs;
        for (auto& w : intervals) {
            if (w.depth == target) continue;
            if (w.start == 2) {
                w.depth = target;
                continue;
            }
            repairs.push_back(pool.submit([&w, target] {
                const uint64_t local = w.depth;
                w.depth = resolveDepth(target, w.stop, [&](uint64_t d) {
                    // Beyond the first d-local endpoints, every ancestor lies inside this interval.
                    const uint64_t delta = d - local;
                    const uint64_t stop = delta >= w.primes ? w.stop : afterPrimes(w.start, delta, w.stop);
                    uint64_t count;
                    return exactRange(w.start, stop, d, count);
                });
            }));
        }
        for (auto& repair : repairs) repair.get();
    }
}

inline Interval join(std::istream& input, uint64_t workers)
{
    if (!workers || workers > 384) throw std::runtime_error("Invalid worker count.");
    return joinIntervals(readIntervals(input), workers);
}
} // namespace gb
