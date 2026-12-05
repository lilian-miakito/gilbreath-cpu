/* Experiment-only observations. The baseline executable is built separately. */
THREAD_STATE u64 audit_start, audit_first, audit_endpoint;
THREAD_STATE int audit_order;
THREAD_STATE uint32_t audit_value;

static inline void audit_reset(u64 start)
{
    audit_start = start;
    audit_first = audit_endpoint = 0;
    audit_order = -1;
    audit_value = 0;
}

#if AUDIT_LEVEL >= 2
static inline void observe(u64 q, int order, uint32_t value)
{
    if (order > audit_order && q >= audit_start && value >= 2) {
        audit_order = order;
        audit_endpoint = q;
        audit_value = value;
    }
}

static inline void observe_column(u64 q, int order, const uint32_t *values)
{
#if AUDIT_LEVEL == 2
    if (order < SEED_DEPTH) return;
#endif
    if (order > audit_order) observe(q, order, values[order]);
}
#endif
