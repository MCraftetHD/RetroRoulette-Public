#!/usr/bin/env python3
"""The launcher writes down where it died.

A segfault used to end the session with one line from the shell and nothing in
the log: ``Zeile 1: Speicherzugriffsfehler``. That is not a bug report, and the
launcher had already opened a per-session log file it could have appended to.

Two properties are checked, and the second is the one that matters:

  * the handler is installed after logging is up, and appends to the same file
    the session log uses;
  * it is async-signal-safe enough to run inside a handler -- no Qt calls, no
    allocation, no locking. A handler that calls into Qt in a crashed process
    is a handler that hangs instead of reporting.

Then the real thing is compiled and made to crash, so this is not a claim about
source text: a null dereference must produce the marker and a backtrace in the
file the handler was given.
"""

from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
MAIN = ROOT / "src" / "main.cpp"
FAILURES: list[str] = []


def check(ok: bool, what: str) -> None:
    if ok:
        print(f"ok   {what}")
    else:
        print(f"FAIL {what}")
        FAILURES.append(what)


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def function_body(text: str, signature: str) -> str:
    start = text.index(signature)
    depth = 0
    for i in range(text.index("{", start), len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i]
    raise AssertionError(f"unbalanced braces after {signature!r}")


def extract_handler() -> str:
    """The handler *verbatim* from src/main.cpp.

    An earlier version of this test carried a hand-copied copy of the handler
    and compiled that. The copy drifted from the real code exactly once already
    -- the real one had an unguarded write(2) that broke the Windows build while
    the copy compiled fine. Compiling the real text is the only version of this
    test that cannot lie.
    """
    text = MAIN.read_text(encoding="utf-8")
    start = text.index("void reproduceSignal(int signum)")
    depth = 0
    for i in range(text.index("{", start), len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise AssertionError("unbalanced braces in reproduceSignal")


def compile_and_crash() -> None:
    compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        print("skip (no C++ compiler)")
        return
    handler = extract_handler()
    prologue = """#include <csignal>
#include <cstdio>
#include <algorithm>
#include <cstddef>
#ifdef __unix__
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>
int diagnosticLogFd = -1;
#endif

"""
    epilogue = """
int main() {
#ifdef __unix__
    diagnosticLogFd = ::open(LOGPATH, O_WRONLY|O_CREAT|O_TRUNC, 0644);
#endif
    installCrashHandler();
    volatile int* p = nullptr;
    *p = 42;   /* the crash this reports on */
    return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        directory = pathlib.Path(tmp)
        log = directory / "crash.log"
        source = directory / "crash.cpp"
        source.write_text(
            prologue + handler + "\n" + extract_installer() + "\n"
            + epilogue.replace("LOGPATH", f'"{log}"'),
            encoding="utf-8")

        # The Windows path: no unistd.h, no execinfo.h, no SIGBUS.
        portable = subprocess.run([compiler, "-fsyntax-only", "-U__unix__", "-U__linux__",
                                   str(source)], capture_output=True, text=True)
        check(portable.returncode == 0,
              "the real handler compiles without POSIX symbols (Windows path)")
        if portable.returncode != 0:
            print(portable.stderr[:2000])

        binary = directory / "crash"
        build = subprocess.run([compiler, "-O1", "-rdynamic", "-o", str(binary), str(source)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            check(False, "the real handler compiles")
            print(build.stderr[:2000])
            return
        check(True, "the real handler compiles")
        run = subprocess.run([str(binary)], capture_output=True, text=True)
        check(run.returncode < 0 or run.returncode == 139,
              "the process still dies from the signal (exit status preserved)")
        report = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
        check("[crash] launcher terminated by SIGSEGV" in report,
              "the session log says which signal arrived")
        check("backtrace follows" in report and report.count("\n") > 3,
              "the session log carries a backtrace")


def extract_installer() -> str:
    text = MAIN.read_text(encoding="utf-8")
    start = text.index("void installCrashHandler()")
    depth = 0
    for i in range(text.index("{", start), len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise AssertionError("unbalanced braces in installCrashHandler")


def main() -> int:
    raw = MAIN.read_text(encoding="utf-8")
    text = strip_comments(raw)

    check("void reproduceSignal(int signum)" in text, "a crash handler exists")
    check("void installCrashHandler()" in text, "the handler is installed from one place")
    check("installCrashHandler();" in text, "main() installs the crash handler")

    # Installed only after the log exists, or the report has nowhere to go.
    log_open = text.index("diagnosticLogFile.open(")
    install_call = text.index("installCrashHandler();")
    check(log_open < install_call, "the handler is installed after the log is open")

    # Every signal that ends a session without a message is covered.
    for signal_name in ("SIGSEGV", "SIGABRT", "SIGBUS", "SIGILL", "SIGFPE"):
        check(f"std::signal({signal_name}, reproduceSignal)" in text,
              f"{signal_name} is reported")

    handler = function_body(text, "void reproduceSignal(int signum)")
    # A handler runs in a crashed process: Qt there is a hang, not a report.
    for forbidden in ("writeDiagnosticMessage", "QString", "qDebug", "QFile", "QMutex"):
        check(forbidden not in handler,
              f"the handler does not use {forbidden} (async-signal-safe)")
    check("::write(" in handler and "backtrace_symbols_fd" in handler,
          "the handler reports with write(2) and backtrace_symbols_fd(3)")
    check("diagnosticLogFd" in handler, "the handler appends to the session log")

    # This file builds on Windows too, where there is no unistd.h, no execinfo.h
    # and no SIGBUS. A POSIX call outside a guard is a build break, not a style
    # issue -- it caught this handler once already.
    # Collect every __unix__ block (there is more than one) and count only there.
    guarded = "".join(m.group(0) for m in
                      re.finditer(r"#ifdef __unix__.*?#endif", handler, re.S))
    unguarded = re.sub(r"#ifdef __unix__.*?#endif", "", handler, flags=re.S)
    for posix_only in ("::write(", "backtrace", "STDERR_FILENO"):
        check(posix_only not in unguarded,
              f"{posix_only} does not appear outside a __unix__ guard")
        if posix_only in handler:
            check(posix_only in guarded, f"{posix_only} is behind a __unix__ guard")
    check("#ifdef SIGBUS" in handler or "SIGBUS" not in handler,
          "SIGBUS is guarded inside the handler (undefined on MSVC)")
    installer = function_body(text, "void installCrashHandler()")
    check("SIGBUS" not in installer or "#ifdef SIGBUS" in installer,
          "SIGBUS is guarded in the installer")

    # The descriptor the handler writes to must be the log's own.
    check("diagnosticLogFd = diagnosticLogFile.handle();" in text,
          "the crash handler's descriptor is the session log's")

    compile_and_crash()

    if FAILURES:
        print(f"{len(FAILURES)} failure(s)")
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
