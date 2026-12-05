/* Wheel 30 with one byte per 30 integers. All ranges are half-open. */
#define WHEEL_BLOCKS (1u << 17)
#define PRESIEVE_PERIOD (7u * 11u * 13u * 17u)
#define PRESIEVE_CHUNK 512

static const uint8_t wheel_residues[8] = {1, 7, 11, 13, 17, 19, 23, 29};
static const uint8_t wheel_steps[8] = {6, 4, 2, 4, 2, 4, 6, 2};
static const uint8_t wheel_seed_primes[] = {2, 3, 5, 7, 11, 13, 17,
    19, 23, 29, 31, 37, 41, 43, 47, 53, 59};
enum { WHEEL_SEED_COUNT = sizeof(wheel_seed_primes) / sizeof(wheel_seed_primes[0]) };
static uint8_t wheel_roundup[30], wheel_phase[30];
static uint8_t wheel_mask[8][8], wheel_carry[8][8];
static uint8_t presieved[PRESIEVE_PERIOD + PRESIEVE_CHUNK];

typedef uint8_t SieveVector __attribute__((vector_size(16)));
static const unsigned presieve_periods[] = {19 * 23, 29 * 31, 37 * 41, 43 * 47,
                                             53 * 59};
static uint8_t presieve_pairs[5][53 * 59 + PRESIEVE_CHUNK];

static void init_presieve_pairs(void)
{
    for (unsigned group = 0; group < 5; group++) {
        unsigned p = wheel_seed_primes[7 + 2 * group], q = wheel_seed_primes[8 + 2 * group];
        unsigned period = presieve_periods[group];
        uint8_t *pattern = presieve_pairs[group];
        for (unsigned i = 0; i < period; i++) {
            for (unsigned k = 0; k < 8; k++) {
                unsigned n = 30 * i + wheel_residues[k];
                if (n % p == 0 || n % q == 0) pattern[i] |= (uint8_t)(1u << k);
            }
        }
        for (unsigned i = 0; i < PRESIEVE_CHUNK; i++) pattern[period + i] = pattern[i % period];
    }
}

static void wheel_presieve(uint8_t *segment, u64 block, unsigned len)
{
    for (unsigned pos = 0; pos < len; pos += PRESIEVE_CHUNK) {
        unsigned count = len - pos < PRESIEVE_CHUNK ? len - pos : PRESIEVE_CHUNK;
        const uint8_t *source[5];
        const uint8_t *base = presieved + (block + pos) % PRESIEVE_PERIOD;
        for (unsigned group = 0; group < 5; group++) {
            source[group] = presieve_pairs[group] + (block + pos) % presieve_periods[group];
        }
        for (unsigned j = 0; j < count; j += sizeof(SieveVector)) {
            unsigned n = count - j < sizeof(SieveVector) ? count - j : sizeof(SieveVector);
            SieveVector result;
            memcpy(&result, base + j, sizeof(result));
            for (unsigned group = 0; group < 5; group++) {
                SieveVector mask;
                memcpy(&mask, source[group] + j, sizeof(mask));
                result |= mask;
            }
            memcpy(segment + pos + j, &result, n);
        }
    }
}

static void init_wheel(void)
{
    init_presieve_pairs();
    for (unsigned phase = 0; phase < 8; phase++) {
        wheel_phase[wheel_residues[phase]] = (uint8_t)phase;
    }
    for (unsigned r = 0; r < 30; r++) {
        unsigned d = 0;
        while ((r + d) % 2 == 0 || (r + d) % 3 == 0 || (r + d) % 5 == 0) d++;
        wheel_roundup[r] = (uint8_t)d;
    }
    for (unsigned p = 0; p < 8; p++) {
        for (unsigned m = 0; m < 8; m++) {
            unsigned r = wheel_residues[p] * wheel_residues[m] % 30;
            wheel_mask[p][m] = (uint8_t)(1u << wheel_phase[r]);
            wheel_carry[p][m] = (uint8_t)((r + wheel_residues[p] * wheel_steps[m]) / 30);
        }
    }
    for (unsigned b = 0; b < PRESIEVE_PERIOD; b++) {
        unsigned bits = 0;
        for (unsigned k = 0; k < 8; k++) {
            unsigned n = 30 * b + wheel_residues[k];
            if (n % 7 && n % 11 && n % 13 && n % 17) continue;
            bits |= 1u << k;
        }
        presieved[b] = (uint8_t)bits;
    }
    memcpy(presieved + PRESIEVE_PERIOD, presieved, PRESIEVE_CHUNK);
}

/* Each entry holds the block index and the multiplier phase on the wheel. */
static u64 wheel_first(u64 base, u64 hi, uint32_t p, u64 length)
{
    u64 factor = base / p + (base % p != 0);
    if (factor < p) factor = p;
    factor += wheel_roundup[factor % 30];
    u64 multiple;
    if (__builtin_mul_overflow(factor, (u64)p, &multiple) || multiple >= hi) return 8 * length;
    return 8 * ((multiple - base) / 30) + wheel_phase[factor % 30];
}

static inline void wheel_emit(const uint8_t *segment, unsigned len, u64 first,
                              u64 lo, u64 hi, PrimeCallback on_prime)
{
    for (unsigned j = 0; j < len; j += 8) {
        uint64_t composite = 0;
        unsigned n = len - j < 8 ? len - j : 8;
        memcpy(&composite, segment + j, n);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        composite = __builtin_bswap64(composite);
#endif
        uint64_t candidates = ~composite;
        if (n < 8) candidates &= (UINT64_C(1) << (8 * n)) - 1;
        u64 base = first + 30 * (u64)j;
        if (base >= lo && base > wheel_seed_primes[WHEEL_SEED_COUNT - 1] && hi - base >= 240) {
            while (candidates != 0) {
                unsigned bit = (unsigned)__builtin_ctzll(candidates);
                on_prime(base + 30 * (bit / 8) + wheel_residues[bit % 8]);
                candidates &= candidates - 1;
            }
        } else {
            while (candidates != 0) {
                unsigned bit = (unsigned)__builtin_ctzll(candidates);
                unsigned offset = 30 * (bit / 8) + wheel_residues[bit % 8];
                if (offset < hi - base) {
                    u64 q = base + offset;
                    if (q > wheel_seed_primes[WHEEL_SEED_COUNT - 1] && q >= lo) on_prime(q);
                }
                candidates &= candidates - 1;
            }
        }
    }
}

static void sieve_range(u64 lo, u64 hi, PrimeCallback on_prime)
{
    if (hi <= lo) return;
    for (size_t i = 0; i < WHEEL_SEED_COUNT; i++) {
        u64 q = wheel_seed_primes[i];
        if (q >= lo && q < hi) on_prime(q);
    }
    if (hi <= wheel_seed_primes[WHEEL_SEED_COUNT - 1] + 1ULL) return;

    u64 block = lo / 30;
    u64 base = block * 30;
    u64 length = (hi - 1) / 30 - block + 1;
    u64 bound = floor_sqrt(hi - 1);
    size_t begin = 0;
    while (begin < base_count && base_primes[begin] <= wheel_seed_primes[WHEEL_SEED_COUNT - 1]) begin++;
    size_t end = begin;
    while (end < base_count && base_primes[end] <= bound) end++;
    const size_t count = end - begin;
    u64 *next = require_memory(malloc((count + 1) * sizeof(*next)));
    uint32_t *encoded_primes = require_memory(malloc((count + 1) * sizeof(*encoded_primes)));
    for (size_t t = 0; t < count; t++) {
        uint32_t p = base_primes[begin + t];
        next[t] = wheel_first(base, hi, p, length);
        encoded_primes[t] = 8 * (p / 30) + wheel_phase[p % 30];
    }

    static uint8_t *segment;
    if (segment == NULL) segment = require_memory(malloc(WHEEL_BLOCKS));
    for (u64 start = 0; start < length; start += WHEEL_BLOCKS) {
        unsigned len = (unsigned)(length - start < WHEEL_BLOCKS ? length - start : WHEEL_BLOCKS);
        wheel_presieve(segment, block + start, len);
        for (size_t t = 0; t < count; t++) {
            u64 j = (next[t] >> 3) - start;
            if (j >= len) continue;
            unsigned p = encoded_primes[t];
            const uint8_t *masks = wheel_mask[p & 7];
            const uint8_t *carry = wheel_carry[p & 7];
            unsigned q = p >> 3;
            unsigned phase = (unsigned)(next[t] & 7);
            while (j < len) {
                segment[j] |= masks[phase];
                j += q * wheel_steps[phase] + carry[phase];
                phase = (phase + 1) & 7;
            }
            next[t] = 8 * (start + j) + phase;
        }
        wheel_emit(segment, len, (block + start) * 30, lo, hi, on_prime);
    }
    free(encoded_primes);
    free(next);
}

static uint32_t *building_primes;
static size_t building_count, building_capacity;

static void collect_base(u64 p)
{
    if (p == 2) return;
    if (building_count == building_capacity) {
        building_capacity *= 2;
        building_primes = require_memory(realloc(building_primes,
                                                building_capacity * sizeof(*building_primes)));
    }
    building_primes[building_count++] = (uint32_t)p;
}

static void make_base_primes(u64 bound)
{
    init_wheel();
    u64 seed = floor_sqrt(bound);
    uint8_t *composite = require_memory(calloc(seed + 1, 1));
    base_primes = require_memory(malloc((seed + 1) * sizeof(*base_primes)));
    for (u64 p = 3; p <= seed; p += 2) {
        if (composite[p]) continue;
        base_primes[base_count++] = (uint32_t)p;
        for (u64 j = p * p; j <= seed; j += 2 * p) composite[j] = 1;
    }
    free(composite);
    building_count = 0;
    building_capacity = bound < 256 ? (size_t)bound + 1
                                     : (size_t)(1.15 * (double)bound / log((double)bound)) + 32;
    building_primes = require_memory(malloc(building_capacity * sizeof(*building_primes)));
    sieve_range(0, bound + 1, collect_base);
    free(base_primes);
    base_primes = building_primes;
    base_count = building_count;
}
