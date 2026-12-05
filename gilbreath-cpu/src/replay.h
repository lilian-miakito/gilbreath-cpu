#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    GILBREATH_FIRST_DEPTH = 65536,
    GILBREATH_PREFIX_LIMIT = 1000000000,
    GILBREATH_PREFIX_WORKERS = 256
};

enum { HYBRID_OK, HYBRID_NEED_HISTORY, HYBRID_NEED_EXACT };

typedef struct {
    uint64_t primes, failures, first, warm, last;
    int status;
} HybridVerdict;

enum { GILBREATH_RETRY = 3 };

int hybrid_prefix(uint64_t stop, uint64_t workers);
uint64_t hybrid_warm_span(uint64_t start);
void hybrid_begin(uint64_t start);
void hybrid_feed_offsets(uint64_t base, const uint16_t *offsets, size_t count);
HybridVerdict hybrid_end(void);

#ifdef __cplusplus
}
#endif
