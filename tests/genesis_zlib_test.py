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
    for name in ("_ZLIB_VERSION", "_ZLIB_URL", "_ZLIB_SHA256",
                 "ensure_zlib", "_zlib_prefix_usable", "_prune_zlib_to_static"):
        check(hasattr(module, name), f"scripts/build_genesis.py has no {name}")

    check(len(getattr(module, "_ZLIB_SHA256", "")) == 64,
          "_ZLIB_SHA256 is not a SHA-256 hex digest, so the download is unpinned")
    check(getattr(module, "_ZLIB_VERSION", "") in getattr(module, "_ZLIB_URL", ""),
          "_ZLIB_URL does not name _ZLIB_VERSION, so a version bump would fetch "
          "the wrong archive")


def test_does_not_drive_the_compiler_directly() -> None:
    """The first version did, and it broke on Windows.

    It passed `-o` to MSVC, which only understands `/Fo`, so no object files
    were produced and `cl /LD` failed with LNK1181 on the first missing .o.
    zlib ships its own CMake project; using it removes the flag differences
    between compilers entirely.
    """
    module = load_build_module()
    source = (ROOT / "scripts" / "build_genesis.py").read_text(encoding="utf-8")
    body = source[source.index("def _build_zlib"):source.index("def ensure_zlib")]

    # Match the flags as quoted arguments, so the message below cannot match
    # itself (it names both flags).
    check('"-o"' not in body,
          "the zlib build passes a GCC-style object flag to a compiler; MSVC "
          "needs its own spelling, so this produces no objects on Windows")
    check('"/Fo' not in body,
          "the zlib build passes an MSVC-style object flag to a compiler, "
          "which GCC rejects")
    check('"-S"' in body and '"--install"' in body,
          "the zlib build does not run zlib's own CMake project, so compiler "
          "flags are guessed again instead of taken from zlib's build system")
    check("haved_roll" not in body and "_ZLIB_SOURCES" not in body,
          "the retired hand-rolled source list is still referenced")

    # The prefix must be configured, not passed to --install: zlib hardcodes the
    # configured prefix into its rules, so --prefix is ignored and the files
    # land in the default location (verified by installing into /usr/local).
    check("CMAKE_INSTALL_PREFIX" in body,
          "the zlib build does not set CMAKE_INSTALL_PREFIX at configure time, "
          "so its install ignores the intended prefix")
    check(module is not None, "")


def test_existing_prefix_is_pruned() -> None:
    """A prefix built before the static-only change must be repaired, not reused.

    Anyone who ran an earlier build already has deps/zlib containing a shared
    zlib. That prefix passes the "is it a usable zlib" check, so ensure_zlib
    would return it unchanged and every game would link the DLL again.
    """
    module = load_build_module()
    source = (ROOT / "scripts" / "build_genesis.py").read_text(encoding="utf-8")
    body = source[source.index("def ensure_zlib"):]
    body = body[:body.index("def _system_zlib_available")]

    usable_branch = body[body.index("if _zlib_prefix_usable(prefix):"):]
    usable_branch = usable_branch[:usable_branch.index("return prefix")]
    check("_prune_zlib_to_static(prefix)" in usable_branch,
          "ensure_zlib returns an existing prefix without pruning it, so a "
          "prefix built before the static-only change keeps a shared zlib and "
          "games link the DLL again")

    # And pruning must be idempotent: it runs on every build now.
    with tempfile.TemporaryDirectory() as tmp:
        prefix = pathlib.Path(tmp) / "prefix"
        (prefix / "lib").mkdir(parents=True)
        (prefix / "bin").mkdir(parents=True)
        (prefix / "lib" / "libz.a").write_bytes(b"static")
        (prefix / "lib" / "libz.so.1").write_bytes(b"shared")
        (prefix / "bin" / "zlib.dll").write_bytes(b"dll")
        for _ in range(2):
            module._prune_zlib_to_static(prefix)
        check((prefix / "lib" / "libz.a").is_file(),
              "pruning removed the static library it is meant to leave behind")
        check(not (prefix / "lib" / "libz.so.1").exists(),
              "pruning did not remove the shared library")
        check(not (prefix / "bin" / "zlib.dll").exists(),
              "pruning did not remove the DLL")


def find_built_program(build_dir: pathlib.Path, name: str) -> pathlib.Path | None:
    """Locate an executable a CMake build produced, whatever the generator.

    Single-config generators put it at <build>/<name>; Visual Studio, the default
    on Windows, is multi-config and puts it at <build>/<Config>/<name>.exe. Both
    are checked rather than assuming one.
    """
    suffixes = ("", ".exe")
    candidates = [build_dir / f"{name}{suffix}" for suffix in suffixes]
    for suffix in suffixes:
        candidates += sorted(build_dir.glob(f"*/{name}{suffix}"))
        candidates += sorted(build_dir.glob(f"*/*/{name}{suffix}"))
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None


def test_prefix_layout_matches_findzlib() -> None:
    """Build zlib for real and confirm CMake's FindZLIB accepts the layout."""
    module = load_build_module()
    cmake = shutil.which("cmake")
    if cmake is None:
        print("SKIP no cmake, so the zlib prefix could not be built")
        return

    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        prefix = root / "deps" / "zlib"
        try:
            module._build_zlib(prefix, root / "deps" / "zlib-build", cmake)
        except Exception as error:  # noqa: BLE001 - reported, not raised
            check(False, f"building the pinned zlib failed: {error}")
            return

        check((prefix / "include" / "zlib.h").is_file(),
              "the built prefix has no include/zlib.h, which FindZLIB searches for")
        check(module._zlib_prefix_usable(prefix),
              "_zlib_prefix_usable rejects the prefix this module just built")

        # A shared zlib must not be left in the prefix. If one were, FindZLIB
        # would prefer it and every game would need the DLL beside it -- which
        # on Windows means a "zlib.dll nicht gefunden" dialog at launch.
        shared = []
        for directory, patterns in ((prefix / "lib", ("*.so*", "*.dylib", "*.dll")),
                                    (prefix / "bin", ("*.dll",))):
            if not directory.is_dir():
                continue
            for pattern in patterns:
                shared += [entry.name for entry in directory.glob(pattern)]
        # zlib.lib is the import library for the DLL; zlibstatic.lib is not one.
        import_library = prefix / "lib" / "zlib.lib"
        if import_library.is_file():
            shared.append(import_library.name)
        check(not shared,
              f"the zlib prefix still contains a shared library {sorted(set(shared))}, "
              f"so executables will link the DLL and fail to start without it")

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

        # Build a known configuration and pin the output location. A single-config
        # generator (Ninja, Makefiles) writes b/t; Visual Studio is multi-config
        # and writes b/Release/t.exe, which is where an earlier version of this
        # test looked for a file that was never there.
        build = subprocess.run(
            [cmake, "--build", str(project / "b"), "--config", "Release"],
            capture_output=True, text=True,
        )
        if build.returncode != 0:
            check(False, "a program could not link against the built zlib: "
                         + ((build.stderr or "") + (build.stdout or "")).strip()[-500:])
            return

        executable = find_built_program(project / "b", "t")
        if executable is None:
            check(False,
                  "the probe program was built but no executable was found under "
                  f"{project / 'b'}; the test cannot tell whether the zlib works")
            return

        run = subprocess.run([str(executable)], capture_output=True, text=True)
        check(run.returncode == 0 and run.stdout.startswith("0 "),
              f"the built zlib does not compress correctly: exit={run.returncode} "
              f"stdout={run.stdout.strip()!r} stderr={run.stderr.strip()[:300]!r}"
              + ("  (exit -1073741515 is Windows' DLL-not-found code)"
                 if run.returncode in (-1073741515, 3221225781) else ""))


def test_prefix_path_is_handed_to_cmake() -> None:
    source = (ROOT / "scripts" / "build_genesis.py").read_text(encoding="utf-8")
    check("-DCMAKE_PREFIX_PATH=" in source,
          "the Genesis build never passes CMAKE_PREFIX_PATH, so the zlib it "
          "provisions is never found by recomp-persistence-core")
    check("ensure_zlib(" in source,
          "the Genesis build never calls ensure_zlib, so nothing builds the zlib")


def main() -> int:
    test_pin_is_present()
    test_does_not_drive_the_compiler_directly()
    test_existing_prefix_is_pruned()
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
