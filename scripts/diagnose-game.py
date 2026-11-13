#!/usr/bin/env python3
"""Run randomized, bounded NESRecomp smoke tests and bundle diagnostics.

This checks runner health and native/interpreter determinism, not whether a
human would consider a game playable or a level cleared.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import random
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

BUTTONS = ("A", "B", "SELECT", "START", "UP", "DOWN", "LEFT", "RIGHT")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def sha1(path: Path) -> str:
    h = hashlib.sha1()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def make_schedule(path: Path, seed: int, frames: int, game_mode: int | None = None) -> None:
    rng = random.Random(seed)
    # Give title screens time to initialize. The catalogued Donkey Kong
    # Classics title gets directed coverage of its four menu combinations.
    if game_mode is None:
        steps = [(0, "-"), (90, "START"), (91, "-")]
        cursor = 150
    else:
        steps = [(0, "-"), (140, "RIGHT" if game_mode >= 2 else "-"),
                 (141, "-"), (150, "DOWN" if game_mode % 2 else "-"),
                 (151, "-"), (180, "START"), (181, "-")]
        cursor = 240
    while cursor < frames:
        count = rng.randint(1, 3)
        buttons = "+".join(rng.sample(BUTTONS, count))
        if ("UP" in buttons and "DOWN" in buttons) or ("LEFT" in buttons and "RIGHT" in buttons):
            buttons = rng.choice(("UP", "DOWN", "LEFT", "RIGHT", "A", "B", "START"))
        steps.append((cursor, buttons))
        steps.append((min(cursor + rng.randint(8, 24), frames - 1), "-"))
        cursor += rng.randint(35, 110)
    # A repeated frame can arise near the end; retain the last requested state.
    by_frame = dict(steps)
    path.write_text("".join(f"{frame} {buttons}\n" for frame, buttons in sorted(by_frame.items())), encoding="ascii")


def run_one(runner: Path, rom: Path, work: Path, run_number: int, variant: str,
            frames: int, seed: int, timeout: int, game_mode: int | None = None) -> dict:
    tag = f"run-{run_number:02d}-{variant}"
    schedule, screenshot, hashes = (work / f"{tag}.{ext}" for ext in ("input", "png", "hashes"))
    stdout_path, stderr_path = work / f"{tag}.stdout.txt", work / f"{tag}.stderr.txt"
    make_schedule(schedule, seed, frames, game_mode)
    command = [str(runner), str(rom), "--frames", str(frames), "--input", str(schedule),
               "--hash-out", str(hashes), "--screenshot", str(screenshot)]
    if variant == "interp-only":
        command.append("--interp-only")
    started = time.monotonic()
    timed_out = False
    try:
        completed = subprocess.run(command, capture_output=True, text=True, timeout=timeout, check=False)
        stdout_path.write_text(completed.stdout, encoding="utf-8", errors="replace")
        stderr_path.write_text(completed.stderr, encoding="utf-8", errors="replace")
        exit_code = completed.returncode
    except subprocess.TimeoutExpired as exc:
        timed_out = True
        exit_code = None
        stdout_path.write_bytes(exc.stdout if isinstance(exc.stdout, bytes) else (exc.stdout or b"").encode())
        stderr_path.write_bytes(exc.stderr if isinstance(exc.stderr, bytes) else (exc.stderr or b"").encode())
    elapsed = round(time.monotonic() - started, 3)
    output = stdout_path.read_text(encoding="utf-8", errors="replace")
    problems = []
    if timed_out:
        problems.append(f"timed out after {timeout} seconds")
    elif exit_code != 0:
        problems.append(f"runner exited with code {exit_code}")
    if not hashes.exists() or hashes.stat().st_size == 0:
        problems.append("per-frame state/hash log was not created")
    if not screenshot.exists() or screenshot.stat().st_size < 100:
        problems.append("screenshot was not created or is unexpectedly small")
    if "frames=" not in output or "mode=" not in output:
        problems.append("runner summary is missing (possible early exit or incompatible runner)")
    return {"run": run_number, "variant": variant, "seed": seed, "framesRequested": frames, "gameModeIndex": game_mode,
            "exitCode": exit_code, "timedOut": timed_out, "elapsedSeconds": elapsed,
            "status": "FAIL" if problems else "PASS", "problems": problems,
            "screenshot": screenshot.name if screenshot.exists() else None,
            "hashLog": hashes.name if hashes.exists() else None,
            "inputSchedule": schedule.name, "stdout": stdout_path.name, "stderr": stderr_path.name,
            "hashSha256": sha256(hashes) if hashes.exists() else None,
            "screenshotSha256": sha256(screenshot) if screenshot.exists() else None,
            "_hashPath": hashes}


def main() -> int:
    parser = argparse.ArgumentParser(description="Randomized NESRecomp smoke test with automatic logs and a shareable ZIP report.")
    parser.add_argument("--runner", required=True, type=Path, help="Path to the built NESRecomp game executable")
    parser.add_argument("--rom", required=True, type=Path, help="Path to your legally obtained ROM image")
    parser.add_argument("--runs", type=int, default=4, help="Random seeds to test (default: 4)")
    parser.add_argument("--frames", type=int, default=900, help="Frames per run and mode (default: 900)")
    parser.add_argument("--seed", type=int, default=None, help="Repeatable starting seed (random by default)")
    parser.add_argument("--timeout", type=int, default=90, help="Seconds allowed per test (default: 90)")
    parser.add_argument("--output", type=Path, default=Path("retro-roulette-diagnostics.zip"), help="Report ZIP path")
    args = parser.parse_args()
    runner, rom = args.runner.expanduser().resolve(), args.rom.expanduser().resolve()
    if not runner.is_file() or not os.access(runner, os.X_OK):
        parser.error(f"runner is missing or not executable: {runner}")
    if not rom.is_file():
        parser.error(f"ROM file does not exist: {rom}")
    if not 1 <= args.runs <= 100 or not 1 <= args.frames <= 10_000_000 or args.timeout < 1:
        parser.error("runs must be 1..100, frames 1..10,000,000, and timeout must be positive")
    base_seed = args.seed if args.seed is not None else random.SystemRandom().randrange(1, 2**31)
    rng = random.Random(base_seed)
    output = args.output.expanduser().resolve()
    if output in (rom, runner):
        parser.error("report output must not overwrite the ROM or runner")
    output.parent.mkdir(parents=True, exist_ok=True)
    records = []
    failures = []
    with tempfile.TemporaryDirectory(prefix="retro-roulette-diagnostics-") as temp:
        work = Path(temp)
        # Apply only the catalog-verified private header repair needed by the
        # exact bundled Donkey Kong Classics dump; never modify the user's ROM.
        effective_rom = rom
        rom_fix = "none"
        if rom.stat().st_size == 65552 and sha1(rom) == "c44b17be729ab8dbfa534d92d931503bb42e56d4":
            patched = bytearray(rom.read_bytes())
            if patched[:7] != bytes((0x4E, 0x45, 0x53, 0x1A, 0x02, 0x04, 0x00)) or patched[7:16] != b"DiskDude!":
                parser.error("Catalogued Donkey Kong Classics hash had an unexpected header; refusing to patch it")
            patched[6] = 0x30
            patched[7:16] = b"\0" * 9
            effective_rom = work / "Donkey-Kong-Classics-private-CNROM.nes"
            effective_rom.write_bytes(patched)
            rom_fix = "verified private header repair: clear DiskDude! tail and select CNROM mapper 3"
        for run_number in range(1, args.runs + 1):
            case_seed = rng.randrange(1, 2**31)
            game_mode = (run_number - 1) % 4 if rom_fix != "none" else None
            native = run_one(runner, effective_rom, work, run_number, "native", args.frames, case_seed, args.timeout, game_mode)
            interp = run_one(runner, effective_rom, work, run_number, "interp-only", args.frames, case_seed, args.timeout, game_mode)
            native_hash, interp_hash = native.pop("_hashPath"), interp.pop("_hashPath")
            pair_problems = []
            if native_hash.exists() and interp_hash.exists() and native_hash.stat().st_size and interp_hash.stat().st_size:
                if native_hash.read_bytes() != interp_hash.read_bytes():
                    pair_problems.append("native and interpreter-only per-frame logs differ")
            else:
                pair_problems.append("could not compare native/interpreter per-frame logs")
            native_shot = work / native["screenshot"] if native["screenshot"] else None
            interp_shot = work / interp["screenshot"] if interp["screenshot"] else None
            if native_shot and interp_shot and native_shot.exists() and interp_shot.exists():
                if sha256(native_shot) != sha256(interp_shot):
                    pair_problems.append("native and interpreter-only screenshots differ")
            else:
                pair_problems.append("could not compare native/interpreter screenshots")
            mode_names = ["Donkey Kong · Game A", "Donkey Kong · Game B",
                          "Donkey Kong Jr · Game A", "Donkey Kong Jr · Game B"]
            pair = {"run": run_number, "seed": case_seed, "gameModeIndex": game_mode,
                    "gameMode": mode_names[game_mode] if game_mode is not None else None,
                    "status": "FAIL" if pair_problems else "PASS",
                    "problems": pair_problems, "native": native, "interpOnly": interp}
            records.append(pair)
            if pair["status"] == "FAIL":
                failures.append(f"Run {run_number} (seed {case_seed}): " + "; ".join(pair_problems))
            for result in (native, interp):
                if result["status"] == "FAIL":
                    failures.append(f"Run {run_number} {result['variant']}: " + "; ".join(result["problems"]))
            mode_note = f", {pair['gameMode']}" if pair["gameMode"] else ""
            print(f"Run {run_number}/{args.runs}: native {native['status']}, interpreter {interp['status']}, parity {pair['status']} (seed {case_seed}{mode_note})")

        report = {"schemaVersion": 1, "tool": "Retro Roulette randomized smoke test",
                  "baseSeed": base_seed, "framesPerRun": args.frames, "romFileName": rom.name,
                  "romBytes": rom.stat().st_size, "romSha256": sha256(rom), "romPreparation": rom_fix,
                  "runnerFileName": runner.name, "runnerSha256": sha256(runner),
                  "tests": records, "overall": "FAIL" if failures else "PASS",
                  "limitations": ["Checks bounded runner execution, output creation, and native/interpreter per-frame parity.",
                                  "Randomized button schedules explore input/menu paths but cannot prove gameplay correctness or level completion.",
                                  "No ROM or executable is included in this report; screenshots and logs may contain game imagery/state."]}
        (work / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        summary = ["Retro Roulette · randomized game diagnostics", "",
                   f"Result: {report['overall']}", f"ROM: {rom.name} ({rom.stat().st_size} bytes)",
                   f"ROM SHA-256: {report['romSha256']}", f"ROM preparation: {rom_fix}", f"Runner: {runner.name}",
                   f"Runner SHA-256: {report['runnerSha256']}", f"Base seed: {base_seed}",
                   f"Runs: {args.runs} × {args.frames} frames per mode", "",
                   "Checks: process exit, runner summary, screenshot/hash-log output, and exact native/interpreter frame-log parity.",
                   "Note: randomized inputs are exploratory, not proof that gameplay is correct or that a level was cleared.",
                   "The ROM and executable are not included. Review screenshots before sharing.", "",
                   "Test details:"]
        for pair in records:
            summary.append(f"- Run {pair['run']} seed {pair['seed']}{' · ' + pair['gameMode'] if pair['gameMode'] else ''}: {pair['status']}")
            for variant in ("native", "interpOnly"):
                result = pair[variant]
                summary.append(f"  - {result['variant']}: {result['status']}, exit={result['exitCode']}, {result['elapsedSeconds']}s")
                summary.extend(f"    - {problem}" for problem in result["problems"])
            summary.extend(f"  - {problem}" for problem in pair["problems"])
        (work / "README.txt").write_text("\n".join(summary) + "\n", encoding="utf-8")
        with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for file in sorted(work.iterdir()):
                if file.is_file() and file != effective_rom:
                    archive.write(file, file.name)
    print(f"Report saved: {output}")
    if failures:
        print(f"{len(failures)} issue(s) detected; attach the ZIP report when reporting them.")
        return 1
    print("All runner smoke checks passed. This does not certify gameplay correctness.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
