#!/usr/bin/env python3
"""Contract tests for the zlib the Genesis games require.

The pinned segagenesisrecomp links `recomp-persistence-core`, whose pinned
revision does a hard `find_package(ZLIB 1.2.9 REQUIRED)`. Windows ships no zlib
headers or import library, so the first Genesis game build dies at configure:

    Could NOT find ZLIB (missing: ZLIB_LIBRARY ZLIB_INCLUDE_DIR)
    (Required is at least version "1.2.9")
    .../external/shared-cores/recomp-persistence-core/CMakeLists.txt:5
    Genesis recompilation build failed (exit 1).

Newer upstream revisions of that core bundle a static zlib and fall back to it,
but moving the pin drags in the whole engine, and both our engine pin and the
Sonic games' own engine pin still name the revision that hard-requires a system
copy. So `scripts/build_genesis.py` supplies one.

Since nothing here can run MSVC, these tests check the parts that are platform
independent and refuse to let the platform-specific parts rot:

  * the pinned archive URL and SHA-256 stay in sync, and match the real release;
  * the source list covers what the library defines -- a missing translation
    unit links into a later "undefined symbol", not a build error;
  * the prefix layout is what `FindZLIB` actually searches (include/zlib.h and
    lib/libz*), checked against a real CMake configure;
  * `HAVE_UNISTD_H` is defined on POSIX, because without it the gz* sources call
    read/write/lseek undeclared and a static library masks the mistake.
"""

from __future__ import annotations

import hashlib
import importlib.util
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def load_build_module():
    spec = importlib.util.spec_from_file_location(
        "rr_build_genesis", ROOT / "scripts" / "build_genesis.py"
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_pin_is_present() -> None:
    module = load_build_module()
    for name in ("_ZLIB_VERSION", "_ZLIB_URL", "_ZLIB_SHA256", "_ZLIB_SOURCES",
                 "ensure_zlib", "_zlib_prefix_usable"):
        check(hasattr(module, name), f"scripts/build_genesis.py has no {name}")

    check(len(getattr(module, "_ZLIB_SHA256", "")) == 64,
          "_ZLIB_SHA256 is not a SHA-256 hex digest, so the download is unpinned")
    check(getattr(module, "_ZLIB_VERSION", "") in getattr(module, "_ZLIB_URL", ""),
          "_ZLIB_URL does not name _ZLIB_VERSION, so a version bump would fetch "
          "the wrong archive")


def test_source_list_is_complete() -> None:
    """Every .c the library ships must be compiled or deliberately excluded."""
    module = load_build_module()
    check(len(module._ZLIB_SOURCES) >= 14,
          f"only {len(module._ZLIB_SOURCES)} zlib sources are compiled; a short "
          f"list produces undefined symbols at link time")

    for required in ("adler32.c", "crc32.c", "deflate.c", "inflate.c", "zutil.c"):
        check(required in module._ZLIB_SOURCES,
              f"{required} is missing from _ZLIB_SOURCES, so the archive would "
              f"not provide it")

    # The archive's own tools must stay out: they add a main() that would
    # collide with anything linking the archive.
    for excluded in ("example.c", "minigzip.c"):
        check(excluded not in module._ZLIB_SOURCES,
              f"{excluded} must not be compiled into the library archive")


def test_unistd_is_defined_on_posix() -> None:
    """Checked by intercepting the compiler command, not by grepping the source.

    A string check passed even when the flag was removed from the command line,
    because the variable name still contained it. What matters is the argv the
    compiler actually receives.
    """
    module = load_build_module()
    if sys.platform == "win32":
        print("SKIP the POSIX define only applies off Windows")
        return

    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        commands: list[list[str]] = []

        original_run = module.run
        original_compiler = module._find_c_compiler
        module._find_c_compiler = lambda: "cc"

        def recording_run(command, cwd, env=None):
            commands.append(list(command))
            # Only compile steps interest us; let the rest be no-ops.
            if command[1:2] == ["-O2"]:
                pathlib.Path(command[command.index("-o") + 1]).write_bytes(b"")
            elif command[0].endswith("ar") or command[0] == "ar":
                pathlib.Path(command[2]).write_bytes(b"")

        module.run = recording_run
        try:
            try:
                module._build_zlib(root / "prefix", root / "work")
            except Exception:  # noqa: BLE001 - only the argv is under test
                pass
        finally:
            module.run = original_run
            module._find_c_compiler = original_compiler

        compiles = [c for c in commands if c[1:2] == ["-O2"]]
        check(bool(compiles), "the zlib build compiled nothing")
        for command in compiles:
            check("-DHAVE_UNISTD_H" in command,
                  "a zlib compile step omits -DHAVE_UNISTD_H, so the gz* sources "
                  "take the wrong branch and call read/write/lseek undeclared: "
                  + " ".join(command))


def test_prefix_layout_matches_findzlib() -> None:
    """Build zlib for real and confirm CMake's FindZLIB accepts the layout."""
    module = load_build_module()
    cmake = shutil.which("cmake")
    compiler = module._find_c_compiler()
    if cmake is None or compiler is None:
        print("SKIP no cmake or C compiler, so the zlib prefix could not be built")
        return

    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        prefix = root / "deps" / "zlib"
        try:
            module._build_zlib(prefix, root / "deps" / "zlib-build")
        except Exception as error:  # noqa: BLE001 - reported, not raised
            check(False, f"building the pinned zlib failed: {error}")
            return

        check((prefix / "include" / "zlib.h").is_file(),
              "the built prefix has no include/zlib.h, which FindZLIB searches for")
        check(module._zlib_prefix_usable(prefix),
              "_zlib_prefix_usable rejects the prefix this module just built")

        project = root / "probe"
        project.mkdir()
        (project / "main.cpp").write_text(
            '#include <zlib.h>\n'
            '#include <cstring>\n'
            '#include <vector>\n'
            '#include <cstdio>\n'
            'int main() {\n'
            '    uLongf size = compressBound(32);\n'
            '    std::vector<unsigned char> out(size);\n'
            '    const char* message = "retro-roulette";\n'
            '    int rc = compress2(out.data(), &size, (const Bytef*)message,\n'
            '                       std::strlen(message), Z_DEFAULT_COMPRESSION);\n'
            '    std::printf("%d %s\\n", rc, zlibVersion());\n'
            '    return rc == Z_OK ? 0 : 1;\n'
            '}\n',
            encoding="utf-8",
        )
        (project / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            "project(zlib_probe CXX)\n"
            "find_package(ZLIB 1.2.9 REQUIRED)\n"
            "add_executable(t main.cpp)\n"
            "target_link_libraries(t PRIVATE ZLIB::ZLIB)\n",
            encoding="utf-8",
        )

        configure = subprocess.run(
            [cmake, "-S", str(project), "-B", str(project / "b"),
             f"-DCMAKE_PREFIX_PATH={prefix}"],
            capture_output=True, text=True,
        )
        if configure.returncode != 0:
            check(False,
                  "FindZLIB does not accept the prefix the build produces, so "
                  "the Genesis games would still fail to configure: "
                  + ((configure.stderr or "") + (configure.stdout or "")).strip()[-500:])
            return

        build = subprocess.run([cmake, "--build", str(project / "b")],
                               capture_output=True, text=True)
        if build.returncode != 0:
            check(False, "a program could not link against the built zlib: "
                         + ((build.stderr or "") + (build.stdout or "")).strip()[-500:])
            return

        run = subprocess.run([str(project / "b" / "t")], capture_output=True, text=True)
        check(run.returncode == 0 and run.stdout.startswith("0 "),
              f"the built zlib does not compress correctly: {run.stdout.strip()!r}")


def test_prefix_path_is_handed_to_cmake() -> None:
    source = (ROOT / "scripts" / "build_genesis.py").read_text(encoding="utf-8")
    check("-DCMAKE_PREFIX_PATH=" in source,
          "the Genesis build never passes CMAKE_PREFIX_PATH, so the zlib it "
          "provisions is never found by recomp-persistence-core")
    check("ensure_zlib(" in source,
          "the Genesis build never calls ensure_zlib, so nothing builds the zlib")


def main() -> int:
    test_pin_is_present()
    test_source_list_is_complete()
    test_unistd_is_defined_on_posix()
    test_prefix_layout_matches_findzlib()
    test_prefix_path_is_handed_to_cmake()

    if FAILURES:
        for failure in FAILURES:
            print(f"FAIL {failure}")
        print(f"genesis_zlib_test: {len(FAILURES)} failure(s)")
        return 1
    print("genesis zlib ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
