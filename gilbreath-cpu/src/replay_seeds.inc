/* Track one row of exceptions and carry the exact edge across blocks. */
static int fold_sampled_gaps(const uint8_t *gaps, unsigned order, uint16_t *seeds)
{
    enum { W = REPLAY_BLOCK_SIZE };
    uint8x16_t row[NEON_VECTORS];
    for (unsigned j = 0; j < NEON_VECTORS; j++) row[j] = vld1q_u8(gaps + 16 * j);
    next_head[0] = gaps[W - 1];
    uint64_t parity = 0;
    unsigned cached = UINT32_MAX, r = 0;
    for (; r < order; r++) {
        if ((int)r > head_end && r % ROW_CHECK_INTERVAL == 0) {
            uint8x16_t all = row[0];
            for (unsigned j = 1; j < NEON_VECTORS; j++) all = vorrq_u8(all, row[j]);
            if (vmaxvq_u8(all) <= 1) break;
        }
        unsigned left;
        if ((int)r <= head_end) {
            left = head[r];
            if (left > UINT8_MAX) return -1;
        } else {
            unsigned h = r;
            if ((h & ~63u) != cached) {
                cached = h & ~63u;
                parity = parity_word(nres, cached);
            }
            left = (parity >> (h % 64)) & 1;
        }
        uint8x16_t prev = vdupq_n_u8((uint8_t)left);
        for (unsigned j = 0; j < NEON_VECTORS; j++) {
            uint8x16_t old = row[j];
            row[j] = vabdq_u8(old, splice_previous(prev, old));
            prev = old;
        }
        next_head[r + 1] = vgetq_lane_u8(row[NEON_VECTORS - 1], 15);
    }
    if (r == order && seeds != NULL) {
        uint8_t raised[W];
        for (unsigned j = 0; j < NEON_VECTORS; j++) {
            vst1q_u8(raised + 16 * j, row[j]);
        }
        for (unsigned j = 0; j < W; j++) seeds[j] = raised[j] >= 2 ? raised[j] : 0;
    }
    return (int)r;
}

static void commit_sampled_edge(int end)
{
    while (end >= 0 && next_head[end] <= 1) end--;
    uint32_t *old = head;
    head = next_head;
    next_head = old;
    head_end = end;
}

static inline uint64_t reverse64(uint64_t bits)
{
#ifdef __clang__
    return __builtin_bitreverse64(bits);
#elif defined(__aarch64__)
    __asm__("rbit %0, %1" : "=r"(bits) : "r"(bits));
    return bits;
#else
    bits = ((bits >> 1) & UINT64_C(0x5555555555555555)) |
           ((bits & UINT64_C(0x5555555555555555)) << 1);
    bits = ((bits >> 2) & UINT64_C(0x3333333333333333)) |
           ((bits & UINT64_C(0x3333333333333333)) << 2);
    bits = ((bits >> 4) & UINT64_C(0x0f0f0f0f0f0f0f0f)) |
           ((bits & UINT64_C(0x0f0f0f0f0f0f0f0f)) << 4);
    return __builtin_bswap64(bits);
#endif
}

static unsigned gap_parities(uint8x16_t v)
{
    static const uint8_t weights[] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    uint8x16_t bits = vandq_u8(vtstq_u8(v, vdupq_n_u8(1)), vld1q_u8(weights));
    return vaddv_u8(vget_low_u8(bits)) | (unsigned)vaddv_u8(vget_high_u8(bits)) << 8;
}

static void remember_gap_block(const uint8_t *gaps)
{
    for (unsigned j = 0; j < REPLAY_BLOCK_SIZE; j += 64) {
        const unsigned count = REPLAY_BLOCK_SIZE - j < 64 ? REPLAY_BLOCK_SIZE - j : 64;
        uint64_t bits = 0;
        for (unsigned k = 0; k < count; k += 16)
            bits |= (uint64_t)gap_parities(vld1q_u8(gaps + j + k)) << k;
        nres += count;
        remember_packed_word(reverse64(bits) >> (64 - count), count);
    }
}

static int fold_sampled_block(const uint8_t *gaps, uint64_t last, unsigned order, uint16_t *seeds)
{
    int r = fold_sampled_gaps(gaps, order, seeds);
    if (r < 0) return 0;
    remember_gap_block(gaps);
    previous = last;
    commit_sampled_edge(r);
    return (unsigned)r == order ? 2 : 1;
}
