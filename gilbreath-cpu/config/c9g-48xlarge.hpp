#pragma once

namespace tuning {
inline constexpr unsigned workers = 192;
inline constexpr unsigned long long windowWidth = 12'288'000'000'000ULL;

inline constexpr unsigned sieveKiB = 1024;
inline constexpr unsigned bandKiB = 1024;
inline constexpr unsigned groupSegments = 64;
inline constexpr unsigned outputTileKiB = 64;
inline constexpr unsigned smallTileKiB = 64;  // 0 uses the detected L1 data cache size.
inline constexpr unsigned smallPrimePercent = 20;
inline constexpr unsigned bucketSubtiles = 1;
inline constexpr bool hugePages = true;
}
