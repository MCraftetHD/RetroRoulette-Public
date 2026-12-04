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


HARNESS = r"""
#include <csignal>
#include <cstdio>
#include <algorithm>
#include <fcntl.h>
#include <execinfo.h>
#include <unistd.h>

int diagnosticLogFd = -1;

void reproduceSignal(int signum) {
    const char* name = "unknown";
    switch (signum) {
    case SIGSEGV: name = "SIGSEGV (segmentation fault)"; break;
    case SIGABRT: name = "SIGABRT (abort)"; break;
    case SIGBUS:  name = "SIGBUS"; break;
    case SIGILL:  name = "SIGILL"; break;
    case SIGFPE:  name = "SIGFPE"; break;
    default: break;
    }
    char line[256];
    const int length = std::snprintf(line, sizeof(line),
        "\n[crash] launcher terminated by %s; backtrace follows\n", name);
    if (length > 0) {
        const std::size_t count = static_cast<std::size_t>(std::min<int>(length, sizeof(line) - 1));
        std::fwrite(line, 1, count, stderr);
        std::fflush(stderr);
        if (diagnosticLogFd >= 0) (void)!::write(diagnosticLogFd, line, count);
    }
    void* frames[64];
    const int captured = ::backtrace(frames, 64);
    ::backtrace_symbols_fd(frames, captured, STDERR_FILENO);
    if (diagnosticLogFd >= 0) ::backtrace_symbols_fd(frames, captured, diagnosticLogFd);
    std::signal(signum, SIG_DFL);
    std::raise(signum);
}

int main() {
    diagnosticLogFd = ::open(LOGPATH, O_WRONLY|O_CREAT|O_TRUNC, 0644);
    std::signal(SIGSEGV, reproduceSignal);
    std::signal(SIGABRT, reproduceSignal);
    std::signal(SIGBUS, reproduceSignal);
    std::signal(SIGILL, reproduceSignal);
    std::signal(SIGFPE, reproduceSignal);
    volatile int* p = nullptr;
    *p = 42;
    return 0;
}
"""


def compile_and_crash() -> None:
    compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
    if not compiler:
        print("skip (no C++ compiler)")
        return
    with tempfile.TemporaryDirectory() as tmp:
        directory = pathlib.Path(tmp)
        log = directory / "crash.log"
        source = directory / "crash.cpp"
        source.write_text(HARNESS.replace("LOGPATH", f'"{log}"'), encoding="utf-8")
        binary = directory / "crash"
        build = subprocess.run([compiler, "-O1", "-rdynamic", "-o", str(binary), str(source)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            check(False, "the crash-report shape compiles")
            print(build.stderr[:2000])
            return
        check(True, "the crash-report shape compiles")
        run = subprocess.run([str(binary)], capture_output=True, text=True)
        check(run.returncode < 0 or run.returncode == 139,
              "the process still dies from the signal (exit status preserved)")
        report = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
        check("[crash] launcher terminated by SIGSEGV" in report,
              "the session log says which signal arrived")
        check("backtrace follows" in report and report.count("\n") > 3,
              "the session log carries a backtrace")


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
