#include "replay.h"
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef unsigned long long u64;

#define RB (1u << 17)
enum { REPLAY_BLOCK_SIZE = 256, ROW_CHECK_INTERVAL = 4, SEED_DEPTH = 256 };

#define THREAD_STATE static _Thread_local

/* Store the parity of each half-gap in the history ring. */
static inline unsigned history_bit(u64 q, u64 prior)
{
    return (unsigned)((q ^ prior) >> 1) & 1;
}

THREAD_STATE u64 nres;

/* Reverse order places bits at increasing distances next to each other in the ring. */
THREAD_STATE uint64_t packed_resid[RB / 64];

static inline uint64_t residue_word(u64 count, unsigned distance)
{
    unsigned offset = (unsigned)(1 - count + distance) & (RB - 1);
    unsigned word = offset / 64;
    unsigned shift = offset % 64;
    uint64_t low = packed_resid[word] >> shift;
    if (shift == 0) return low;
    return low | (packed_resid[(word + 1) & (RB / 64 - 1)] << (64 - shift));
}

static inline uint64_t pascal_word(uint64_t bits)
{
    bits ^= (bits << 1) & UINT64_C(0xaaaaaaaaaaaaaaaa);
    bits ^= (bits << 2) & UINT64_C(0xcccccccccccccccc);
    bits ^= (bits << 4) & UINT64_C(0xf0f0f0f0f0f0f0f0);
    bits ^= (bits << 8) & UINT64_C(0xff00ff00ff00ff00);
    bits ^= (bits << 16) & UINT64_C(0xffff0000ffff0000);
    return bits ^ ((bits << 32) & UINT64_C(0xffffffff00000000));
}

/* Bit j gives the Pascal transform of the history at order base+j. */
static inline uint64_t parity_word(u64 count, unsigned base)
{
    uint64_t bits = 0;
    for (unsigned d = base;; d = (d - 1) & base) {
        bits ^= residue_word(count, d);
        if (d == 0) return pascal_word(bits);
    }
}

static inline void remember_prime(u64 q, u64 prior)
{
    unsigned offset = (unsigned)(-nres) & (RB - 1);
    uint64_t bit = UINT64_C(1) << (offset % 64);
    uint64_t *word = &packed_resid[offset / 64];
    *word = (*word & ~bit) | ((uint64_t)history_bit(q, prior) << (offset % 64));
    nres++;
}

static inline uint32_t parity_cell(int depth)
{
    unsigned h = (unsigned)depth;
    uint32_t value = 0;
    for (unsigned d = h;; d = (d - 1) & h) {
        unsigned offset = (unsigned)(1 - nres + d) & (RB - 1);
        value ^= (unsigned)(packed_resid[offset / 64] >> (offset % 64)) & 1;
        if (d == 0) return value;
    }
}

static void *require_memory(void *ptr)
{
    if (ptr == NULL) {
        fprintf(stderr, "Memory allocation failed.\n");
        exit(1);
    }
    return ptr;
}

static u64 floor_sqrt(u64 value)
{
    u64 root = (u64)sqrt((double)value);
    if (root && root > value / root) root--;
    if (root + 1 <= value / (root + 1)) root++;
    return root;
}

static uint32_t *base_primes;
static size_t base_count;
typedef void (*PrimeCallback)(u64);

#include "wheel_sieve.inc"

static int depth = GILBREATH_FIRST_DEPTH;
_Static_assert(GILBREATH_FIRST_DEPTH + 2 <= RB, "History ring is too short.");
THREAD_STATE int in_window, scan_status;
THREAD_STATE uint32_t *head, *next_head;
THREAD_STATE int head_end = -1;
THREAD_STATE u64 previous, prime_count;
THREAD_STATE u64 local_failures, prefix_failures, first_bad, last_bad;
THREAD_STATE u64 left_edge = 1;
static void record_witness(u64 q)
{
    if (!first_bad) first_bad = q;
    last_bad = q;
}

static inline uint32_t difference(uint32_t a, uint32_t b)
{
    return a >= b ? a - b : b - a;
}

static void step_debt(uint32_t gap, int last)
{
    uint32_t value = gap;
    int end = gap >= 2 ? 0 : -1;
    next_head[0] = gap;

    int exact = head_end + 1;
    if (exact > last) exact = last;
    for (int r = 0; r < exact; r++) {
        value = difference(value, head[r]);
        next_head[r + 1] = value;
        if (value >= 2) end = r + 1;
    }

    int r = exact;
    while (r < last && value >= 2) {
        unsigned h = (unsigned)r;
        if (value >= 4 || __builtin_popcount(h) >= 4) {
            uint64_t bits = parity_word(nres, h & ~63u) >> (h & 63u);
            int stop = r + 64 - (int)(h & 63u);
            if (stop > last) stop = last;
            do {
                value -= (uint32_t)(bits & 1);
                bits >>= 1;
                next_head[++r] = value;
            } while (r < stop && value >= 2);
            end = value >= 2 ? r : r - 1;
            continue;
        }
        value -= parity_cell(r);
        r++;
        next_head[r] = value;
        if (value >= 2) end = r;
    }

    uint32_t *old = head;
    head = next_head;
    next_head = old;
    head_end = end;
}

static void verify_prime(u64 q)
{
    if (in_window) prime_count++;
    if (q == 2) return;
    if (previous == 0) {
        previous = q;
        remember_prime(q, previous);
        return;
    }

    u64 half_gap = (q - previous) / 2;
    if (half_gap > UINT32_MAX) {
        scan_status = HYBRID_NEED_EXACT;
        return;
    }
    uint32_t gap = (uint32_t)half_gap;
    int last = nres - 1 < (u64)depth ? (int)(nres - 1) : depth;
    step_debt(gap, last);
    remember_prime(q, previous);
    previous = q;

    int end = head_end;
    /* When history begins at 3, the last half-gap cell gives the right parent of the left edge. */
    if (last < depth) {
        uint32_t value = end == last ? head[last] : parity_cell(last);
        u64 right = 2ULL * value;
        left_edge = left_edge >= right ? left_edge - right : right - left_edge;
    }
    if (!in_window) return;

    unsigned failed;
    if (last == depth) {
        failed = end == depth;
        local_failures += failed;
    } else {
        failed = left_edge != 1;
        prefix_failures += failed;
    }
    if (failed) record_witness(q);

}

#include "neon_blocks.inc"

uint64_t hybrid_warm_span(uint64_t start)
{
    u64 span = (u64)((depth + 50) * log((double)start + 10.0) * 1.3) + 1000;
    return span < start - 3 ? span : start - 3;
}

static void warm_up(u64 start)
{
    if (start <= 3) return;
    u64 span = hybrid_warm_span(start);
    u64 max_span = start - 3;
    for (;;) {
        nres = previous = 0;
        head_end = -1;
        left_edge = 1;
        sieve_range(start - span, start, verify_prime);
        if (nres >= (u64)depth + 2 || span == max_span) return;
        span = span <= max_span / 2 ? 2 * span : max_span;
    }
}

typedef struct {
    u64 primes, failures, initial;
} SliceResult;

_Static_assert(sizeof(SliceResult) <= 512, "Worker results must fit in an atomic pipe write.");

static void allocate_edges(void)
{
    size_t bytes = ((size_t)depth + 1) * sizeof(*head);
    head = require_memory(malloc(bytes));
    next_head = require_memory(malloc(bytes));
}

static void free_edges(void)
{
    free(head);
    free(next_head);
}

static SliceResult verify_prefix_slice(u64 start, u64 stop)
{
    prime_count = local_failures = prefix_failures = first_bad = last_bad = 0;
    nres = previous = block_count = 0;
    head_end = -1;
    left_edge = 1;
    in_window = 0;
    allocate_edges();
    warm_up(start);
    in_window = 1;
    sieve_range(start, stop, buffer_block_prime);
    flush_prime_block();
    free_edges();
    return (SliceResult){prime_count, local_failures, prefix_failures};
}

static void add_slice(SliceResult *total, SliceResult slice)
{
    total->primes += slice.primes;
    total->failures += slice.failures;
    total->initial += slice.initial;
}

static int run_workers(SliceResult *total, u64 stop, u64 tile, unsigned workers)
{
    pid_t *ids = require_memory(calloc(workers, sizeof(*ids)));
    int channel[2];
    if (pipe(channel) != 0) {
        perror("pipe");
        free(ids);
        return 0;
    }
    unsigned spawned = 0;
    for (; spawned < workers; spawned++) {
        pid_t id = fork();
        if (id < 0) {
            perror("fork");
            break;
        }
        if (id == 0) {
            close(channel[0]);
            u64 start = 2 + spawned * tile;
            SliceResult slice = verify_prefix_slice(start, tile < stop - start ? start + tile : stop);
            ssize_t written;
            do {
                written = write(channel[1], &slice, sizeof(slice));
            } while (written < 0 && errno == EINTR);
            if (written != sizeof(slice)) _exit(1);
            _exit(0);
        }
        ids[spawned] = id;
    }
    close(channel[1]);

    u64 received = 0;
    int ok = spawned == workers;
    for (;;) {
        SliceResult slice;
        size_t have = 0;
        do {
            ssize_t n = read(channel[0], (char *)&slice + have, sizeof(slice) - have);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                if (n < 0 || have != 0) ok = 0;
                break;
            }
            have += (size_t)n;
        } while (have < sizeof(slice));
        if (have != sizeof(slice)) break;
        received++;
        add_slice(total, slice);
    }
    close(channel[0]);
    for (unsigned i = 0; i < spawned; i++) {
        int status;
        pid_t waited;
        do {
            waited = waitpid(ids[i], &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) ok = 0;
    }
    free(ids);
    return ok && received == workers;
}

int hybrid_prefix(uint64_t stop, uint64_t workers)
{
    if (stop < 3 || stop > GILBREATH_PREFIX_LIMIT || workers < 1 || workers > GILBREATH_PREFIX_WORKERS) {
        fputs("Prefix requires 3 <= STOP <= 1000000000 and 1 <= WORKERS <= 256.\n", stderr);
        return 1;
    }
    u64 width = stop - 2, tile = 1 + (width - 1) / workers;
    workers = 1 + (width - 1) / tile;
    make_base_primes(floor_sqrt(stop - 1));
    SliceResult total = {0};
    int ok = 1;
    if (workers == 1) total = verify_prefix_slice(2, stop);
    else ok = run_workers(&total, stop, tile, (unsigned)workers);
    free(base_primes);
    base_primes = NULL;
    base_count = 0;
    if (!ok) {
        fputs("A prefix worker failed.\n", stderr);
        return 1;
    }
    if (total.failures || total.initial) return GILBREATH_RETRY;
    printf("prefix [2,%llu) primes=%llu failures=0 initial_failures=0 depth=%d\n",
           (u64)stop, total.primes, depth);
    return 0;
}

#include "replay_seeds.inc"


typedef struct {
    unsigned r, value;
} Active;

typedef struct {
    unsigned base;
    uint64_t word;
} Parity;

enum { SPARSE_LIMIT = 2048 };

static unsigned seed_depth = GILBREATH_FIRST_DEPTH < SEED_DEPTH ? GILBREATH_FIRST_DEPTH : SEED_DEPTH;
static _Thread_local Active *front, *next, *saved;
static _Thread_local size_t length;
static _Thread_local u64 from, warm;
static _Thread_local int replay, started;

static unsigned parity_bit_at(u64 count, unsigned r, Parity *cache)
{
    unsigned h = r, base = h & ~63u;
    if (base != cache->base) {
        cache->base = base;
        cache->word = parity_word(count, base);
    }
    return (cache->word >> (h % 64)) & 1;
}

static int propagate_frontier(u64 count, unsigned value, uint8_t *bad)
{
    unsigned r = seed_depth;
    size_t left = 0, out = 0;
    Parity a = {UINT32_MAX, 0}, b = {UINT32_MAX, 0};
    *bad = 0;
    while (value || left < length) {
        if (!value) r = front[left].r;
        if (value) next[out++] = (Active){r, value};
        if (r == (unsigned)depth) {
            *bad = value != 0;
            break;
        }
        if (count < r + 3) break;
        if (r >= SPARSE_LIMIT) return 0;
        unsigned u = left < length && front[left].r == r
                   ? front[left++].value : parity_bit_at(count - 1, r, &a);
        unsigned v = value ? value : parity_bit_at(count, r, &b);
        value = difference(u, v);
        if (value < 2) value = 0;
        r++;
    }
    Active *swap = front;
    front = next;
    next = swap;
    length = out;
    return 1;
}

static void feed_exact_prime(u64 q)
{
    if (q >= from && !started) {
        warm = nres;
        started = 1;
        scan_status = nres < (u64)depth + 2 ? HYBRID_NEED_HISTORY : HYBRID_OK;
    }
    in_window = started && !scan_status;
    if (!scan_status) verify_prime(q);
    in_window = 0;
}

/* Recover the exact edge from the short row, saved exceptions and parity history. */
static void restore_exact_edge(u64 count, u64 prior, uint32_t *edge, int end,
                    const Active *old_front, size_t deep)
{
    nres = count;
    previous = prior;
    if (head != edge) {
        next_head = head;
        head = edge;
    }
    head_end = deep ? (int)old_front[deep - 1].r : end;
    Parity cache = {UINT32_MAX, 0};
    for (int r = end + 1; r <= head_end; r++) head[r] = parity_bit_at(count, (unsigned)r, &cache);
    for (size_t j = 0; j < deep; j++) head[old_front[j].r] = old_front[j].value;
    replay = 1;
}

static void record_prime_verdict(u64 q, u64 count, unsigned bad)
{
    if (q < from) return;
    if (!started) {
        warm = count - 1;
        started = 1;
        scan_status = warm < (u64)depth + 2 ? HYBRID_NEED_HISTORY : HYBRID_OK;
    }
    if (scan_status) return;
    prime_count++;
    if (bad) {
        local_failures++;
        record_witness(q);
    }
}

static void feed_prime(u64 q)
{
    if (replay) {
        feed_exact_prime(q);
        return;
    }
    if (!previous) {
        record_prime_verdict(q, 1, 0);
        previous = q;
        remember_prime(q, previous);
        return;
    }
    u64 gap = (q - previous) / 2;
    if (gap > UINT32_MAX) {
        scan_status = HYBRID_NEED_EXACT;
        return;
    }
    int shallow = nres - 1 < seed_depth ? (int)(nres - 1) : (int)seed_depth;
    u64 before = nres, prior = previous;
    uint32_t *edge = head;
    int end = head_end;
    size_t deep = length;
    step_debt((uint32_t)gap, shallow);
    unsigned value = head_end == (int)seed_depth ? head[seed_depth] : 0;
    remember_prime(q, previous);
    previous = q;
    uint8_t bad = 0;
    if ((value || length) && !propagate_frontier(nres, value, &bad)) {
        /* A failed single propagation has only written to next. */
        restore_exact_edge(before, prior, edge, end, front, deep);
        feed_exact_prime(q);
        return;
    }
    record_prime_verdict(q, nres, bad);
}


static void feed_prime_block(const uint64_t *points)
{
    enum { W = REPLAY_BLOCK_SIZE };
    if (!replay && nres >= (u64)seed_depth + 1) {
        uint8_t gaps[W];
        uint16_t seeds[W];
        u64 before = nres, prior = previous, last = points[W - 1];
        u64 last_point = prior, max_gap = 0;
        for (unsigned i = 0; i < W; i++) {
            u64 gap = (points[i] - last_point) / 2;
            max_gap |= gap;
            gaps[i] = (uint8_t)gap;
            last_point = points[i];
        }
        const int fits = max_gap <= UINT8_MAX;
        uint32_t *edge = head;
        int end = head_end;
        int folded = fits ? fold_sampled_block(gaps, last, seed_depth, seeds) : 0;
        if (folded) {
            size_t deep = length;
            if (folded == 1 && !deep && started) {
                if (!scan_status) prime_count += W;
                return;
            }
            if (deep) memcpy(saved, front, deep * sizeof(*saved));
            uint8_t flags[W] = {0};
            unsigned i = 0;
            for (; i < W; i++) {
                unsigned value = folded == 2 ? seeds[i] : 0;
                if ((value || length) && !propagate_frontier(before + i + 1, value, &flags[i])) break;
            }
            if (i == W) {
                if (started && !scan_status) {
                    prime_count += W;
                    for (i = 0; i < W; i++) {
                        local_failures += flags[i];
                        if (flags[i]) record_witness(points[i]);
                    }
                } else if (!started && points[W - 1] >= from) {
                    for (i = 0; i < W; i++) record_prime_verdict(points[i], before + i + 1, flags[i]);
                }
                return;
            }
            restore_exact_edge(before, prior, edge, end, saved, deep);
        }
    }
    for (unsigned i = 0; i < W && !scan_status; i++) feed_prime(points[i]);
}

void hybrid_begin(uint64_t start)
{
    from = start;
    warm = 0;
    previous = nres = prime_count = local_failures = prefix_failures = first_bad = last_bad = 0;
    replay = started = scan_status = in_window = block_count = length = 0;
    head_end = -1;
    left_edge = 1;
    allocate_edges();
    /* The frontier emits at most once per level, including its last level
       before returning to exact replay. A seed above the limit still fits. */
    unsigned last = (unsigned)depth < SPARSE_LIMIT ? (unsigned)depth : SPARSE_LIMIT;
    size_t capacity = last > seed_depth ? last - seed_depth + 1 : 1;
    front = require_memory(malloc(capacity * sizeof(*front)));
    next = require_memory(malloc(capacity * sizeof(*next)));
    saved = require_memory(malloc(capacity * sizeof(*saved)));
}

static void hybrid_feed(const uint64_t *primes, size_t count)
{
    if (replay && started && !scan_status) {
        in_window = 1;
        buffer_block_primes(primes, count);
        in_window = 0;
        return;
    }
    while (count && !scan_status) {
        if (!block_count && count >= REPLAY_BLOCK_SIZE) {
            feed_prime_block(primes);
            primes += REPLAY_BLOCK_SIZE;
            count -= REPLAY_BLOCK_SIZE;
            continue;
        }
        size_t room = REPLAY_BLOCK_SIZE - block_count;
        size_t copied = count < room ? count : room;
        memcpy(block_primes + block_count, primes, copied * sizeof(*primes));
        block_count += (unsigned)copied;
        count -= copied;
        primes += copied;
        if (block_count == REPLAY_BLOCK_SIZE) {
            feed_prime_block(block_primes);
            block_count = 0;
        }
    }
}

/* A block can stay in 16 bits while computing its internal differences.
   The first gap spans two origins and always uses full-width arithmetic. */
void hybrid_feed_offsets(uint64_t base, const uint16_t *offsets, size_t count)
{
    enum { W = REPLAY_BLOCK_SIZE };
    while (count && !scan_status) {
        size_t room = W - block_count;
        size_t n = count < room ? count : room;
        if (n == W && started && !replay && !length && nres >= seed_depth + 1) {
            uint8_t gaps[W];
            uint64_t first = (base + offsets[0] - previous) / 2;
            unsigned magnitude = 0;
            gaps[0] = (uint8_t)first;
            for (unsigned j = 1; j < W; ++j) {
                unsigned gap = (offsets[j] - offsets[j - 1]) / 2;
                gaps[j] = (uint8_t)gap;
                magnitude |= gap;
            }
            if (first <= UINT8_MAX && magnitude <= UINT8_MAX) {
                int r = fold_sampled_gaps(gaps, seed_depth, NULL);
                if (r >= 0 && (unsigned)r < seed_depth) {
                    remember_gap_block(gaps);
                    previous = base + offsets[W - 1];
                    commit_sampled_edge(r);
                    prime_count += W;
                    offsets += W;
                    count -= W;
                    continue;
                }
            }
        }
        uint64_t points[W];
        for (size_t j = 0; j < n; ++j) points[j] = base + offsets[j];
        hybrid_feed(points, n);
        offsets += n;
        count -= n;
    }
}

HybridVerdict hybrid_end(void)
{
    for (unsigned i = 0; i < block_count && !scan_status; i++) feed_prime(block_primes[i]);
    block_count = 0;
    free_edges();
    free(front);
    free(next);
    free(saved);
    return (HybridVerdict){prime_count, local_failures, first_bad, warm, last_bad, scan_status};
}
