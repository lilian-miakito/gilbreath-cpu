#!/usr/bin/env python3
"""Contrôle indépendant par triangle des différences et cribles de référence."""

from math import isqrt
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory


def primes_below(stop):
    candidates = bytearray(b"\1") * stop
    candidates[:2] = b"\0\0"
    for p in range(2, isqrt(stop - 1) + 1):
        if candidates[p]:
            candidates[p*p::p] = b"\0" * ((stop - 1 - p*p) // p + 1)
    return [p for p, flag in enumerate(candidates) if flag]


def is_prime_64(n):
    for p in (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37):
        if n % p == 0:
            return n == p
    d = n - 1
    s = 0
    while d % 2 == 0:
        s += 1
        d //= 2
    for base in (2, 325, 9375, 28178, 450775, 9780504, 1795265022):
        if base % n == 0:
            continue
        x = pow(base, d, n)
        if x in (1, n - 1):
            continue
        for _ in range(s - 1):
            x = x*x % n
            if x == n - 1:
                break
        else:
            return False
    return True


def differences(row):
    return [abs(a - b) for a, b in zip(row[1:], row)]


def expected(primes, start, stop, depth):
    odd = [p for p in primes if p != 2]
    row = [(b - a) // 2 for a, b in zip(odd, odd[1:])]
    heads = [-1] * len(odd)
    local = []
    for level in range(min(depth + 1, len(row))):
        for index, value in enumerate(row, level + 1):
            if value >= 2:
                heads[index] = level
                if level == depth and start <= odd[index] < stop:
                    local.append(odd[index])
        row = differences(row)

    prefix = []
    if primes[0] == 2:
        row = primes
        for level in range(1, min(depth + 2, len(primes))):
            row = differences(row)
            q = primes[level]
            if start <= q < stop and row[0] != 1:
                prefix.append(q)
    return {
        "premiers": sum(start <= p < stop for p in primes),
        "échecs du critère local": len(local),
        "échecs du préfixe initial": len(prefix),
        "premier à q": min(local + prefix, default=None),
        "tête max": max((h for q, h in zip(odd, heads) if start <= q < stop), default=-1),
    }


def check(binary, primes, start, stop, depth, mode=2):
    want = expected(primes, start, stop, depth)
    if mode == 2:
        want["désaccords tête dette/bande"] = 0
    result = subprocess.run(
        [binary, str(start), str(stop - start), str(mode), str(depth)],
        text=True, capture_output=True,
    )
    status = 2 if want["premier à q"] is not None else 0
    assert result.returncode == status, result
    for name, value in want.items():
        match = re.search(fr"{name}=(-?\d+)", result.stdout)
        actual = int(match[1]) if match else None
        assert actual == value, (name, value, result.stdout)


def check_workers(binary):
    with TemporaryDirectory(prefix="gilbreath-workers-") as directory:
        for mode, a, width, depth, tile, count in (
            (0, 0, 30_009, 128, 1019, 4),
            (2, 1_000_000, 10_000, 32, 1301, 5),
            (3, 10**17, 6_200_321, 1024, 2_010_137, 3),
        ):
            journal = Path(directory) / f"tranches-{mode}.log"
            args = [binary, str(a), str(width), str(mode), str(depth)]
            serial = subprocess.run(args, text=True, capture_output=True)
            parallel = subprocess.run(args + [str(count), str(tile), str(journal)],
                                      text=True, capture_output=True)
            assert parallel.returncode == serial.returncode and serial.returncode in (0, 2), parallel
            assert serial.stdout == parallel.stdout, (serial, parallel)
            records = sorted(tuple(map(int, line.split(maxsplit=3)[:3]))
                             for line in journal.read_text().splitlines())
            assert [(start, length) for start, length, _ in records] == [
                (j, min(tile, a + width - j)) for j in range(a, a + width, tile)
            ], records
            assert max(status for _, _, status in records) == serial.returncode, records
    print("Workers identiques au calcul série, journal complet et statuts vérifiés.")


def main():
    args = [arg for arg in sys.argv[1:] if arg != "--parallele"]
    binary = Path(args[0] if args else "./gilbreath_dette").resolve()
    low = primes_below(1_010_000)
    samples = [
        (low[:1], 0, 2, 0),
        (low[:13], 2, 43, 131070),
        (low[:100], 3, 500, 0),
        (low[:100], 3, 500, 5),
        (low[:100], 101, 500, 50),
        ([p for p in low if p >= 998_000], 1_000_000, 1_010_000, 32),
    ]
    for sample in samples:
        for mode in (0, 1, 2):
            check(binary, *sample, mode=mode)

    high = 10**17
    start = high - 20_000
    stop = high + 15_001
    external = [p for p in range(start | 1, stop, 2) if is_prime_64(p)]
    for a, b in ((high, stop), (high, high + 4242), (high + 4242, stop)):
        check(binary, external, a, b, 128)

    stop = (1 << 22) + 233
    result = subprocess.run([binary, "0", str(stop), "3"], text=True, capture_output=True, check=True)
    assert int(re.search(r"premiers=(\d+)", result.stdout)[1]) == len(primes_below(stop)), result

    for args in ([], ["0", "0"], ["-1", "2"], ["0", "2", "4"],
                 ["0", "2", "0", "131071"], [str(2**64 - 1), "2"]):
        assert subprocess.run([binary, *args], capture_output=True).returncode == 1, args
    print("Contrôles indépendants réussis : triangle, cas avec violations, crible et frontières.")
    if "--parallele" in sys.argv:
        check_workers(binary)


if __name__ == "__main__":
    main()
