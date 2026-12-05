"""Parse the native reports and replay the independent Gilbreath witnesses."""
import math
import re
import sys
from pathlib import Path

# In the S3 bundle verifier.py is next to this file. In the checkout it
# is shared with the previous experiments in the project directory.
project = Path(__file__).resolve().parent.parent.parent.parent
if (project / "verifier.py").is_file():
    sys.path.insert(0, str(project))

from verifier import is_prime_64

DEPTH = 65_536                         # Order in the triangle of half-gaps.
SEED = 256
START, STOP = 10**9, 10**16
WIDTH, WORKERS = 12_288_000_000_000, 192
COUNT_START, COUNT_STOP = 50_847_534, 279_238_341_033_925
SLICE = frozenset("window start stop count warm warm_start attempts first last failures "
                  "first_bad last_bad incomplete depth order q value seconds".split())
WINDOW = frozenset("primes failures overlap depth seconds".split())
PREFIX = frozenset("primes failures initial_failures depth".split())
ORIGIN = frozenset("stop primes order q value".split())


def require(condition, message):
    if not condition:
        raise ValueError(message)


def bounds(start, stop, width):
    return [(lo, min(lo + width, stop)) for lo in range(start, stop, width)]


def numbers(line, kind, keys, interval=None):
    tokens = line.split()
    require(tokens and tokens.pop(0) == kind, f"Unexpected {kind} record: {line!r}")
    if interval is not None:
        lo, hi = interval
        require(tokens and tokens.pop(0) == f"[{lo},{hi})", f"Bad {kind} bounds: {line}")
    result = {}
    for token in tokens:
        key, sep, raw = token.partition("=")
        require(sep and key in keys and key not in result, f"Bad {kind} field: {token}")
        if key in ("seconds", "billion_integers_per_second"):
            value = float(raw)
            require(math.isfinite(value) and value >= 0, "Invalid duration")
        else:
            rule = r"(?:-1|[0-9]+)" if key == "order" else r"[0-9]+"
            require(re.fullmatch(rule, raw), f"Invalid {key}: {raw}")
            value = int(raw)
        result[key] = value
    require(result.keys() == keys, f"Incomplete {kind} record")
    return result


def preceding(end, count):
    q = (end - 2) | 1  # Largest odd integer strictly below end.
    found = []
    while len(found) < count and q >= 3:
        if is_prime_64(q):
            found.append(q)
        q -= 2
    require(len(found) == count, "Insufficient odd predecessors")
    return found[::-1]


def succeeding(start, count):
    q = start | 1
    found = []
    while len(found) < count:
        if is_prime_64(q):
            found.append(q)
        q += 2
    return found


def differences(row):
    return [abs(a - b) for a, b in zip(row, row[1:])]


def consecutive(primes):
    require(3 <= primes[0] <= primes[-1] < 2**64 and primes[0] % 2 == 1,
            "Prime stream outside the deterministic test domain")
    require(primes == [q for q in range(primes[0], primes[-1] + 1, 2) if is_prime_64(q)],
            "The witness omits a prime or contains a composite")


def make_cone(winner):
    order, q, value = winner["order"], winner["q"], winner["value"]
    return {"order": order + 1, "value": 2 * value, "endpoint": q,
            "primes": preceding(q + 1, order + 2)}


def replay(cone, winner):
    depth, value, q = winner["order"] + 1, 2 * winner["value"], winner["q"]
    primes = cone["primes"]
    require((cone["order"], cone["value"], cone["endpoint"]) == (depth, value, q)
            and len(primes) == depth + 1 and primes[-1] == q, "Witness metadata mismatch")
    consecutive(primes)
    row = primes
    for _ in range(depth):
        row = differences(row)
    require(row == [value] and value > 2, "Independent replay of the witness failed")


def window_records(lines, interval, workers, mode):
    lo, hi = interval
    require(mode in ("frontiere", "exact") and len(lines) == workers + 1, "Incomplete window record")
    workers_log = []
    for i, line in enumerate(lines[:-1]):
        entry = numbers(line, "slice", SLICE)
        a = lo + (hi - lo) * i // workers
        b = lo + (hi - lo) * (i + 1) // workers
        require((entry["window"], entry["start"], entry["stop"]) == (lo, a, b), "Worker coverage mismatch")
        require(entry["attempts"] >= 1 and 3 <= entry["warm_start"] < a
                and entry["warm"] >= DEPTH + 2, "Missing predecessor history")
        require(entry["depth"] == DEPTH and all(entry[key] == 0 for key in
                ("failures", "first_bad", "last_bad", "incomplete")),
                f"Worker asked for a native replay at [{a},{b}); no checkpoint committed")
        count, first, last = entry["count"], entry["first"], entry["last"]
        require(0 <= count <= b - a and
                (a <= first <= last < b if count else first == last == 0), "Invalid prime count or endpoints")
        order, q, value = entry["order"], entry["q"], entry["value"]
        if order == -1:
            require(q == value == 0, "Unexpected witness metadata")
        else:
            require((SEED if mode == "frontiere" else 0) <= order < DEPTH
                    and count and first <= q <= last and value >= 2, "Invalid depth witness")
        workers_log.append(entry)
    verdict = numbers(lines[-1], "window", WINDOW, interval)
    require(verdict["failures"] == 0 and verdict["depth"] == DEPTH and
            verdict["primes"] == sum(e["count"] for e in workers_log) and
            verdict["overlap"] == sum(e["warm"] for e in workers_log), "Verdict and worker logs disagree")
    winner = max(workers_log, key=lambda e: e["order"])
    return verdict["primes"], winner if winner["order"] >= 0 else None


def origin_records(native, exact, stop, count):
    expected = numbers(native, "prefix", PREFIX, (2, stop))
    result = numbers(exact, "audit-prefix", ORIGIN)
    require(expected == {"primes": count, "failures": 0, "initial_failures": 0, "depth": DEPTH}
            and result["stop"] == stop and result["primes"] == count, "Prefix verification mismatch")
    require(0 <= result["order"] < DEPTH and 3 < result["q"] < stop and result["value"] >= 2,
            "Invalid exact prefix witness")
    return result


def first_stable(stop, witness_depth):
    """Check the remaining columns starting below stop whose right end is >= stop."""
    first_candidate = witness_depth + 1
    capacity = first_candidate
    while capacity <= DEPTH + 1:
        before, after = preceding(stop, capacity), succeeding(stop, capacity)
        row = before + after
        for depth in range(1, capacity + 1):
            row = differences(row)
            if depth >= first_candidate and all(v in (0, 2) for v in row[capacity-depth:capacity]):
                return {"G": depth, "primes": before[-depth:] + after[:depth],
                        "row": row[capacity-depth:capacity]}
        if capacity == DEPTH + 1:
            break
        capacity = min(DEPTH + 1, 2 * capacity)
    raise ValueError("Final halo needs a deeper certificate")
