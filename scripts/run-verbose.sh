#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
launcher=""
if (($#)); then
    launcher="$1"
    shift
elif command -v retro-roulette >/dev/null 2>&1; then
    launcher="$(command -v retro-roulette)"
else
    for candidate in "$repo_root/build/retro-roulette" "$repo_root/cmake-build-debug/retro-roulette"; do
        if [[ -x "$candidate" ]]; then
            launcher="$candidate"
            break
        fi
    done
fi

if [[ -z "$launcher" || ! -x "$launcher" ]]; then
    cat >&2 <<'USAGE'
Could not find an executable Retro Roulette launcher.
Usage: scripts/run-verbose.sh [/path/to/retro-roulette] [launcher arguments...]
Build it first or pass the installed launcher path explicitly.
USAGE
    exit 2
fi

export RR_VERBOSE=1
log_file="${RR_VERBOSE_LOG:-$HOME/retro-roulette-verbose.log}"
printf '[Retro Roulette] Verbose mode enabled. Capturing launcher and native-game output to %s\n' "$log_file" >&2

set +e
"$launcher" "$@" 2>&1 | tee "$log_file"
launcher_status=${PIPESTATUS[0]}
exit "$launcher_status"
