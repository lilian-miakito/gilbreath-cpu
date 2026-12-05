#ifdef __aarch64__
#include <arm_neon.h>
#else
#define SIMDE_ENABLE_NATIVE_ALIASES
#include <simde/arm/neon.h>
#include <emmintrin.h>
#include <tmmintrin.h>
#endif

/* Keep the immediate splice portable across the Linux GCC and Clang builds. */
static inline uint8x16_t splice_previous(uint8x16_t prior, uint8x16_t current)
{
#ifdef __aarch64__
    return vextq_u8(prior, current, 15);
#else
    _Static_assert(sizeof(uint8x16_t) == sizeof(__m128i), "Unexpected SSE vector size.");
    __m128i a, b, result;
    memcpy(&a, &prior, sizeof(a));
    memcpy(&b, &current, sizeof(b));
#ifdef __SSSE3__
    result = _mm_alignr_epi8(b, a, 15);
#else
    result = _mm_or_si128(_mm_srli_si128(a, 15), _mm_slli_si128(b, 1));
#endif
    memcpy(&current, &result, sizeof(result));
    return current;
#endif
}


enum { NEON_VECTORS = REPLAY_BLOCK_SIZE / 16 };
_Static_assert(NEON_VECTORS > 0 && REPLAY_BLOCK_SIZE % 16 == 0,
               "Replay blocks must contain complete vectors.");

THREAD_STATE uint64_t block_primes[REPLAY_BLOCK_SIZE];
THREAD_STATE unsigned block_count;

static void remember_packed_word(uint64_t bits, unsigned count)
{
    unsigned offset = (unsigned)(1 - nres) & (RB - 1);
    unsigned word = offset / 64, shift = offset % 64;
    uint64_t mask = UINT64_MAX >> (64 - count);
    packed_resid[word] = (packed_resid[word] & ~(mask << shift)) | (bits << shift);
    if (count > 64 - shift) {
        unsigned following = (word + 1) & (RB / 64 - 1);
        unsigned spill = 64 - shift;
        packed_resid[following] = (packed_resid[following] & ~(mask >> spill)) | (bits >> spill);
    }
}

static void remember_block_primes(void)
{
    u64 prior = previous;
    for (unsigned base = 0; base < REPLAY_BLOCK_SIZE; base += 64) {
        unsigned count = REPLAY_BLOCK_SIZE - base < 64 ? REPLAY_BLOCK_SIZE - base : 64;
        uint64_t bits = 0;
        for (unsigned i = 0; i < count; i++) {
            unsigned bit = history_bit(block_primes[base + i], prior);
            prior = block_primes[base + i];
            bits = (bits << 1) | bit;
        }
        nres += count;
        remember_packed_word(bits, count);
    }
}

static int fold_neon_block(void)
{
    if (nres < (u64)depth + 2 || head_end >= 254) return 0;
    uint8_t gaps[REPLAY_BLOCK_SIZE];
    const uint64_t *primes = block_primes;
    u64 magnitude = (primes[0] - previous) / 2;
    gaps[0] = (uint8_t)magnitude;
    for (unsigned i = 1; i < REPLAY_BLOCK_SIZE; i++) {
        u64 gap = (primes[i] - primes[i - 1]) / 2;
        gaps[i] = (uint8_t)gap;
        magnitude |= gap;
    }
    if (magnitude > UINT8_MAX) return 0;
    uint8x16_t row[NEON_VECTORS];
    for (unsigned v = 0; v < NEON_VECTORS; v++) row[v] = vld1q_u8(gaps + 16 * v);
    next_head[0] = gaps[REPLAY_BLOCK_SIZE - 1];

    uint64_t parity = 0;
    unsigned parity_base = UINT32_MAX;
    int r;
    for (r = 0; r < depth; r++) {
        /* The previous block can still introduce a value >= 2. */
        if (r > head_end && r % ROW_CHECK_INTERVAL == 0) {
            uint8x16_t combined = row[0];
            for (unsigned v = 1; v < NEON_VECTORS; v++) combined = vorrq_u8(combined, row[v]);
            if (vmaxvq_u8(combined) <= 1) break;
        }
        if (r == 254) return 0;

        uint32_t left;
        if (r <= head_end) {
            left = head[r];
            if (left > UINT8_MAX) return 0;
        } else {
            unsigned h = (unsigned)r;
            if ((h & ~63u) != parity_base) {
                parity_base = h & ~63u;
                parity = parity_word(nres, parity_base);
            }
            left = (uint32_t)((parity >> (h % 64)) & 1);
        }

        uint8x16_t previous_lane = vdupq_n_u8((uint8_t)left);
        for (unsigned v = 0; v < NEON_VECTORS; v++) {
            uint8x16_t old = row[v];
            row[v] = vabdq_u8(old, splice_previous(previous_lane, old));
            previous_lane = old;
        }
        next_head[r + 1] = vgetq_lane_u8(row[NEON_VECTORS - 1], 15);
    }

    if (r == depth) {
        for (unsigned v = 0; v < NEON_VECTORS; v++) {
            uint8_t values[16];
            vst1q_u8(values, row[v]);
            for (unsigned i = 0; i < 16; i++) {
                if (values[i] < 2) continue;
                local_failures++;
                record_witness(block_primes[16 * v + i]);
            }
        }
    }
    int new_head = r;
    while (new_head >= 0 && next_head[new_head] <= 1) new_head--;
    remember_block_primes();
    prime_count += REPLAY_BLOCK_SIZE;
    previous = block_primes[REPLAY_BLOCK_SIZE - 1];
    uint32_t *old = head;
    head = next_head;
    next_head = old;
    head_end = new_head;
    return 1;
}

static void flush_prime_block(void)
{
    for (unsigned i = 0; i < block_count; i++) verify_prime(block_primes[i]);
    block_count = 0;
}

static void buffer_block_prime(u64 q)
{
    block_primes[block_count++] = q;
    if (block_count < REPLAY_BLOCK_SIZE) return;
    if (fold_neon_block()) block_count = 0;
    else flush_prime_block();
}

static void buffer_block_primes(const uint64_t *primes, size_t count)
{
    while (count) {
        size_t room = REPLAY_BLOCK_SIZE - block_count;
        size_t copied = count < room ? count : room;
        memcpy(block_primes + block_count, primes, copied * sizeof(*primes));
        block_count += (unsigned)copied;
        primes += copied;
        count -= copied;
        if (block_count == REPLAY_BLOCK_SIZE) {
            if (fold_neon_block()) block_count = 0;
            else flush_prime_block();
        }
    }
}
