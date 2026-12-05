// Included in EratBig.cpp only, after the original Erat declarations.
#pragma once
#include "prime-bytes.hpp"
#include <primesieve/pmath.hpp>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#include "lanes.hpp"

namespace bands {
// Rank at each 240-integer boundary gives O(1) initialization per factor.
// The successor within a band is the next element of its immutable array.
struct Ranks {
  std::vector<uint32_t> prefix;
  std::vector<uint32_t> primes;
  Ranks() {
    const auto* bytes = cofactors::sharedPrimeBytes();
    const size_t words = (uint64_t(cofactors::maxCofactor)/30+8)/8;
    prefix.reserve(words);
    const size_t capacity = primesieve::primeCountUpper(cofactors::maxCofactor) + 1;
    primes.reserve(capacity);
    for (size_t w=0; w<words; ++w) {
      prefix.push_back(static_cast<uint32_t>(primes.size()));
      uint64_t bits;
      std::memcpy(&bits, bytes+8*w, 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
      bits = __builtin_bswap64(bits);
#endif
      while (bits) {
        const unsigned i = __builtin_ctzll(bits);
        const auto q = uint32_t(240*w + 30*(i/8) + cofactors::offsets[i%8]);
        primes.push_back(q);
        bits &= bits-1;
      }
    }
    primes.push_back(UINT32_MAX);
  }
  uint32_t first(uint32_t lower, const uint8_t* bytes) const {
    const uint32_t byte = (lower-7)/30;
    const size_t w = byte/8;
    uint64_t bits;
    std::memcpy(&bits,bytes+8*w,8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    bits = __builtin_bswap64(bits);
#endif
    const unsigned offset = __builtin_popcount(255u ^ cofactors::suffixes[lower-30*byte]);
    const unsigned n = 8*(byte%8)+offset;
    const uint64_t before = n==64 ? bits : bits & ((uint64_t(1)<<n)-1);
    return prefix[w] + __builtin_popcountll(before);
  }
};
inline const Ranks& sharedRanks() { static const Ranks r; return r; }

struct Factor {
  uint32_t prime, key;
};

class Worker {
  const uint8_t* primeBytes = cofactors::sharedPrimeBytes();
  const Ranks& ranks = sharedRanks();
  const uint64_t stop;
  const size_t spanBytes;
  static constexpr unsigned bandShift = __builtin_ctz(tuning::bandKiB * 1024 / sizeof(uint32_t));
  std::vector<std::vector<Factor>> bands;
  Lanes lanes;
  uint64_t origin=0, last=0;
  bool prepared=false;

  uint32_t value(const Factor& f) const {
    return ranks.primes[f.key];
  }
  size_t bandOf(uint32_t key) const {
    return key >> bandShift;
  }
  uint64_t advance(Factor& f, uint64_t keyLimit) {
    uint64_t product=uint64_t(f.prime)*value(f);
    while (product<=last && f.key<keyLimit) {
      const uint64_t distance=product-origin;
      const size_t byte=distance/30;
      lanes.add(byte,unsigned(distance-30*byte));
      ++f.key;
      product=uint64_t(f.prime)*value(f);
    }
    return product;
  }
  void generate() {
    for (size_t b=0; b<bands.size(); ++b) {
      auto& due = bands[b];
      const uint64_t limit=uint64_t(b+1) << bandShift;
      size_t kept=0;
      for (auto f: due) {
        const uint64_t product=advance(f,limit);
        if (product>stop) continue;
        if (f.key<limit) { due[kept++]=f; continue; }
        // Same-block migrations always go to a higher, unprocessed band.
        bands[bandOf(f.key)].push_back(f);
      }
      due.resize(kept);
    }
  }
public:
  Worker(uint64_t bound, size_t parentBytes)
    : stop(bound), spanBytes(parentBytes * tuning::groupSegments), bands(1 + (ranks.primes.size() >> bandShift)) {
    lanes.init(spanBytes, std::min(parentBytes, size_t(tuning::outputTileKiB) * 1024));
  }
  void add(uint64_t p,uint64_t segmentLow) {
    const uint64_t lower=std::max(p,(segmentLow+6)/p+1);
    if (lower>stop/p) return;
    Factor f{uint32_t(p),ranks.first(uint32_t(lower),primeBytes)};
    uint64_t product=p*value(f);
    // A prime first introduced at p^2 partway through a prepared block
    // must also clear its remaining hits in that block before it is read.
    if (prepared && product<=last)
      product=advance(f,UINT64_MAX);
    if (product<=stop) {
      bands[bandOf(f.key)].push_back(f);
    }
  }
  void apply(primesieve::Vector<uint64_t>& sieve,uint64_t segmentLow) {
    const uint64_t at=segmentLow+6;
    if (!prepared || at>last) {
      origin=at;
      // Residues occupy byte offsets 1..25 relative to origin; d/30
      // is in the block exactly when d < 30*spanBytes.
      last=std::min(stop,origin+30*spanBytes-1);
      generate();
      prepared=true;
    }
    lanes.apply(reinterpret_cast<uint8_t*>(sieve.data()),sieve.size()*8,(at-origin)/30);
  }
};
} // namespace bands
