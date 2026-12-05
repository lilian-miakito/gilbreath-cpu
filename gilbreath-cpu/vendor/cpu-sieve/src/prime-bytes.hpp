#pragma once
#include "Erat.hpp"
#include "MemoryPool.hpp"
#include "PreSieve.hpp"
#include <primesieve/pmath.hpp>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace cofactors {
constexpr uint32_t maxCofactor = 3200000000u;
// Keep the cofactor sieve in its original wheel-30 layout. Every 30
// consecutive integers cost one byte, with no temporary array of primes.
struct PrimeBytes : private primesieve::Erat {
  std::vector<uint8_t> bytes;
  PrimeBytes() : bytes(maxCofactor / 30 + 16, 0) {
    primesieve::MemoryPool pool;
    const unsigned root = primesieve::isqrt(unsigned(maxCofactor));
    std::vector<bool> composite(root + 1);
    std::vector<unsigned> factors;
    for (unsigned p = 2; p <= root; ++p) {
      if (composite[p]) continue;
      if (p > primesieve::PreSieve::getMaxPrime()) factors.push_back(p);
      if (p <= root / p)
        for (unsigned i = p*p; i <= root; i += p) composite[i] = true;
    }
    init(7, maxCofactor, 1024, pool);
    auto factor = factors.begin();
    while (hasNextSegment()) {
      const auto byte = segmentLow_ / 30;
      while (factor != factors.end() && uint64_t(*factor) * *factor <= segmentHigh_)
        addSievingPrime(*factor++);
      sieveSegment();
      std::memcpy(bytes.data() + byte, sieve_.data(), sieve_.size() * sizeof(uint64_t));
    }
  }
};
inline const uint8_t* sharedPrimeBytes() {
  static const PrimeBytes table;
  return table.bytes.data();
}
constexpr unsigned offsets[] = {7,11,13,17,19,23,29,31};
constexpr auto suffixes = [] {
  std::array<uint8_t,37> masks{};
  for (unsigned rem = 0; rem < masks.size(); ++rem)
    for (unsigned i = 0; i < 8; ++i)
      if (offsets[i] >= rem) masks[rem] |= uint8_t(1u << i);
  return masks;
}();
constexpr uint8_t mask[] = {
  255,254,255,255,255,253,255,251,255,255,255,247,255,239,255,
  255,255,223,255,255,255,255,255,191,255,127,255,255,255,255
};
} // namespace cofactors
