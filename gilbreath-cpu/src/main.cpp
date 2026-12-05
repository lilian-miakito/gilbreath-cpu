#include "join.hpp"

#include <cstdio>
#include <iomanip>
#include <iostream>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace {
using namespace gb;

void verify(uint64_t start, uint64_t width, uint64_t workers, uint64_t windows)
{
    constexpr uint64_t limit = uint64_t{1} << 62;
    if (!workers || workers > 384 || start < GILBREATH_PREFIX_LIMIT || start >= limit ||
        width > 64'000'000'000'000ULL || width / workers < 1024 ||
        !windows || windows > (limit - 1 - start) / width)
        throw std::runtime_error("Range or worker count outside the supported domain.");
#ifdef __GLIBC__
    mallopt(M_ARENA_MAX, static_cast<int>(workers));
#endif
    WorkerPool pool(static_cast<unsigned>(workers));
    PrimeTable factors;
    std::vector<Interval> intervals;
    const auto begin = Clock::now();
    std::cout << std::fixed << std::setprecision(6);
    for (uint64_t frame = 0; frame < windows; ++frame, start += width) {
        const auto tick = Clock::now();
        const uint64_t stop = start + width;
        factors.cover(stop - 1);
        Result result = parallel(pool, static_cast<unsigned>(workers), [&](unsigned i) {
            return scanSlice(factors, start + width * i / workers, start + width * (i + 1) / workers);
        });
        uint64_t depth = GILBREATH_FIRST_DEPTH;
        if (result.incomplete || result.failures) {
            depth = resolveDepth(depth, stop, [&](uint64_t d) {
                if (result.incomplete) return exactRange(start, stop, d, result.primes);
                if (d == GILBREATH_FIRST_DEPTH) return false;
                return checkDescendants(start, stop, result.first, result.last, d - GILBREATH_FIRST_DEPTH,
                                        afterPrimes, [&](uint64_t lo, uint64_t hi) {
                    uint64_t checked;
                    return lo == hi || exactRange(lo, hi, d, checked);
                });
            });
        }
        const Interval window{start, stop, result.primes, depth};
        if (intervals.empty() || !intervals.back().extend(window)) intervals.push_back(window);
        std::cout << "window [" << start << ',' << stop << ") primes=" << result.primes
                  << " failures=0 overlap=" << result.warm << " depth=" << depth << " seconds=" << since(tick) << '\n' << std::flush;
        if (!std::cout) throw std::runtime_error("Cannot write window output.");
    }
    const Interval total = joinIntervals(std::move(intervals), workers);
    const double seconds = since(begin);
    std::cout << "summary windows=" << windows << " integers=" << windows * width
              << " primes=" << total.primes << " seconds=" << seconds
              << " depth=" << total.depth << " billion_integers_per_second=" << double(windows * width) / 1e9 / seconds << '\n';
}

int run(int argc, char** argv)
{
    using gb::number;
    std::string_view command = argc > 1 ? argv[1] : "";
    if (command == "prefix" && (argc == 3 || argc == 4)) {
        const uint64_t stop = number(argv[2]);
        const int status = hybrid_prefix(stop, argc == 4 ? number(argv[3]) : tuning::workers);
        if (status != GILBREATH_RETRY) return status;
        uint64_t count = 0;
        const auto depth = gb::resolveDepth(GILBREATH_FIRST_DEPTH, stop, [&](uint64_t d) {
            return gb::exactRange(2, stop, d, count);
        });
        std::cout << "prefix [2," << stop << ") primes=" << count << " failures=0 initial_failures=0 depth="
                  << depth << '\n';
        return 0;
    }
    if (command == "verify" && argc >= 3 && argc <= 6) {
        const auto width = argc >= 4 ? number(argv[3]) : tuning::windowWidth;
        const auto workers = argc >= 5 ? number(argv[4]) : tuning::workers;
        const auto windows = argc >= 6 ? number(argv[5]) : 1;
        verify(number(argv[2]), width, workers, windows);
        return 0;
    }
    if (command == "join" && (argc == 2 || argc == 3)) {
        const auto result = gb::join(std::cin, argc == 3 ? number(argv[2]) : tuning::workers);
        std::cout << (result.start == 2 ? "prefix" : "window") << " [" << result.start << ',' << result.stop
                  << ") primes=" << result.primes << " failures=0 depth=" << result.depth << '\n';
        return 0;
    }
    const bool help = command == "--help" && argc == 2;
    (help ? std::cout : std::cerr) << "Usage: gilbreath-cpu prefix STOP [WORKERS]\n"
                 "       gilbreath-cpu verify START [WIDTH [WORKERS [WINDOWS]]]\n"
                 "       gilbreath-cpu join [WORKERS]\n";
    return help ? 0 : 1;
}
}

int main(int argc, char** argv)
try {
    const int status = run(argc, argv);
    std::cout.flush();
    if (!std::cout || std::fflush(stdout) == EOF || std::ferror(stdout))
        throw std::runtime_error("Cannot write verifier output.");
    return status;
} catch (const gb::Counterexample& e) {
    std::cerr << "counterexample row=" << e.row << " prime=" << e.prime << " left=" << e.value << '\n';
    return 2;
} catch (const std::exception& error) {
    std::cerr << "inconclusive: " << error.what() << '\n';
    return 1;
}
