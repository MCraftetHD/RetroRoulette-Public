#!/usr/bin/env python3
"""Contract tests for the CMake install rules that ship the console sources.

`cmake --install` is the last step of the Windows source-ZIP setup, and it runs
*after* a fully green ctest, so anything wrong here looks like a build failure
to the user. Two ways the install rules broke in the field:

  * The Genesis game trees were listed as "name:path" and split on ':' with
    `string(REPLACE ":" ";" ...)`. A Windows source path starts with a drive
    letter, so "sonicthehedgehogrecomp:E:/.../third_party/sonic1" split into
    "E" and the tail, and the install died with

        file INSTALL cannot find "E:/retro-roulette-main/E"

    The defect is reproducible on any host: an absolute Windows path already
    begins with a drive letter, and on POSIX a directory may legally be named
    "E:", so the probe gets a colon two characters into the string either way.
    Paths are written with forward slashes, because a backslash in a CMake
    string is an escape and CMake rejects "C:\\Users" outright.

  * `install(DIRECTORY "${SOME_SOURCE_DIR}/")` with an empty variable becomes
    `install(DIRECTORY "/")` and copies the filesystem root. Every install
    rule that ships a source tree must therefore check the tree exists.

So this test checks, without a compiler:

  * no install rule reconstructs a name/path pair by splitting a string (the
    drive-letter trap), and none splits on ':' at all;
  * each of the three Genesis titles installs into its own directory name;
  * an absent or empty source tree is skipped rather than failing the install.

The CMake checks are skipped when no `cmake` binary is available.
"""

from __future__ import annotations

import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
CMAKE = ROOT / "CMakeLists.txt"

FAILURES: list[str] = []
SKIPPED: list[str] = []

GENESIS_TITLES = (
    ("sonicthehedgehogrecomp", "SONIC1RECOMP_SOURCE_DIR"),
    ("sonicthehedgehog2recomp", "SONIC2RECOMP_SOURCE_DIR"),
    ("sonic3andknucklesrecomp", "SONIC3KRECOMP_SOURCE_DIR"),
)


def check(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def skip(reason: str) -> None:
    SKIPPED.append(reason)


def install_block(text: str) -> str:
    """The function that installs one Genesis game tree, plus its calls."""
    start = text.find("function(rr_install_genesis_game_tree")
    if start < 0:
        return ""
    calls = list(re.finditer(r"^rr_install_genesis_game_tree\(.*\)", text, re.MULTILINE))
    if not calls:
        return text[start:]
    return text[start:calls[-1].end()]


def test_no_name_path_splitting(text: str) -> None:
    """The drive-letter trap: a ':' inside a Windows path is not a separator."""
    for pattern, why in (
        (r'string\s*\(\s*REPLACE\s+"?:"?\s+"?;"?', "splits a string on ':'"),
        (r'string\s*\(\s*REPLACE\s+"?;"?\s+"?:"?', "joins a list with ':'"),
    ):
        for match in re.finditer(pattern, text, re.IGNORECASE):
            line = text[:match.start()].count("\n") + 1
            check(False,
                  f"CMakeLists.txt:{line} {why}; a Windows drive letter would be "
                  f"treated as a field separator")

    # A config value that is later split on ':' is the same bug one step away.
    for match in re.finditer(r'separate_arguments\s*\([^)]*SEPARATE_ARGS[^)]*\)', text):
        line = text[:match.start()].count("\n") + 1
        check(False, f"CMakeLists.txt:{line} splits on ':' via separate_arguments")


def test_genesis_titles_are_separate_arguments(text: str) -> None:
    block = install_block(text)
    if not block:
        check(False, "CMakeLists.txt: no rr_install_genesis_game_tree install helper")
        return

    for title, variable in GENESIS_TITLES:
        call = re.search(
            r"^rr_install_genesis_game_tree\(\s*" + re.escape(title) + r"\s+\"?\$\{"
            + re.escape(variable) + r"\}\"?\s*\)",
            block,
            re.MULTILINE,
        )
        check(call is not None,
              f"CMakeLists.txt: {title} is not installed from ${{{variable}}} "
              f"as two separate arguments")


def test_source_trees_are_guarded(text: str) -> None:
    """An empty *_SOURCE_DIR must not turn into install(DIRECTORY "/").

    Two acceptable guards: the source tree is required at configure time with a
    FATAL_ERROR, or the install rule checks IS_DIRECTORY and skips.
    """
    block = install_block(text)
    check("IS_DIRECTORY" in block,
          "CMakeLists.txt: the Genesis install helper does not check that the "
          "source tree exists, so an empty path would install the filesystem root")

    # Variables that a configure-time FATAL_ERROR requires to be present.
    required: set[str] = set()
    for match in re.finditer(r"message\s*\(\s*FATAL_ERROR", text):
        # Look back over the condition (or the enclosing condition block) that
        # leads to this FATAL_ERROR.
        window = text[max(0, match.start() - 4000):match.start()]
        for variable in re.findall(r"\$\{(\w+)\}", window):
            required.add(variable)

    for match in re.finditer(r'install\s*\(\s*DIRECTORY\s+"\$\{(\w+)\}/"', text):
        variable = match.group(1)
        line_no = text[:match.start()].count("\n") + 1
        if variable in required:
            continue
        if re.search(r'IS_DIRECTORY\s+"\$\{' + re.escape(variable) + r'\}"', text):
            continue
        check(False,
              f"CMakeLists.txt:{line_no} installs ${{{variable}}}/ without a "
              f"configure-time check that it exists; an empty value would install "
              f"the filesystem root")


def probe_tree(src: pathlib.Path, title: str, windows: bool | None = None) -> pathlib.Path:
    """Where the probe build puts one game tree.

    The point is the *shape* of the path a CMake variable holds, not the tree
    itself. An absolute Windows path already begins with a drive letter, so the
    colon sits two characters into the string -- which is the whole bug. A
    directory literally named "E:" cannot exist on Windows, so there we use the
    temp path as it is.
    """
    if windows is None:
        windows = os.name == "nt"
    if windows:
        return src / "retro-roulette-main" / "third_party" / title
    return src / "E:" / "retro-roulette-main" / "third_party" / title


def probe_cmake_path(path: pathlib.Path) -> str:
    """A path as CMake can read it.

    Backslashes are the problem: a Windows path in a CMake string is an escape
    sequence: a temp path under C:\\Users makes CMake stop with "Invalid
    character escape". Forward slashes are valid separators on every platform
    CMake supports.
    """
    return path.as_posix()


def old_split_source_dir(name: str, source_dir: str) -> str:
    """What the previous CMakeLists.txt computed for a "name:path" spec.

    Kept so the test can prove it still reproduces the defect instead of
    quietly asserting nothing.
    """
    pair = f"{name}:{source_dir}".replace(":", ";").split(";")
    return pair[1] if len(pair) > 1 else ""


def test_probe_reproduces_a_drive_letter_path() -> None:
    """The probe must actually carry a ':' inside the path, on any host."""
    for is_windows in (False, True):
        if is_windows:
            fake = pathlib.Path("C:/Users/Druzi/AppData/Local/Temp/tmp1/src")
        else:
            fake = pathlib.Path("/tmp/tmp1/src")

        rendered = probe_cmake_path(probe_tree(fake, "sonicthehedgehogrecomp", is_windows))
        check(":" in rendered,
              f"probe path {rendered!r} has no colon, so it does not reproduce "
              f"the drive-letter path shape the install rules must survive")

        # And the defect must still be reproducible from that path: the old
        # "name:path" split loses the tail after the drive letter.
        truncated = old_split_source_dir("sonicthehedgehogrecomp", rendered)
        check(truncated != rendered,
              f"the old name:path split still recovers {rendered!r}, so this "
              f"probe no longer reproduces the defect")

    # The failure this test exists to prevent: a Windows source path written
    # into a CMake string makes CMake stop with "Invalid character escape".
    windows_definition = (
        'set(SONIC1RECOMP_SOURCE_DIR "'
        + probe_cmake_path(probe_tree(fake, "sonicthehedgehogrecomp", True))
        + '")'
    )
    check("\\" not in windows_definition,
          "the probe writes a backslash into a CMake string, which CMake reads "
          "as an escape and rejects: " + windows_definition)


def test_cmake_installs_drive_letter_paths() -> None:
    """The real thing: the install rules run against a drive-letter path.

    Only run when cmake is present. This reproduces the Windows path shape on
    any host without needing Windows.
    """
    cmake = shutil.which("cmake")
    if cmake is None:
        skip("no cmake binary, so the install rules could not be executed")
        return

    text = CMAKE.read_text(encoding="utf-8")
    block = install_block(text)
    if not block:
        return  # already reported by the static check

    with tempfile.TemporaryDirectory() as tmp:
        src = pathlib.Path(tmp) / "src"
        src.mkdir()
        for index, (title, _variable) in enumerate(GENESIS_TITLES):
            tree = probe_tree(src, title)
            (tree / "sub").mkdir(parents=True, exist_ok=True)
            (tree / "sub" / f"{index}.txt").write_text(f"{title}\n", encoding="utf-8")

        # The third title gets an empty source dir: it must be skipped, not
        # fatally copy the filesystem root.
        definitions = "\n".join(
            f'set({variable} "{probe_cmake_path(probe_tree(src, title))}")'
            for title, variable in GENESIS_TITLES[:2]
        ) + f"\nset({GENESIS_TITLES[2][1]} \"\")"

        (src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            "project(rr_install_probe NONE)\n"
            f"{definitions}\n{block}\n",
            encoding="utf-8",
        )

        dist = pathlib.Path(tmp) / "dist"
        build = src / "build"
        configure = subprocess.run(
            [cmake, "-S", str(src), "-B", str(build)],
            capture_output=True, text=True,
        )
        if configure.returncode != 0:
            output = (configure.stderr or "") + (configure.stdout or "")
            check(False,
                  "install rules do not configure: " + output.strip()[:600])
            return

        install = subprocess.run(
            [cmake, "--install", str(build), "--prefix", str(dist)],
            capture_output=True, text=True,
        )
        check(install.returncode == 0,
              "cmake --install failed on a drive-letter source path: "
              + ((install.stderr or "") + (install.stdout or "")).strip()[:600])

        for index, (title, _variable) in enumerate(GENESIS_TITLES[:2]):
            installed = dist / "share" / "retro-roulette" / title / "sub" / f"{index}.txt"
            check(installed.is_file(),
                  f"cmake --install did not ship share/retro-roulette/{title}/sub/"
                  f"{index}.txt from a drive-letter source path")

        absent_title = GENESIS_TITLES[2][0]
        check(not (dist / "share" / "retro-roulette" / absent_title).exists(),
              f"an empty source dir still created share/retro-roulette/{absent_title}")


def main() -> int:
    text = CMAKE.read_text(encoding="utf-8")
    test_no_name_path_splitting(text)
    test_genesis_titles_are_separate_arguments(text)
    test_source_trees_are_guarded(text)
    test_probe_reproduces_a_drive_letter_path()
    test_cmake_installs_drive_letter_paths()

    if FAILURES:
        for failure in FAILURES:
            print(f"FAIL {failure}")
        print(f"install_rules_test: {len(FAILURES)} failure(s)")
        return 1
    for reason in SKIPPED:
        print(f"SKIP {reason}")
    print("install rules ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
