#pragma once

#include "sieve.hpp"
#include <primesieve/util.hpp>
#include <array>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

namespace gb {
#ifdef __aarch64__
// Byte lookup and overlapping stores follow the NEON decoder in primesieve
// 12.18 (Kim Walisch, BSD-2-Clause, see vendor/primesieve-LICENSE).
constexpr auto makeByteOffsets()
{
    std::array<std::array<uint8_t, 8>, 256> table{};
    for (unsigned byte = 0; byte < 256; ++byte) {
        unsigned n = 0;
        for (unsigned bit = 0; bit < 8; ++bit)
            if (byte & (1u << bit)) table[byte][n++] = wheelOffsets[bit];
    }
    return table;
}
alignas(64) inline constexpr auto byteOffsets = makeByteOffsets();
#endif

template<class Consume>
void decodeOffsets(const Word *data, size_t size, uint64_t base, Consume consume)
{
    constexpr unsigned group = 256;
    static_assert(group >= 1 && group <= (UINT16_MAX - 241) / 240 + 1);
    uint16_t offsets[64 * group + 8];
    for (size_t pos = 0; pos < size; pos += group) {
        const size_t words = std::min<size_t>(group, size - pos);
        unsigned count = 0;
        for (unsigned word = 0; word < words; ++word) {
            uint64_t bits = primesieve::to_littleendian(data[pos + word]);
#ifdef __aarch64__
            auto counts = vcnt_u8(vcreate_u8(bits));
            // Each byte sum is at most 64, so no carry crosses a byte.
            uint64_t prefix = vget_lane_u64(vreinterpret_u64_u8(counts), 0)
                            * UINT64_C(0x0101010101010101);
            #pragma GCC unroll 8
            for (unsigned j = 0; j < 8; ++j) {
                unsigned before = j ? uint8_t(prefix >> (8 * (j - 1))) : 0;
                auto values = vld1_u8(byteOffsets[uint8_t(bits >> (8 * j))].data());
                auto origin = vdupq_n_u16(static_cast<uint16_t>(240 * word + 30 * j));
                vst1q_u16(offsets + count + before, vaddw_u8(origin, values));
            }
            count += prefix >> 56;
#else
            while (bits) {
                offsets[count++] = uint16_t(LocalSieve::nextPrime(bits, 240 * word));
                bits &= bits - 1;
            }
#endif
        }
        consume(base + pos * 240, offsets, count);
    }
}
} // namespace gb
