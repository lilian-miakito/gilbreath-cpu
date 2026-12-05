#!/usr/bin/env python3
"""Run the CPU verifier and commit each finished window to its evidence store."""
import argparse
import base64
import gzip
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile

from certificat import (COUNT_START, COUNT_STOP, DEPTH, START, STOP, WIDTH, WORKERS,
                         bounds, first_stable, make_cone, numbers, origin_records,
                         replay, require, window_records)

FILE_PLAN = "campagne.json"
FILE_PREFIX = "amorce.json.gz"
FILE_FINAL = "final.json"
SUMMARY = frozenset("windows integers primes seconds depth billion_integers_per_second".split())


def encoded(value):
    return (json.dumps(value, separators=(",", ":"), sort_keys=True) + "\n").encode()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def s3_call(*args, **kwargs):
    return subprocess.run(["aws", "--no-cli-pager", "--cli-connect-timeout", "10",
                           "--cli-read-timeout", "40", *args], check=True, **kwargs)


class Evidence:
    def __init__(self, root, s3=None, owner=None):
        self.root = root.resolve()
        self.root.mkdir(parents=True, exist_ok=True)
        self.owner = owner
        if s3:
            self.bucket, _, self.prefix = s3.removeprefix("s3://").partition("/")
            self.prefix = self.prefix.rstrip("/")
            require(s3.startswith("s3://") and self.bucket and self.prefix and owner, "Invalid S3 destination")
        else:
            self.bucket = None

    def download(self):
        if self.bucket:
            s3_call("s3", "sync", f"s3://{self.bucket}/{self.prefix}/", str(self.root),
                    "--checksum-mode", "ENABLED", "--only-show-errors")

    def exists(self, name):
        return (self.root / name).exists()

    def read(self, name):
        data = (self.root / name).read_bytes()
        return json.loads(gzip.decompress(data) if name.endswith(".gz") else data)

    def commit(self, name, value):
        content = encoded(value)
        if name.endswith(".gz"):
            content = gzip.compress(content, mtime=0)
        target = self.root / name
        target.parent.mkdir(exist_ok=True, parents=True)
        if target.exists():
            require(self.read(name) == value, f"Conflicting evidence at {name}")
            return
        with tempfile.NamedTemporaryFile(dir=target.parent, prefix=".pending-", delete=False) as f:
            staged = Path(f.name)
            f.write(content)
            f.flush()
            os.fsync(f.fileno())
        try:
            if self.bucket:
                self.upload(staged, name, content)
            os.replace(staged, target)
        finally:
            staged.unlink(missing_ok=True)

    def upload(self, staged, name, content):
        sha = base64.b64encode(hashlib.sha256(content).digest()).decode()
        key = f"{self.prefix}/{name}"
        common = ["--bucket", self.bucket, "--expected-bucket-owner", self.owner, "--key", key]
        attempt = subprocess.run(["aws", "--no-cli-pager", "--cli-connect-timeout", "10",
                                  "--cli-read-timeout", "40", "s3api", "put-object", *common,
                                  "--body", str(staged), "--if-none-match", "*",
                                  "--server-side-encryption", "AES256",
                                  "--checksum-algorithm", "SHA256", "--checksum-sha256", sha],
                                 capture_output=True, text=True)
        if attempt.returncode == 0:
            return
        # A retry can follow a timeout after the original PUT was already committed.
        seen = s3_call("s3api", "head-object", *common, "--checksum-mode", "ENABLED",
                       capture_output=True, text=True)
        require(json.loads(seen.stdout).get("ChecksumSHA256") == sha,
                f"S3 commit failed or conflicts at {key}: {attempt.stderr.strip()}")


def config(source):
    return {"schema": 1, "source_bundle_sha256": source, "target": [2, STOP],
            "prefix_stop": START, "width": WIDTH, "workers": WORKERS,
            "half_gap_cut": DEPTH, "prefix_count": COUNT_START, "target_count": COUNT_STOP}


def stem(index):
    return f"fenetres/{index:04d}.json.gz"


def assignment(plan):
    require(plan["target"][0] == 2 and plan["half_gap_cut"] == DEPTH, "Unsupported campaign")
    return bounds(plan["prefix_stop"], plan["target"][1], plan["width"])


def check_environment(store, plan, name):
    require(re.fullmatch(r"environnements/[A-Za-z0-9-]+[.]json", name),
            "Invalid build provenance name")
    environment = store.read(name)
    require(environment["bundle_sha256"] == plan["source_bundle_sha256"]
            and re.fullmatch(r"[0-9a-f]{40}", environment["native_commit"])
            and environment["binaires"].keys() == {"frontiere", "exact"}
            and all(re.fullmatch(r"[0-9a-f]{64}", sha) for sha in environment["binaires"].values()),
            "Build provenance does not match the campaign")
    return environment


def read_prefix(store, plan):
    data = store.read(FILE_PREFIX)
    winner = origin_records(data["native"], data["exact"], plan["prefix_stop"], plan["prefix_count"])
    replay(data["cone"], winner)
    check_environment(store, plan, data["environment"])
    return data


def read_window(store, plan, index, interval):
    data = store.read(stem(index))
    require(data["index"] == index and data["interval"] == list(interval), "Window identity mismatch")
    count, winner = window_records(data["logs"], interval, plan["workers"], data["mode"])
    require(count == data["count"] and winner is not None, "Window metadata mismatch")
    replay(data["cone"], winner)
    check_environment(store, plan, data["environment"])
    return data


def confirmed(store, plan, windows):
    prefix = read_prefix(store, plan) if store.exists(FILE_PREFIX) else None
    existing = sorted(path.name for path in (store.root / "fenetres").glob("*.json.gz"))
    require(existing == [Path(stem(i)).name for i in range(len(existing))]
            and len(existing) <= len(windows), "S3 checkpoints are not a contiguous campaign prefix")
    require(prefix or not existing, "Missing proof of the origin")
    completed = [read_window(store, plan, i, windows[i]) for i in range(len(existing))]
    return prefix, completed


def native_output(binary, args, expected_lines):
    result = subprocess.run([binary, *args], check=True, capture_output=True, text=True)
    require(not result.stderr and result.stdout.endswith("\n"), "Unexpected verifier output")
    lines = result.stdout.splitlines()
    require(len(lines) == expected_lines, "Incomplete verifier output")
    return lines


def start_prefix(store, plan, binary, environment):
    stop, workers = plan["prefix_stop"], plan["workers"]
    native, = native_output(binary / "frontiere", ["prefix", str(stop), str(workers)], 1)
    exact, = native_output(binary / "exact", ["audit-prefix", str(stop)], 1)
    winner = origin_records(native, exact, stop, plan["prefix_count"])
    cone = make_cone(winner)
    replay(cone, winner)
    record = {"native": native, "exact": exact, "cone": cone, "environment": environment}
    store.commit(FILE_PREFIX, record)
    return record


def stream(binary, mode, start, width, workers, frames, diagnostic):
    command = [binary / mode, "verify", str(start), str(width), str(workers), str(frames)]
    counts, lines = [], []
    summary = None
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as child:
        try:
            for line in child.stdout:
                require(line.endswith("\n"), "Incomplete verifier line")
                lines.append(line.rstrip("\n"))
                if line.startswith(("window ", "summary ")):
                    diagnostic.write_text("\n".join(lines) + "\n")
                    if line.startswith("summary "):
                        require(summary is None, "Duplicate verifier summary")
                        summary = numbers(lines[-1], "summary", SUMMARY)
                        require(len(lines) == 1 and len(counts) == frames and summary["windows"] == frames
                                and summary["primes"] == sum(counts) and summary["integers"] == width * frames
                                and summary["depth"] == DEPTH, "Invalid verifier summary")
                        lines.clear()
                        continue
                    require(len(counts) < frames, "Unexpected extra verifier window")
                    lo = start + len(counts) * width
                    window = (lo, lo + width)
                    count, winner = window_records(lines, window, workers, mode)
                    counts.append(count)
                    yield window, lines, count, winner
                    lines = []
                else:
                    require(line.startswith("slice ") and len(lines) <= workers, f"Verifier: {line.rstrip()}")
            require(child.wait() == 0 and len(counts) == frames and not lines
                    and summary is not None, "Verifier exited without a complete summary")
        finally:
            if child.poll() is None:
                child.terminate()
                try:
                    child.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()


def save_windows(store, plan, binary, environment, windows, start_index, completed, diagnostic):
    workers = plan["workers"]
    i = start_index
    while i < len(windows):
        lo, hi = windows[i]
        width = hi - lo
        frames = len(windows) - i
        if windows[-1][1] - windows[-1][0] != width:
            frames -= 1
        for interval, logs, count, winner in stream(binary, "frontiere", lo, width, workers, frames, diagnostic):
            mode = "frontiere"
            if winner is None:
                mode = "exact"
                exact, = list(stream(binary, mode, interval[0], width, workers, 1, diagnostic))
                _, logs, exact_count, winner = exact
                require(exact_count == count and winner is not None,
                        "Exact replay did not produce a witness with matching prime count")
            cone = make_cone(winner)
            replay(cone, winner)
            record = {"index": i, "interval": list(interval), "count": count, "mode": mode,
                      "logs": logs, "cone": cone, "environment": environment}
            store.commit(stem(i), record)
            completed.append(record)
            i += 1
            print(f"COMMITTED {i}/{len(windows)} [{interval[0]},{interval[1]}) "
                  f"pi={count} witness_order={cone['order']}", flush=True)


def certificate(store, plan, prefix, completed):
    total = plan["prefix_count"] + sum(w["count"] for w in completed)
    require(total == plan["target_count"], f"Unexpected final prime count {total}")
    contributions = [prefix] + completed
    witness = max(contributions, key=lambda w: w["cone"]["order"])["cone"]
    stop = plan["target"][1]
    require(witness["endpoint"] < stop, "Witness outside the certified prefix")
    halo = first_stable(stop, witness["order"])
    files = [FILE_PLAN, FILE_PREFIX] + [stem(i) for i in range(len(completed))]
    files.extend(sorted({w["environment"] for w in contributions}))
    return {"status": "complet", "borne": stop, "premiers": total, "fenetres": len(completed),
            "coupe_demi_ecarts": DEPTH, "borne_inferieure_G": witness["order"] + 1,
            "temoin_maximal": {key: witness[key] for key in ("order", "value", "endpoint")},
            "bord_droit": halo, "sha256": {name: digest(store.root / name) for name in files}}


def run(store, plan, binary, environment, diagnostic):
    store.download()
    store.commit(FILE_PLAN, plan)
    provenance = check_environment(store, plan, environment)
    require(all(digest(binary / name) == sha for name, sha in provenance["binaires"].items()),
            "Local binary digest disagrees with the published build provenance")
    windows = assignment(plan)
    prefix, completed = confirmed(store, plan, windows)
    print(f"RESUME {len(completed)}/{len(windows)}", flush=True)
    if prefix is None:
        prefix = start_prefix(store, plan, binary, environment)
    save_windows(store, plan, binary, environment, windows, len(completed), completed, diagnostic)
    result = certificate(store, plan, prefix, completed)
    full_report = "\n".join([prefix["native"]] + [w["logs"][-1] for w in completed]) + "\n"
    recombined = subprocess.run([binary / "frontiere", "join", str(plan["workers"])],
                                input=full_report, capture_output=True, check=True, text=True)
    expected = (f"prefix [2,{plan['target'][1]}) primes={result['premiers']} "
                f"failures=0 depth={DEPTH}\n")
    require(recombined.stdout == expected and not recombined.stderr, "Native join disagrees")
    store.commit(FILE_FINAL, result)
    print(f"ALLDONE stop={result['borne']} pi={result['premiers']} G={result['bord_droit']['G']}", flush=True)


def verify_archive(store, partial=False):
    plan = store.read(FILE_PLAN)
    require(re.fullmatch(r"[0-9a-f]{64}", plan["source_bundle_sha256"])
            and plan == config(plan["source_bundle_sha256"]), "Unexpected production campaign settings")
    windows = assignment(plan)
    prefix, completed = confirmed(store, plan, windows)
    if not store.exists(FILE_FINAL) and partial:
        print(f"PARTIEL amorce={bool(prefix)} fenetres={len(completed)}/{len(windows)}")
        return
    require(prefix and len(completed) == len(windows), "The campaign is incomplete")
    expected = certificate(store, plan, prefix, completed)
    require(store.read(FILE_FINAL) == expected, "Final certificate or SHA-256 manifest mismatch")
    print(f"Archive vérifiée. π({expected['borne']})={expected['premiers']} G={expected['bord_droit']['G']}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    compute = commands.add_parser("run")
    compute.add_argument("binary", type=Path)
    compute.add_argument("archive", type=Path)
    compute.add_argument("source_sha")
    compute.add_argument("environment")
    compute.add_argument("--s3")
    compute.add_argument("--owner")
    compute.add_argument("--diagnostic", type=Path, required=True)
    check = commands.add_parser("verify")
    check.add_argument("archive", type=Path)
    check.add_argument("--partial", action="store_true")
    args = parser.parse_args()
    if args.command == "run":
        run(Evidence(args.archive, args.s3, args.owner), config(args.source_sha),
            args.binary.resolve(), args.environment, args.diagnostic)
    else:
        verify_archive(Evidence(args.archive), args.partial)


if __name__ == "__main__":
    main()
