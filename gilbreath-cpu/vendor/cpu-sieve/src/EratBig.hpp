///
/// @file  EratBig.hpp
///
/// Copyright (C) 2026 Kim Walisch, <kim.walisch@gmail.com>
///
/// This file is distributed under the BSD License. See the COPYING
/// file in the top level directory.
///

#ifndef ERATBIG_HPP
#define ERATBIG_HPP

#include "Wheel.hpp"

#include <primesieve/macros.hpp>
#include <primesieve/Vector.hpp>

#include <stdint.h>
#include <memory>
namespace bands { class Worker; }

namespace primesieve {

class MemoryPool;
class SievingPrime;

/// EratBig is an implementation of the segmented sieve of
/// Eratosthenes optimized for big sieving primes that have
/// very few multiples per segment.
///
class EratBig : public Wheel210_t
{
public:
  void init(uint64_t lowerPrime, uint64_t stop, uint64_t maxPrime, const Vector<uint64_t>& sieve, MemoryPool&);
  NOINLINE void crossOff(Vector<uint64_t>& sieve, uint64_t segmentLow);
  void addSievingPrime(uint64_t prime, uint64_t segmentLow);
  bool hasSievingPrimes() const { return bands_ || !buckets_.empty(); }
private:
  uint64_t maxPrime_ = 0;
  uint64_t log2SieveBytes_ = 0;
  uint64_t moduloSieveBytes_ = 0;
  std::shared_ptr<bands::Worker> bands_;
  MemoryPool* memoryPool_ = nullptr;
  Vector<SievingPrime*> buckets_;
  void storeSievingPrime(uint64_t, uint64_t, uint64_t);
  void crossOffTile(uint8_t* sieve);
  NOINLINE void crossOff(uint8_t* sieve, SievingPrime* prime, SievingPrime* end);
};

} // namespace

#endif
