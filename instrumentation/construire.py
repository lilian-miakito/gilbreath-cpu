#!/usr/bin/env python3
"""Build telemetry variants from an untouched copy of the accepted native verifier."""
import argparse
from pathlib import Path
import shutil
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("out", type=Path)
root = parser.parse_args().out.resolve()
cpu = Path.cwd() / "gilbreath-cpu"
library = root / "lib"
upstream = library / "primesieve-12.18"
for level, name in [(1,"journal"), (2,"frontiere"), (3,"exact")]:
    src = root/"sources"/name
    shutil.copytree(cpu/"src",src,dirs_exist_ok=True)

    def edit(file, old, new):
        p = src/file
        text = p.read_text()
        if text.count(old) != 1:
            raise ValueError(f"{file}: expected one occurrence of {old}")
        p.write_text(text.replace(old,new))

    shutil.copy2(Path(__file__).with_name("suivi.inc"),src)
    edit("replay.h","HybridVerdict hybrid_end(void);","""HybridVerdict hybrid_end(void);
typedef struct {
    uint64_t first, last, endpoint;
    int order;
    uint32_t value;
} AuditMetrics;
AuditMetrics audit_metrics(void);
int audit_prefix(uint64_t stop);""")
    edit("replay.c", "THREAD_STATE u64 left_edge = 1;", '''THREAD_STATE u64 left_edge = 1;
#include "suivi.inc"''')
    edit("replay.c", "    int end = head_end;\n    /* When history", """    int end = head_end;
#if AUDIT_LEVEL >= 2
    observe_column(q, end, head);
#endif
    /* When history""")
    edit("replay.c","    from = start;\n    warm = 0;", """    from = start;
    audit_reset(start);
    warm = 0;""")
    edit("replay.c","        warm = nres;\n        started = 1;", """        warm = nres;
        audit_first = q;
        started = 1;""")
    edit("replay.c","        warm = count - 1;\n        started = 1;", """        warm = count - 1;
        audit_first = q;
        started = 1;""")
    edit("replay.c","static void feed_exact_prime(u64 q)", """#if AUDIT_LEVEL >= 2
static inline void observe_front(u64 q, int shallow)
{
    if (length) {
        Active last = front[length - 1];
        if ((int)last.r > audit_order) observe(q, (int)last.r, last.value);
    }
#if AUDIT_LEVEL >= 3
    else if (shallow > audit_order) observe_column(q, shallow, head);
#endif
}
#endif

static void feed_exact_prime(u64 q)""")
    edit("replay.c","    record_prime_verdict(q, nres, bad);\n}","""#if AUDIT_LEVEL >= 2
    observe_front(q, head_end);
#endif
    record_prime_verdict(q, nres, bad);
}""")
    edit("replay.c","        int folded = fits ? fold_sampled_block(gaps, last, seed_depth, seeds) : 0;", """        int folded = 0;
        if (fits) {
#if AUDIT_LEVEL >= 3
            if (audit_order < (int)seed_depth - 1 && last >= audit_start) {
                int r = fold_observed_gaps(gaps, seed_depth, seeds, points, 0, NULL);
                if (r >= 0) {
                    remember_gap_block(gaps);
                    previous = last;
                    commit_sampled_edge(r);
                    folded = (unsigned)r == seed_depth ? 2 : 1;
                }
            } else
#endif
                folded = fold_sampled_block(gaps, last, seed_depth, seeds);
        }""")
    edit("replay.c","                if ((value || length) && !propagate_frontier(before + i + 1, value, &flags[i])) break;", """                if (value || length) {
                    if (!propagate_frontier(before + i + 1, value, &flags[i])) break;
#if AUDIT_LEVEL >= 2
                    if (length && (int)front[length - 1].r > audit_order)
                        observe(points[i], (int)front[length - 1].r, front[length - 1].value);
#endif
                }""")
    edit("replay.c","        buffer_block_primes(primes, count);", """#if AUDIT_LEVEL >= 2
        for (size_t i = 0; i < count; ++i) feed_exact_prime(primes[i]);
#else
        buffer_block_primes(primes, count);
#endif""")
    edit("replay.c","                int r = fold_sampled_gaps(gaps, seed_depth, NULL);", """#if AUDIT_LEVEL >= 3
                int r = audit_order < (int)seed_depth - 1
                      ? fold_observed_gaps(gaps, seed_depth, NULL, NULL, base, offsets)
                      : fold_sampled_gaps(gaps, seed_depth, NULL);
#else
                int r = fold_sampled_gaps(gaps, seed_depth, NULL);
#endif""")
    edit("replay.c","HybridVerdict hybrid_end(void)", """AuditMetrics audit_metrics(void)
{
    return (AuditMetrics){audit_first, prime_count ? previous : 0,
                          audit_endpoint, audit_order, audit_value};
}

int audit_prefix(uint64_t stop)
{
    if (AUDIT_LEVEL != 3 || stop < 3 || stop > GILBREATH_PREFIX_LIMIT) return 1;
    audit_reset(2);
    nres = previous = prime_count = local_failures = prefix_failures = 0;
    left_edge = 1;
    in_window = 1;
    scan_status = HYBRID_OK;
    head_end = -1;
    make_base_primes(floor_sqrt(stop - 1));
    allocate_edges();
    sieve_range(2, stop, verify_prime);
    free_edges();
    free(base_primes);
    if (scan_status || local_failures || prefix_failures) return 1;
    printf("audit-prefix stop=%llu primes=%llu order=%d q=%llu value=%u\\n",
           (u64)stop, prime_count, audit_order, audit_endpoint, audit_value);
    return 0;
}

HybridVerdict hybrid_end(void)""")
    if level >= 3:
        p=src/"replay_seeds.inc"
        source=p.read_text()
        start=source.index("static int fold_sampled_gaps(")
        stop=source.index("\nstatic void commit_sampled_edge",start)
        observed=source[start:stop]
        observed=observed.replace("fold_sampled_gaps(const uint8_t *gaps, unsigned order, uint16_t *seeds)",
            "fold_observed_gaps(const uint8_t *gaps, unsigned order, uint16_t *seeds,\n"
            "                              const uint64_t *points, u64 base, const uint16_t *offsets)",1)
        where="    for (; r < order; r++) {"
        observed=observed.replace(where,where+"""
        if ((int)r > audit_order) {
            for (unsigned j = 0; j < NEON_VECTORS; ++j) {
                if (vmaxvq_u8(row[j]) < 2) continue;
                uint8_t values[16];
                vst1q_u8(values, row[j]);
                for (unsigned v = 0; v < 16; ++v) {
                    if (values[v] < 2) continue;
                    const unsigned i = j * 16 + v;
                    const u64 q = points ? points[i] : base + offsets[i];
                    observe(q, (int)r, values[v]);
                    if (audit_order == (int)r) break;
                }
                if (audit_order == (int)r) break;
            }
        }""",1)
        p.write_text(source[:stop]+"\n"+observed+source[stop:])
    edit("verification.hpp","inline Result scanSlice(const PrimeTable& table, uint64_t start, uint64_t stop)", """struct SliceAudit {
    uint64_t start=0, stop=0, warmStart=0;
    unsigned attempts=0;
    AuditMetrics metrics{};
    Result result;
    double seconds=0;
};
inline Result scanSlice(const PrimeTable& table, uint64_t start, uint64_t stop, SliceAudit* audit = nullptr)""")
    edit("verification.hpp","        hybrid_begin(start);","""        if (audit) {
            ++audit->attempts;
            audit->warmStart = start - span;
        }
        hybrid_begin(start);""")
    edit("main.cpp","    const auto begin = Clock::now();", """    const auto begin = Clock::now();
    std::vector<SliceAudit> audit(workers);""")
    edit("main.cpp","            return scanSlice(factors, start + width * i / workers, start + width * (i + 1) / workers);","""            auto& record = audit[i];
            record = {};
            record.start = start + width * i / workers;
            record.stop = start + width * (i + 1) / workers;
            const auto clock = Clock::now();
            record.result = scanSlice(factors, record.start, record.stop, &record);
            record.seconds = since(clock);
            record.metrics = audit_metrics();
            return record.result;""")
    edit("main.cpp","        const Interval window{start, stop, result.primes, depth};","""        for (const auto& s : audit) {
            std::clog << "slice window=" << start
                      << " start=" << s.start << " stop=" << s.stop
                      << " count=" << s.result.primes << " warm=" << s.result.warm
                      << " warm_start=" << s.warmStart << " attempts=" << s.attempts
                      << " first=" << s.metrics.first << " last=" << s.metrics.last
                      << " failures=" << s.result.failures << " first_bad=" << s.result.first
                      << " last_bad=" << s.result.last << " incomplete=" << s.result.incomplete
                      << " depth=" << depth << " order=" << s.metrics.order
                      << " q=" << s.metrics.endpoint << " value=" << s.metrics.value
                      << " seconds=" << s.seconds << '\\n';
        }
        std::clog.flush();
        if (!std::clog) throw std::runtime_error("Cannot write telemetry");
        const Interval window{start, stop, result.primes, depth};""")
    edit("main.cpp",'    if (command == "prefix" && (argc == 3 || argc == 4)) {',
         '''    if (command == "audit-prefix" && argc == 3) return audit_prefix(number(argv[2]));
    if (command == "prefix" && (argc == 3 || argc == 4)) {''')
    common=["-O3","-march=native",f"-DAUDIT_LEVEL={level}"]
    subprocess.run(["cc","-std=gnu11",*common,"-c",src/"replay.c","-o",src/"replay.o"],check=True)
    subprocess.run(["c++","-std=c++17","-pthread",*common,f"-I{upstream/'include'}",f"-I{upstream/'src'}",
                    src/"main.cpp",src/"replay.o",library/"libprimesieve.a","-lm","-o",root/name],check=True)
