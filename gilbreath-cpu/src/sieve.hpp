#pragma once

#include <primesieve.h>
#include <primesieve/pmath.hpp>
#include "Erat.hpp"
#include "tuning.hpp"
#include "MemoryPool.hpp"
#include "PreSieve.hpp"
#include "replay.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace gb {
using Clock = std::chrono::steady_clock;
using Word = uint64_t;
constexpr uint8_t wheelOffsets[] = {7, 11, 13, 17, 19, 23, 29, 31};
inline double since(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

inline uint64_t number(std::string_view text)
{
    uint64_t val;
    auto parsed = std::from_chars(text.data(), text.data() + text.size(), val);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        throw std::runtime_error("Expected an unsigned decimal integer.");
    return val;
}

struct PrimeTable {
    struct Release { void operator()(uint32_t *p) const { primesieve_free(p); } };
    std::unique_ptr<uint32_t, Release> storage;
    size_t count = 0;
    uint64_t bound = 0;

    void cover(uint64_t stop)
    {
        uint64_t need = primesieve::isqrt(stop);
        if (need <= bound) return;
        constexpr uint64_t factorLookahead = 65536;
        const uint64_t padded = std::min<uint64_t>(UINT32_MAX, need + factorLookahead);
        storage.reset(static_cast<uint32_t *>(primesieve_generate_primes(0, padded, &count, UINT32_PRIMES)));
        if (!storage || count == 0) throw std::runtime_error("Cannot build the prime factor table.");
        bound = padded;
    }

    const uint32_t *first() const { return storage.get(); }
    const uint32_t *last() const { return first() + count; }
};

struct Result {
    uint64_t primes = 0, failures = 0, first = 0, warm = 0, last = 0;
    bool incomplete = false;
    static Result needsExact() {
        Result result;
        result.incomplete = true;
        return result;
    }

    void add(const Result& other) {
        primes += other.primes;
        failures += other.failures;
        warm += other.warm;
        last = std::max(last, other.last);
        incomplete |= other.incomplete;
        if (other.first && (!first || other.first < first)) first = other.first;
    }
};

struct LocalSieve : primesieve::Erat {
    using Erat::addSievingPrime;
    using Erat::hasNextSegment;
    using Erat::init;
    using Erat::nextPrime;
    using Erat::segmentHigh_;
    using Erat::segmentLow_;
    using Erat::sieve_;
    using Erat::sieveSegment;
};

template<class Consume>
void segments(const PrimeTable& table, uint64_t from, uint64_t stop, Consume consume)
{
    primesieve::MemoryPool memory;
    LocalSieve sieve;
    sieve.init(from, stop - 1, tuning::sieveKiB, memory);
    const auto* factor = std::upper_bound(table.first(), table.last(), primesieve::PreSieve::getMaxPrime());
    while (sieve.hasNextSegment()) {
        const uint64_t base = sieve.segmentLow_;
        while (factor != table.last() && uint64_t(*factor) * *factor <= sieve.segmentHigh_)
            sieve.addSievingPrime(*factor++);
        sieve.sieveSegment();
        consume(sieve.sieve_.data(), sieve.sieve_.size(), base);
    }
}
} // namespace gb
