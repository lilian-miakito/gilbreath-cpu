#pragma once
#include "cpu_profile.hpp"

namespace tuning {
constexpr bool powerOfTwo(unsigned value) { return value && !(value & (value - 1)); }

static_assert(workers >= 1 && workers <= 256);
static_assert(windowWidth / workers >= 1024 && windowWidth <= 64'000'000'000'000ULL);
static_assert(powerOfTwo(sieveKiB) && sieveKiB >= 16 && sieveKiB <= 8192);
static_assert(powerOfTwo(bandKiB) && bandKiB <= (1u << 20));
static_assert(powerOfTwo(groupSegments) && groupSegments <= 128);
static_assert(powerOfTwo(outputTileKiB) && outputTileKiB <= 64, "Strike offsets must fit in 16 bits.");
static_assert(smallTileKiB == 0 ||
              (powerOfTwo(smallTileKiB) && smallTileKiB >= 16 && smallTileKiB <= 8192));
static_assert(smallPrimePercent >= 1 && smallPrimePercent <= 100);
static_assert(powerOfTwo(bucketSubtiles) && bucketSubtiles <= 16);
}
