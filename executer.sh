#!/usr/bin/env bash
set -euo pipefail
owner=$1
s3=$2
attempt=$3
source_sha=$4
native_commit=$5
test "$(uname -m)" = aarch64
test "$(nproc)" = 192
export AWS_PAGER='' AWS_RETRY_MODE=standard AWS_MAX_ATTEMPTS=6 PYTHONDONTWRITEBYTECODE=1
export PYTHONPATH="$PWD"
export JOBS=12
instrumentation=instrumentation
bin="$PWD/bin"
profile="$PWD/gilbreath-cpu/config/c9g-48xlarge.hpp"
(cd gilbreath-cpu && bash -ec '. ./tools/library.sh; build_verifier "$1" "$2"' _ "$bin/lib" "$profile")
python3 "$instrumentation/construire.py" "$bin"
env_name="environnements/$attempt.json"
python3 - "$env_name" "$s3" "$owner" "$bin" "$source_sha" "$native_commit" <<'PY'
from pathlib import Path
import subprocess
import sys

from campagne import Evidence, digest

name, s3, owner, binaries, source, native_commit = sys.argv[1:]
def command(*args):
    return subprocess.check_output(args, text=True).strip()
environment = {"native_commit": native_commit, "bundle_sha256": source,
               "binaires": {n: digest(Path(binaries) / n) for n in ("frontiere","exact")},
               "compiler": command("cc", "--version"), "cpu": command("lscpu"),
               "os": command("uname", "-a"), "aws_cli": command("aws", "--version")}
Evidence(Path("preuves"), s3, owner).commit(name, environment)
PY
python3 -u campagne.py run "$bin" preuves "$source_sha" "$env_name" \
    --s3 "$s3" --owner "$owner" --diagnostic "$PWD/fenetre-pending.log"
