#!/usr/bin/env python3
"""Build a SNES title against the *unpatched* framework.

`scripts/build_snes.py` copies the pinned SNESRecomp tree into a build cache and
applies this project's runtime patches to the copy (WAI unwinding, interrupt
slicing, the frame trace ring, the boot press, the hosted Super Mario World and
Donkey Kong Country modules). For the two hosted titles every one of those earns
its place; for a title nobody has hosted yet they are unproven, and a title that
misbehaves is worth one build without them.

This script runs the framework's own project wizard, its own `regen.sh` and a
plain CMake build against `third_party/snesrecomp` as pinned, with no patches at
all. The result plays the same game through the same framework: the only
difference is what this repository adds on top.

    python3 scripts/snes_stock_build.py --rom "ROMs/finished/snes/Super Mario World 2 - Yoshi's Island (USA) (Rev 1).sfc"

Generation needs the analyzer in `recompiler-rs`, which in turn needs a Rust
toolchain; that is the same requirement `regen.sh` has when run by hand. Pass
`--scaffold-only` to stop after the wizard, which needs no Rust.
"""

from __future__ import annotations

import argparse
import pathlib
import shutil
import subprocess
import sys


def run(argv: list[str], cwd: pathlib.Path, env: dict[str, str] | None = None) -> None:
    print("$ " + " ".join(str(part) for part in argv), flush=True)
    subprocess.run(argv, cwd=str(cwd), check=True, env=env)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--rom", required=True, type=pathlib.Path)
    parser.add_argument("--name", default=None, help="project display name (default: the ROM's file stem)")
    parser.add_argument("--dir", type=pathlib.Path, default=None,
                        help="where the project goes (default: ./stock-build)")
    parser.add_argument("--framework", type=pathlib.Path, default=None,
                        help="pinned SNESRecomp checkout (default: third_party/snesrecomp)")
    parser.add_argument("--scaffold-only", action="store_true",
                        help="stop after the wizard; skip generation and the build")
    args = parser.parse_args()

    repo = pathlib.Path(__file__).resolve().parent.parent
    rom = args.rom.resolve(strict=True)
    framework = (args.framework or repo / "third_party" / "snesrecomp").resolve(strict=True)
    name = args.name or rom.stem
    root = (args.dir or repo / "stock-build").resolve()

    wizard = framework / "tools" / "new_project" / "setup_project.sh"
    if not wizard.is_file():
        print(f"the pinned framework is incomplete: {wizard} is missing", file=sys.stderr)
        print("run: git submodule update --init third_party/snesrecomp", file=sys.stderr)
        return 2
    if not (framework / "recompiler-rs" / "Cargo.toml").is_file():
        print(f"warning: {framework} does not look like the SNESRecomp tree", file=sys.stderr)

    root.mkdir(parents=True, exist_ok=True)
    bash = shutil.which("bash") or "/bin/bash"
    run([bash, str(wizard), "--rom", str(rom), "--dir", str(root), "--name", name,
         "--players", "1", "--no-recomp-ui", "--no-netplay", "--no-ci",
         "--no-fetch-boxart", "--no-github", "--no-submodules",
         "--no-generate", "--no-build", "--yes"], root)
    project = root / (name.replace(" ", "").replace("'", "") + "SNESRecomp")
    if not (project / "CMakeLists.txt").is_file():
        matches = [child for child in root.iterdir() if (child / "CMakeLists.txt").is_file()]
        if len(matches) != 1:
            print(f"could not identify the scaffolded project under {root}", file=sys.stderr)
            return 1
        project = matches[0]
    print(f"\nstock project: {project}")

    if args.scaffold_only:
        print("stopped after the wizard (--scaffold-only)")
        return 0

    import os
    env = os.environ.copy()
    env["SNESRECOMP_ROOT"] = str(framework)
    run([bash, str(project / "tools" / "regen.sh"), "--rom", str(rom)], project, env)

    cmake = shutil.which("cmake")
    if not cmake:
        print("cmake was not found on PATH", file=sys.stderr)
        return 1
    build = root / "b-stock"
    run([cmake, "-S", str(project), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
         f"-DSNESRECOMP_ROOT={framework}"], project, env)
    run([cmake, "--build", str(build), "--config", "Release", "--parallel", "2"], project, env)
    for candidate in (build / "Release" / project.name, build / project.name):
        if candidate.is_file():
            print(f"\nstock executable: {candidate}")
            return 0
    print(f"the build finished without producing {project.name} under {build}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except subprocess.CalledProcessError as exc:
        print(f"the step failed with exit code {exc.returncode}", file=sys.stderr)
        raise SystemExit(1)
