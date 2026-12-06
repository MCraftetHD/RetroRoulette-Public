#include "roulette_core.hpp"
#include "game_completion.hpp"
#include "invincibility.hpp"
#include "rewind_config.hpp"
#include "rom_catalog.hpp"
#include "rom_patch.hpp"
#include "run_history.hpp"
#include "runner_audio_patch.hpp"
#include "runner_patch_scope.hpp"
#include "runner_effects_patch.hpp"
#include "runner_rewind_patch.hpp"
#include "shared_seed.hpp"
#include "twitch_integration.hpp"
#include "viewer_effects.hpp"

#include <csignal>
#ifdef __unix__
#include <execinfo.h>
#include <unistd.h>
#endif

#include <QApplication>
#include <QAudioOutput>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QFontDatabase>
#include <QGridLayout>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPair>
#include <QStyleOptionButton>
#include <QMessageBox>
#include <QMutex>
#include <QMutexLocker>
#include <QMediaPlayer>
#include <QPlainTextEdit>
#include <QSet>
#include <QShortcut>
#include <QSizePolicy>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QStatusBar>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSpinBox>
#include <QSlider>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTabBar>
#include <QThread>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QWidgetAction>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QUrl>
#include <QWheelEvent>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMoveEvent>
#include <QScreen>
#include <QShowEvent>
#include <QTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtConcurrent>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
QMutex diagnosticLogMutex;
QFile diagnosticLogFile;
/* The descriptor the session log is open on, mirrored for the crash handler:
 * that path may not touch Qt, so it cannot ask the QFile. POSIX only -- the
 * handler writes to it with write(2). */
#ifdef __unix__
int diagnosticLogFd = -1;
#endif
bool diagnosticFileLogging = false;
bool verboseLogging = false;

void writeDiagnosticOutput(const QByteArray& bytes, const char* channel, bool errorStream = false) {
    if ((!diagnosticFileLogging && !verboseLogging) || bytes.isEmpty()) return;
    QMutexLocker locker(&diagnosticLogMutex);
    if (verboseLogging) {
        FILE* console = errorStream ? stderr : stdout;
        if (console) {
            std::fwrite(bytes.constData(), 1, static_cast<std::size_t>(bytes.size()), console);
            std::fflush(console);
        }
    }
    if (diagnosticLogFile.isOpen()) {
        QByteArray prefix("[");
        prefix += QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8();
        prefix += "] [";
        prefix += channel;
        prefix += "] ";
        diagnosticLogFile.write(prefix);
        diagnosticLogFile.write(bytes);
        if (!bytes.endsWith('\n')) diagnosticLogFile.write("\n", 1);
        diagnosticLogFile.flush();
    }
}
void writeDiagnosticMessage(const QString& message, const char* channel = "launcher", bool errorStream = false) {
    QByteArray bytes = message.toLocal8Bit();
    if (!bytes.endsWith('\n')) bytes.append('\n');
    writeDiagnosticOutput(bytes, channel, errorStream);
}

/* Timing lines are useful when diagnosing a slow launch, but they are noise in
 * a normal support log. The Advanced page owns this switch. */
bool performanceDiagnosticsEnabled() {
    return QSettings().value("diagnostics/performanceLog", true).toBool();
}

/* Freeze or thaw the whole native game process.
 *
 * The NES and Genesis runners have a TCP pause command. The SNES host and
 * gbcllr do not, and a runner whose debug bridge failed to connect has no
 * command channel either. Suspending the process is the one mechanism that
 * works for every console: it stops the guest, its audio thread and every
 * other thread it owns without needing cooperation from the engine. */
bool setNativeProcessSuspended(qint64 pid, bool suspended, QString& error) {
    if (pid <= 0) {
        error = QStringLiteral("The game process is not running.");
        return false;
    }
#ifdef Q_OS_WIN
#ifndef PROCESS_SUSPEND_RESUME
#define PROCESS_SUSPEND_RESUME 0x0800
#endif
    using NtProcessControl = LONG (NTAPI *)(HANDLE);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto control = ntdll
        ? reinterpret_cast<NtProcessControl>(
              GetProcAddress(ntdll, suspended ? "NtSuspendProcess" : "NtResumeProcess"))
        : nullptr;
    if (!control) {
        error = QStringLiteral("This Windows version does not expose process suspension.");
        return false;
    }
    HANDLE handle = OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, static_cast<DWORD>(pid));
    if (!handle) {
        error = QStringLiteral("Could not open the game process (Windows error %1).").arg(GetLastError());
        return false;
    }
    const LONG status = control(handle);
    CloseHandle(handle);
    if (status != 0) {
        error = QStringLiteral("Could not %1 the game process (NT status %2).")
                    .arg(suspended ? QStringLiteral("pause") : QStringLiteral("resume"))
                    .arg(status);
        return false;
    }
#else
    if (::kill(static_cast<pid_t>(pid), suspended ? SIGSTOP : SIGCONT) != 0) {
        error = QStringLiteral("Could not %1 the game process: %2")
                    .arg(suspended ? QStringLiteral("pause") : QStringLiteral("resume"),
                         QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
#endif
    return true;
}

void diagnosticQtMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    QByteArray bytes = qFormatLogMessage(type, context, message).toLocal8Bit();
    if (!bytes.endsWith('\n')) bytes.append('\n');
    const bool errorStream = type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg;
    writeDiagnosticOutput(bytes, "Qt", errorStream);
}
/* The two games whose stage pool is a fixed list of levels -- Super Mario World
 * and Donkey Kong Country -- have to pick from that list by difficulty as well
 * as at random: a run should open on the easy end of the list and finish on the
 * hard end, however many stages the run is given. This is that shape: the
 * difficulty a stage is asking for, plus the two divisors that turn how far a
 * candidate level sits from it into a weight.
 *
 * Falling over the target costs more than falling under it, and both tighten as
 * the run goes on. A hard level can still open a run -- which is the request
 * ("easier levels in the beginning more often") rather than a filter that would
 * make the opening five stages the same five levels every run. Measured over
 * 4000 simulated 53-stage runs against the 40-level DKC pool: the opening stage
 * averages difficulty 3.6 and is 4-or-easier in 77% of runs, the middle stage
 * averages 8.1, and a level rated 8+ still appears in the first five stages of
 * 18% of runs. RampStyle::None turns the weighting off entirely, which is the
 * flat draw these pickers used to do. */
struct LevelDifficultyRamp {
    double target = 5.5;
    double above = 1.75;
    double below = 2.75;
    bool flat = false;   // RampStyle::None: every level equally likely
};

LevelDifficultyRamp levelDifficultyRamp(qsizetype stageIndex, qsizetype stageCount,
                                        rr::RampStyle style) {
    double progress = 0.5;
    if (stageCount > 1) {
        progress = std::clamp(static_cast<double>(stageIndex) /
                                  static_cast<double>(stageCount - 1), 0.0, 1.0);
        switch (style) {
        case rr::RampStyle::Gentle: progress = progress * progress; break;
        case rr::RampStyle::Fast: progress = std::sqrt(progress); break;
        case rr::RampStyle::None: break;   // flat, decided below
        case rr::RampStyle::Steady:
        default: break;
        }
    }
    if (style == rr::RampStyle::None) {
        LevelDifficultyRamp flat;
        flat.flat = true;
        return flat;
    }
    LevelDifficultyRamp ramp;
    /* 2.5 on the first stage, not 1: the pool's easy end is five levels wide, and
     * asking for 1 made 1-1 the opening stage of 47% of runs -- "did you break
     * the randomizer". Asking for 2.5 keeps the opening easy (77% of runs open
     * on a level rated 4 or easier) and spreads it over that end. */
    ramp.target = 2.5 + 7.5 * progress;   // 2.5 on the first stage, 10 on the last
    ramp.above = 1.0 + 0.8 * progress;    // room over the target
    ramp.below = 2.0 - 0.7 * progress;    // room under it
    return ramp;
}

double levelDifficultyWeight(int difficulty, const LevelDifficultyRamp& ramp) {
    if (ramp.flat) return 1.0;
    const double d = static_cast<double>(difficulty);
    const double miss = d > ramp.target ? (d - ramp.target) / ramp.above
                      : d < ramp.target ? (ramp.target - d) / ramp.below
                                        : 0.0;
    return std::exp(-miss);
}

/* The easy end of a level pool is narrow, so the same opening stage turns up
 * often: with the curve above, 1-1 opens about three runs in ten. Two runs in a
 * row are not opened on the same level -- the pitch redraws, and the used-set the
 * pickers keep makes the second draw a different level -- and the level that was
 * used is remembered by key, so a launcher restart does not forget it. */
int avoidRepeatedOpening(int picked, const char *key, const std::function<int()>& redraw) {
    if (picked < 0) return picked;
    const QSettings settings;
    if (settings.value(QString::fromLatin1(key), -1).toInt() != picked) {
        QSettings().setValue(QString::fromLatin1(key), picked);
        return picked;
    }
    const int next = redraw();
    QSettings().setValue(QString::fromLatin1(key), next);
    return next;
}

/* One file per launch. The launcher is restarted constantly while a port is
 * being worked on, and one appended file means each run's evidence is buried
 * under the run before it -- and by whatever a long build printed. */
QString sessionLogName(const QDateTime& started) {
    return QStringLiteral("retro-roulette-%1.log")
        .arg(started.toString(QStringLiteral("yyyyMMdd-HHmmss")));
}

/* The path this session's log takes. Two launches can share a second -- the
 * native-build worker is another instance of this binary started immediately
 * after the launcher -- so a taken name gets a counter rather than sharing a
 * file between two writers. */
QString sessionLogPath(const QString& directory, const QDateTime& started) {
    const QString base = QFileInfo(sessionLogName(started)).completeBaseName();
    QString path = directory + "/" + base + ".log";
    for (int suffix = 2; QFileInfo::exists(path) && suffix < 1000; ++suffix)
        path = QStringLiteral("%1/%2-%3.log").arg(directory, base).arg(suffix);
    return path;
}

/* Keep the newest `keep` session logs, oldest first. A single appended file is
 * what this used to be, so `retro-roulette.log` counts as the oldest session of
 * all and ages out with the rest instead of sitting there forever. */
void pruneDiagnosticLogs(const QString& directory, int keep) {
    QDir dir(directory);
    QStringList sessions;
    const QStringList legacy{QStringLiteral("retro-roulette.log.1"), QStringLiteral("retro-roulette.log")};
    for (const QString& name : legacy)
        if (QFileInfo::exists(directory + "/" + name)) sessions << name;
    /* Session names sort chronologically as text, which is why the stamp leads
     * with the year. */
    sessions += dir.entryList({QStringLiteral("retro-roulette-*.log")}, QDir::Files, QDir::Name);
    while (sessions.size() > keep) QFile::remove(directory + "/" + sessions.takeFirst());
}

/* A crash has to leave evidence. The launcher is started from a terminal as
 * often as from a desktop icon, and a segfault that ends the session prints one
 * line from the shell and nothing into the log -- which is exactly how much
 * there was to go on the first time this happened. This handler writes the
 * signal and a backtrace into the session log (and stderr) before restoring the
 * default action, so the next run says where it died.
 *
 * Deliberately async-signal-safe: write(2) and backtrace_symbols_fd(3) only,
 * no Qt, no allocation, no locking. The log file is opened append-only per
 * session, so appending to its descriptor from a handler is safe enough to be
 * worth the evidence.
 */
void reproduceSignal(int signum) {
    const char* name = "unknown";
    switch (signum) {
    case SIGSEGV: name = "SIGSEGV (segmentation fault)"; break;
    case SIGABRT: name = "SIGABRT (abort)"; break;
#ifdef SIGBUS
    case SIGBUS:  name = "SIGBUS"; break;
#endif
    case SIGILL:  name = "SIGILL"; break;
    case SIGFPE:  name = "SIGFPE"; break;
    default: break;
    }
    char line[256];
    const int length = std::snprintf(line, sizeof(line),
        "\n[crash] launcher terminated by %s\n", name);
    if (length > 0) {
        const std::size_t count = static_cast<std::size_t>(std::min<int>(length, sizeof(line) - 1));
        std::fwrite(line, 1, count, stderr);
        std::fflush(stderr);
#ifdef __unix__
        if (diagnosticLogFd >= 0) (void)!::write(diagnosticLogFd, line, count);
#endif
    }
#ifdef __unix__
    /* A backtrace is POSIX-only here: execinfo.h does not exist on Windows, and
     * this file has to compile there too. The signal line above is still worth
     * having without it. */
    void* frames[64];
    const int captured = ::backtrace(frames, 64);
    const char trailer[] = "[crash] backtrace follows\n";
    std::fwrite(trailer, 1, sizeof(trailer) - 1, stderr);
    std::fflush(stderr);
    if (diagnosticLogFd >= 0) (void)!::write(diagnosticLogFd, trailer, sizeof(trailer) - 1);
    ::backtrace_symbols_fd(frames, captured, STDERR_FILENO);
    if (diagnosticLogFd >= 0) ::backtrace_symbols_fd(frames, captured, diagnosticLogFd);
#endif
    std::signal(signum, SIG_DFL);
    std::raise(signum);
}

void installCrashHandler() {
    std::signal(SIGSEGV, reproduceSignal);
    std::signal(SIGABRT, reproduceSignal);
#ifdef SIGBUS
    /* Bus error: POSIX only, and not defined by MSVC. */
    std::signal(SIGBUS, reproduceSignal);
#endif
    std::signal(SIGILL, reproduceSignal);
    std::signal(SIGFPE, reproduceSignal);
}

int diagnosticLogRetention() {
    /* RR_LOG_KEEP overrides how many sessions are kept; a value that is not a
     * number keeps the default rather than deleting more than asked. */
    bool ok = false;
    const int requested = qEnvironmentVariable("RR_LOG_KEEP").trimmed().toInt(&ok);
    if (!ok || requested < 1) return 10;
    return std::min(requested, 200);
}

void initializeDiagnosticLogging(bool enabled, bool mirrorToConsole) {
    diagnosticFileLogging = enabled;
    verboseLogging = mirrorToConsole;
    if (!diagnosticFileLogging) return;
    QString logDirectory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (logDirectory.isEmpty()) logDirectory = QCoreApplication::applicationDirPath();
    const QString overrideDirectory = qEnvironmentVariable("RR_LOG_DIR");
    if (!overrideDirectory.isEmpty()) logDirectory = overrideDirectory;
    QDir().mkpath(logDirectory);
    const QDateTime started = QDateTime::currentDateTime();
    const int keep = diagnosticLogRetention();
    /* Prune before creating this session's file, leaving room for it. */
    pruneDiagnosticLogs(logDirectory, std::max(1, keep - 1));
    const QString path = sessionLogPath(logDirectory, started);
    diagnosticLogFile.setFileName(path);
    if (diagnosticLogFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
#ifdef __unix__
        diagnosticLogFd = diagnosticLogFile.handle();
#endif
    } else {
        std::fprintf(stderr, "[Retro Roulette] Could not open log file %s: %s\n",
                     path.toLocal8Bit().constData(), diagnosticLogFile.errorString().toLocal8Bit().constData());
        std::fflush(stderr);
    }
    qInstallMessageHandler(diagnosticQtMessageHandler);
    writeDiagnosticMessage(QStringLiteral("%1; log file: %2 (one file per launch, newest %3 kept)")
        .arg(verboseLogging ? QStringLiteral("Verbose logging enabled") : QStringLiteral("Diagnostic logging enabled"),
             path)
        .arg(keep));
    /* Which build and which Qt produced this file, so a log that is sent in on
     * its own can be read without asking. */
    writeDiagnosticMessage(QStringLiteral("Session started %1; launcher %2; Qt %3")
        .arg(started.toString(Qt::ISODate), QStringLiteral(RR_VERSION), QString::fromLatin1(qVersion())));
}
QString appDataRoot() {
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(path);
    return path;
}
/* Compilation jobs for a native build.
 *
 * The NES path pinned this to "2" and the SNES helper did the same, so a
 * sixteen-core machine compiled with two jobs and a full-console rebuild took
 * as long as the slowest game. The helpers now size to the CPU as well; this is
 * the same rule, and RR_BUILD_JOBS overrides it everywhere for a box that would
 * rather not swap. Capped at 16 because past that the link step, not the
 * compile, is what dominates. */
QString nativeBuildJobs() {
    bool ok = false;
    const int requested = qEnvironmentVariable("RR_BUILD_JOBS").trimmed().toInt(&ok);
    if (ok && requested > 0) return QString::number(requested);
    const int cores = QThread::idealThreadCount();
    return QString::number(qBound(2, cores, 16));
}
QString nesrecompRoot() {
    QStringList candidates;
#ifdef RR_NESRECOMP_SOURCE_DIR
    candidates << QString::fromUtf8(RR_NESRECOMP_SOURCE_DIR);
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << appDir + "/nesrecomp";
    candidates << QDir::cleanPath(appDir + "/share/retro-roulette/nesrecomp");
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette/nesrecomp");
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/runner/cyc/project/CMakeLists.txt")) return QDir::cleanPath(candidate);
    }
    return {};
}
QString snesrecompRoot() {
    QStringList candidates;
#ifdef RR_SNESRECOMP_SOURCE_DIR
    candidates << QString::fromUtf8(RR_SNESRECOMP_SOURCE_DIR);
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << appDir + "/snesrecomp";
    candidates << QDir::cleanPath(appDir + "/share/retro-roulette/snesrecomp");
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette/snesrecomp");
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/runner/runner.cmake") &&
            QFileInfo::exists(candidate + "/tools/new_project/setup_project.sh"))
            return QDir::cleanPath(candidate);
    }
    return {};
}
QString segagenesisrecompRoot() {
    QStringList candidates;
#ifdef RR_SEGAGENESISRECOMP_SOURCE_DIR
    candidates << QString::fromUtf8(RR_SEGAGENESISRECOMP_SOURCE_DIR);
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << appDir + "/segagenesisrecomp";
    candidates << QDir::cleanPath(appDir + "/share/retro-roulette/segagenesisrecomp");
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette/segagenesisrecomp");
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/cmake/GenesisRecompRunner.cmake") &&
            QFileInfo::exists(candidate + "/external/m68k-recomp-core/CMakeLists.txt"))
            return QDir::cleanPath(candidate);
    }
    return {};
}
QString sonicRecompSourceRoot(const QString& title) {
    QString dirName;
    const char* compileTimePath = nullptr;
    if (title == QStringLiteral("Sonic the Hedgehog")) {
        dirName = QStringLiteral("sonicthehedgehogrecomp");
#ifdef RR_SONIC1RECOMP_SOURCE_DIR
        compileTimePath = RR_SONIC1RECOMP_SOURCE_DIR;
#endif
    } else if (title == QStringLiteral("Sonic the Hedgehog 2") ||
               title == QStringLiteral("Knuckles in Sonic 2")) {
        dirName = QStringLiteral("sonicthehedgehog2recomp");
#ifdef RR_SONIC2RECOMP_SOURCE_DIR
        compileTimePath = RR_SONIC2RECOMP_SOURCE_DIR;
#endif
    } else if (title == QStringLiteral("Sonic 3 & Knuckles") ||
               title == QStringLiteral("Sonic the Hedgehog 3") ||
               title == QStringLiteral("Sonic & Knuckles")) {
        dirName = QStringLiteral("sonic3andknucklesrecomp");
#ifdef RR_SONIC3KRECOMP_SOURCE_DIR
        compileTimePath = RR_SONIC3KRECOMP_SOURCE_DIR;
#endif
    } else {
        return {};
    }
    QStringList candidates;
    if (compileTimePath) candidates << QString::fromUtf8(compileTimePath);
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << appDir + "/" + dirName;
    candidates << QDir::cleanPath(appDir + "/share/retro-roulette/" + dirName);
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette/" + dirName);
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/CMakeLists.txt") &&
            QFileInfo::exists(candidate + "/recomp-ui/CMakeLists.txt"))
            return QDir::cleanPath(candidate);
    }
    return {};
}
/* The Game Boy engine, located the same way as the others: the source tree's
 * third_party checkout first, then the installed layout. The launcher does not
 * link gbcllr -- scripts/build_gb.py drives it per cartridge -- but it does need
 * to know the engine is there before it offers a build. */
QString gameboyRoot() {
    QStringList candidates;
#ifdef RR_GBCLLR_SOURCE_DIR
    candidates << QString::fromUtf8(RR_GBCLLR_SOURCE_DIR);
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << appDir + "/gbcllr";
    candidates << QDir::cleanPath(appDir + "/share/retro-roulette/gbcllr");
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette/gbcllr");
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/cmake/GBCLLRGame.cmake"))
            return QDir::cleanPath(candidate);
    }
    return {};
}
QString gameboyEngineRef() {
#ifdef RR_GBCLLR_REF
    return QStringLiteral(RR_GBCLLR_REF);
#else
    return QStringLiteral("9b106fed6022183f889e809b03bf2c0f6d462280");
#endif
}
QString segagenesisrecompRootFor(const QString& title) {
    const QString gameSource = sonicRecompSourceRoot(title);
    if (!gameSource.isEmpty()) {
        const QString pinnedEngine = QDir::cleanPath(gameSource + "/segagenesisrecomp");
        if (QFileInfo::exists(pinnedEngine + "/cmake/GenesisRecompRunner.cmake") &&
            QFileInfo::exists(pinnedEngine + "/external/m68k-recomp-core/CMakeLists.txt")) {
            return pinnedEngine;
        }
    }
    return segagenesisrecompRoot();
}
/* Every Genesis title this launcher can build, in src/rom_catalog.cpp order.
 * `patchDescription` needs them one at a time because each has its own engine
 * pin, and tests/patch_scope_test.py holds both this list and the helper's
 * GENESIS_TITLES to the catalog. */
QStringList genesisTitles() {
    return {
        QStringLiteral("Sonic the Hedgehog"),
        QStringLiteral("Knuckles in Sonic 2"),
        QStringLiteral("Sonic 3 & Knuckles"),
        QStringLiteral("Sonic the Hedgehog 3"),
    };
}

QString genesisEngineRefFor(const QString& title) {
    if (title == QStringLiteral("Sonic the Hedgehog")) {
#ifdef RR_SONIC1_ENGINE_REF
        return QStringLiteral(RR_SONIC1_ENGINE_REF);
#else
        return QStringLiteral("efd2c20fb5e2a3a10fce00906df39a25037de9d0");
#endif
    }
    if (title == QStringLiteral("Sonic the Hedgehog 2") ||
        title == QStringLiteral("Knuckles in Sonic 2")) {
#ifdef RR_SONIC2_ENGINE_REF
        return QStringLiteral(RR_SONIC2_ENGINE_REF);
#else
        return QStringLiteral("7f364512879d9a13e63c1bcc7611cf907d57e9a0");
#endif
    }
    if (title == QStringLiteral("Sonic 3 & Knuckles") ||
        title == QStringLiteral("Sonic the Hedgehog 3") ||
        title == QStringLiteral("Sonic & Knuckles")) {
#ifdef RR_SONIC3K_ENGINE_REF
        return QStringLiteral(RR_SONIC3K_ENGINE_REF);
#else
        return QStringLiteral("b82c38c2bc7c009f00587ffba82af934745ce616");
#endif
    }
#ifdef RR_SEGAGENESISRECOMP_REF
    return QStringLiteral(RR_SEGAGENESISRECOMP_REF);
#else
    return QStringLiteral("eec3e7b36af5a17d52b03c9a36b86f5bf93d026b");
#endif
}
QString supportRoot() {
    QStringList candidates;
#ifdef RR_SUPPORT_DIR
    candidates << QString::fromUtf8(RR_SUPPORT_DIR);
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << QDir::cleanPath(appDir + "/share/retro-roulette");
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette");
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/cmake/retro_roulette_runner_audio.cmake")) return QDir::cleanPath(candidate);
    }
    return {};
}
/* Game Boy builds are produced by scripts/build_gb.py, not by C++ compiled into
 * the launcher, so "which patches does this build contain" is answered by that
 * script's revision plus the engine pin it stages against. Both are part of the
 * flavour, so bumping either retires every GB build instead of launching a
 * binary built before the change. */
/* One constant out of a helper script, by name: `NAME = "value"`.
 *
 * Deliberately dumb. The alternative is importing Python from the launcher, and
 * the only thing needed here is the text of a revision, which is what decides
 * whether a build is current. */
QString helperScriptConstant(const QString& script, const QString& name, const QString& fallback) {
    QFile helper(supportRoot() + "/" + script);
    if (!helper.open(QIODevice::ReadOnly | QIODevice::Text)) return fallback;
    const QStringList lines = QString::fromUtf8(helper.readAll()).split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        if (!line.startsWith(name)) continue;
        const int open = line.indexOf(QLatin1Char('"'));
        const int close = line.lastIndexOf(QLatin1Char('"'));
        if (open >= 0 && close > open) return line.mid(open + 1, close - open - 1);
    }
    return fallback;
}

QString gameboyBuildRevision() {
    /* Two revisions, not one.
     *
     * `_GB_BUILD_REVISION` describes how scripts/build_gb.py stages a cartridge.
     * It says nothing about the engine's *own* source, which this launcher
     * rewrites at build time via scripts/gb_engine_patch.py. Leaving the patch
     * revision out was a real bug: the cheat support landed, the builds already
     * on disk had none of it, and the library showed them as current and
     * offered no UPDATE -- then the binary exited 1 with "unknown option:
     * --cheats" the moment it was launched.
     *
     * Both halves are in the identity now, so either one moving retires every
     * Game Boy build and the library shows UPDATE instead of a broken launch. */
    const QString staging = helperScriptConstant(QStringLiteral("scripts/build_gb.py"),
                                                 QStringLiteral("_GB_BUILD_REVISION"),
                                                 QStringLiteral("gbcllr-first-light-v1"));
    const QString engine = helperScriptConstant(QStringLiteral("scripts/gb_engine_patch.py"),
                                                QStringLiteral("PATCH_REVISION"),
                                                QString());
    if (engine.isEmpty()) return staging;
    return staging + QLatin1Char('+') + engine;
}
bool resetBuildDirectoryIfCMakeSourceMoved(const QString& buildDir, const QString& sourceDir,
                                           QString& error) {
    QFile cache(buildDir + "/CMakeCache.txt");
    if (!cache.exists()) return true;
    if (!cache.open(QIODevice::ReadOnly | QIODevice::Text)) {
        error = QString("Could not inspect the existing CMake cache: %1").arg(cache.errorString());
        return false;
    }
    QString cachedSource;
    while (!cache.atEnd()) {
        const QByteArray line = cache.readLine();
        constexpr char key[] = "CMAKE_HOME_DIRECTORY:INTERNAL=";
        if (line.startsWith(key)) {
            cachedSource = QString::fromLocal8Bit(line.mid(static_cast<qsizetype>(sizeof(key) - 1))).trimmed();
            break;
        }
    }
    if (cachedSource.isEmpty()) return true;
    const QString normalizedCached = QDir::cleanPath(QFileInfo(cachedSource).absoluteFilePath());
    const QString normalizedSource = QDir::cleanPath(QFileInfo(sourceDir).absoluteFilePath());
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity pathCase = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity pathCase = Qt::CaseSensitive;
#endif
    if (normalizedCached.compare(normalizedSource, pathCase) == 0) return true;
    cache.close();

    writeDiagnosticMessage(QString("Discarding stale native build cache: CMake source moved from %1 to %2")
        .arg(normalizedCached, normalizedSource), "native-build");
    if (!QDir(buildDir).removeRecursively()) {
        error = "The native build cache belongs to a different launcher location, but its build directory could not be cleared.";
        return false;
    }
    if (!QDir().mkpath(buildDir)) {
        error = "The native build directory could not be recreated after clearing its stale CMake cache.";
        return false;
    }
    return true;
}
QString qs(const std::string& value) { return QString::fromStdString(value); }
std::string ss(const QString& value) { return value.toStdString(); }
QString ghostsStageName(int index) {
    static const char* const names[] = {
        "1A", "1B", "1C", "2A", "2B", "2C", "3A", "3B", "4A", "5", "6"
    };
    return index >= 0 && index < 11
        ? QString::fromLatin1(names[index]) : QStringLiteral("unknown");
}
int ghostsStageCode(int index) {
    static constexpr int codes[] = {1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 13};
    return index >= 0 && index < 11 ? codes[index] : 1;
}
struct Zelda2StageSpec {
    const char* name;
    const char* objective;
    std::uint8_t world;
    std::uint8_t type;
    std::uint8_t palace;
    std::uint8_t room;
    std::uint8_t screen;
    std::uint8_t entrance;
    std::uint8_t overworldLoc;
    std::uint8_t gpBank;
    std::uint8_t attack;
    std::uint8_t magic;
    std::uint8_t life;
    std::uint8_t containers;
    std::uint8_t spells;     // bit 0..7 -> Shield, Jump, Life, Fairy, Fire, Reflect, Spell, Thunder
    std::uint8_t items;      // bit 7..0 -> Candle, Glove, Raft, Boots, Flute, Cross, Hammer, MagicKey
    std::uint8_t keys;
    std::uint8_t techFlags;  // $04 Upstab, $10 Downstab, $01 Thunderbird cleared
    std::uint8_t mpHp;
    rr::Zelda2ClearDetector::Objective clearObjective;
    int itemIndex;
};
const Zelda2StageSpec* zelda2StageFor(int index) {
    static constexpr Zelda2StageSpec stages[] = {
        {"West Hyrule · Forest", "Cross the forest encounter to exit", 0, 0, 0, 0x0D, 0, 0, 0xFF, 0, 2, 2, 2, 4, 0x03, 0x80, 0, 0x00, 0x7F, rr::Zelda2ClearDetector::Objective::EncounterExit, -1},
        {"Parapa Palace · Candle", "Traverse Parapa Palace & pick up the Candle", 0, 3, 0, 0x00, 0, 0, 0x34, 0, 2, 2, 2, 4, 0x03, 0x00, 2, 0x00, 0x7F, rr::Zelda2ClearDetector::Objective::ItemPickup, 0},
        {"Parapa Palace · Horsehead", "Cross the hallway & defeat Horsehead", 0, 3, 0, 0x0C, 0, 0, 0x34, 0, 3, 2, 3, 5, 0x07, 0x80, 2, 0x00, 0x9F, rr::Zelda2ClearDetector::Objective::BossDefeat, -1},
        {"Midoro Palace · Glove", "Traverse Midoro Palace & pick up the Power Glove", 0, 3, 1, 0x0E, 0, 0, 0x35, 0, 3, 3, 3, 5, 0x0F, 0x80, 3, 0x04, 0x9F, rr::Zelda2ClearDetector::Objective::ItemPickup, 1},
        {"Midoro Palace · Helmethead", "Traverse the east wing & defeat Helmethead", 0, 3, 1, 0x20, 0, 0, 0x35, 0, 4, 3, 4, 5, 0x0F, 0xC0, 3, 0x04, 0x9F, rr::Zelda2ClearDetector::Objective::BossDefeat, -1},
        {"Island Palace · Rebonack", "Cross the bridge hall & defeat Rebonack", 0, 4, 2, 0x0D, 0, 0, 0x36, 0, 4, 4, 4, 6, 0x1F, 0xE0, 3, 0x14, 0xBF, rr::Zelda2ClearDetector::Objective::BossDefeat, -1},
        {"Maze Island · Carock", "Battle through the knights & defeat Carock", 1, 4, 0, 0x1B, 0, 0, 0x34, 0, 5, 5, 5, 6, 0x3F, 0xF0, 3, 0x14, 0xBF, rr::Zelda2ClearDetector::Objective::BossDefeat, -1},
        {"East Hyrule · Bridge", "Cross the bridge encounter to exit", 2, 0, 0, 0x13, 0, 0, 0xFF, 0, 5, 5, 5, 7, 0x3F, 0xF0, 3, 0x14, 0xDF, rr::Zelda2ClearDetector::Objective::EncounterExit, -1},
        {"Ocean Palace · Flute", "Traverse Ocean Palace & pick up the Flute", 2, 3, 0, 0x2F, 3, 0, 0x34, 0, 6, 5, 6, 7, 0x7F, 0xF0, 3, 0x14, 0xDF, rr::Zelda2ClearDetector::Objective::ItemPickup, 4},
        {"Ocean Palace · Gooma", "Take the upper lift & defeat Gooma", 2, 3, 0, 0x2E, 3, 0, 0x34, 0, 6, 6, 6, 7, 0x7F, 0xFF, 4, 0x14, 0xDF, rr::Zelda2ClearDetector::Objective::BossDefeat, -1},
        {"Three-Eye Rock · Barba", "Traverse Three-Eye Rock & defeat Barba", 2, 4, 1, 0x35, 0, 0, 0x35, 0, 7, 7, 7, 8, 0xFF, 0xFF, 4, 0x14, 0xFF, rr::Zelda2ClearDetector::Objective::BossDefeat, -1},
        {"Great Palace · Thunderbird", "Defeat Thunderbird", 2, 5, 2, 0x35, 1, 0, 0x35, 1, 8, 8, 8, 8, 0xFF, 0xFF, 5, 0x14, 0xFF, rr::Zelda2ClearDetector::Objective::BossDefeat, -1},
        {"Great Palace · Dark Link", "Walk right & defeat Dark Link", 2, 5, 2, 0x36, 1, 0, 0x35, 1, 8, 8, 8, 8, 0xFF, 0xFF, 5, 0x15, 0xFF, rr::Zelda2ClearDetector::Objective::DarkLinkDefeat, -1},
    };
    return index >= 0 && index < static_cast<int>(std::size(stages)) ? &stages[index] : nullptr;
}
struct KirbyStageSpec {
    const char* name;
    const char* objective;
    int world;
    int doorIndex;
    int stageInWorld;
};
const KirbyStageSpec* kirbyStageFor(int index) {
    static constexpr KirbyStageSpec stages[] = {
        // World 1: Vegetable Valley (4 stages + Whispy Woods)
        {"1-1 · Vegetable Valley 1", "Clear the stage & reach the goal", 0, 0, 0},
        {"1-2 · Vegetable Valley 2", "Clear the stage & reach the goal", 0, 3, 1},
        {"1-3 · Vegetable Valley 3", "Clear the stage & reach the goal", 0, 4, 2},
        {"1-4 · Vegetable Valley 4", "Clear the stage & reach the goal", 0, 5, 3},
        {"1-Boss · Whispy Woods", "Defeat Whispy Woods", 0, 7, 7},
        // World 2: Ice Cream Island (5 stages + Paint Roller)
        {"2-1 · Ice Cream Island 1", "Clear the stage & reach the goal", 1, 2, 0},
        {"2-2 · Ice Cream Island 2", "Clear the stage & reach the goal", 1, 3, 1},
        {"2-3 · Ice Cream Island 3", "Clear the stage & reach the goal", 1, 5, 2},
        {"2-4 · Ice Cream Island 4", "Clear the stage & reach the goal", 1, 4, 3},
        {"2-5 · Ice Cream Island 5", "Clear the stage & reach the goal", 1, 9, 4},
        {"2-Boss · Paint Roller", "Defeat Paint Roller", 1, 10, 7},
        // World 3: Butter Building (6 stages + Mr. Shine & Mr. Bright)
        {"3-1 · Butter Building 1", "Clear the stage & reach the goal", 2, 5, 0},
        {"3-2 · Butter Building 2", "Clear the stage & reach the goal", 2, 9, 1},
        {"3-3 · Butter Building 3", "Clear the stage & reach the goal", 2, 4, 2},
        {"3-4 · Butter Building 4", "Clear the stage & reach the goal", 2, 8, 3},
        {"3-5 · Butter Building 5", "Clear the stage & reach the goal", 2, 7, 4},
        {"3-6 · Butter Building 6", "Clear the stage & reach the goal", 2, 6, 5},
        {"3-Boss · Mr. Shine & Mr. Bright", "Defeat Mr. Shine & Mr. Bright", 2, 10, 7},
        // World 4: Grape Garden (6 stages + Kracko)
        {"4-1 · Grape Garden 1", "Clear the stage & reach the goal", 3, 2, 0},
        {"4-2 · Grape Garden 2", "Clear the stage & reach the goal", 3, 3, 1},
        {"4-3 · Grape Garden 3", "Clear the stage & reach the goal", 3, 6, 2},
        {"4-4 · Grape Garden 4", "Clear the stage & reach the goal", 3, 7, 3},
        {"4-5 · Grape Garden 5", "Clear the stage & reach the goal", 3, 9, 4},
        {"4-6 · Grape Garden 6", "Clear the stage & reach the goal", 3, 10, 5},
        {"4-Boss · Kracko", "Defeat Kracko", 3, 12, 7},
        // World 5: Yogurt Yard (6 stages + Heavy Mole)
        {"5-1 · Yogurt Yard 1", "Clear the stage & reach the goal", 4, 2, 0},
        {"5-2 · Yogurt Yard 2", "Clear the stage & reach the goal", 4, 3, 1},
        {"5-3 · Yogurt Yard 3", "Clear the stage & reach the goal", 4, 4, 2},
        {"5-4 · Yogurt Yard 4", "Clear the stage & reach the goal", 4, 6, 3},
        {"5-5 · Yogurt Yard 5", "Clear the stage & reach the goal", 4, 9, 4},
        {"5-6 · Yogurt Yard 6", "Clear the stage & reach the goal", 4, 11, 5},
        {"5-Boss · Heavy Mole", "Defeat Heavy Mole", 4, 13, 7},
        // World 6: Orange Ocean (6 stages + Meta Knight)
        {"6-1 · Orange Ocean 1", "Clear the stage & reach the goal", 5, 2, 0},
        {"6-2 · Orange Ocean 2", "Clear the stage & reach the goal", 5, 3, 1},
        {"6-3 · Orange Ocean 3", "Clear the stage & reach the goal", 5, 5, 2},
        {"6-4 · Orange Ocean 4", "Clear the stage & reach the goal", 5, 8, 3},
        {"6-5 · Orange Ocean 5", "Clear the stage & reach the goal", 5, 9, 4},
        {"6-6 · Orange Ocean 6", "Clear the stage & reach the goal", 5, 12, 5},
        {"6-Boss · Meta Knight", "Defeat Meta Knight", 5, 10, 7},
        // World 7: Rainbow Resort (6 stages + King Dedede & Nightmare)
        {"7-1 · Rainbow Resort 1", "Clear the stage & reach the goal", 6, 2, 0},
        {"7-2 · Rainbow Resort 2", "Clear the stage & reach the goal", 6, 3, 1},
        {"7-3 · Rainbow Resort 3", "Clear the stage & reach the goal", 6, 5, 2},
        {"7-4 · Rainbow Resort 4", "Clear the stage & reach the goal", 6, 6, 3},
        {"7-5 · Rainbow Resort 5", "Clear the stage & reach the goal", 6, 7, 4},
        {"7-6 · Rainbow Resort 6", "Clear the stage & reach the goal", 6, 9, 5},
        {"7-Boss · Fountain of Dreams", "Defeat King Dedede & Nightmare", 6, 8, 7},
    };
    return index >= 0 && index < static_cast<int>(std::size(stages)) ? &stages[index] : nullptr;
}
struct MegaManStageSpec {
    const char* name;
    const char* objective;
};
bool isMegaManTitle(const QString& title) {
    return title == "Mega Man" || title == "Mega Man 2" || title == "Mega Man 3" ||
        title == "Mega Man 4" || title == "Mega Man 5" || title == "Mega Man 6";
}
const MegaManStageSpec* megaManStageFor(const QString& title, int index) {
    static constexpr MegaManStageSpec mm1Stages[] = {
        {"Cut Man", "Defeat Cut Man"},
        {"Ice Man", "Defeat Ice Man"},
        {"Bomb Man", "Defeat Bomb Man"},
        {"Fire Man", "Defeat Fire Man"},
        {"Elec Man", "Defeat Elec Man"},
        {"Guts Man", "Defeat Guts Man"},
        {"Wily Fortress 1", "Clear Wily Fortress Stage 1"},
        {"Wily Fortress 2", "Clear Wily Fortress Stage 2"},
        {"Wily Fortress 3", "Clear Wily Fortress Stage 3"},
        {"Wily Fortress 4", "Defeat Dr. Wily"},
    };
    static constexpr MegaManStageSpec mm2Stages[] = {
        {"Heat Man", "Defeat Heat Man"},
        {"Air Man", "Defeat Air Man"},
        {"Wood Man", "Defeat Wood Man"},
        {"Bubble Man", "Defeat Bubble Man"},
        {"Quick Man", "Defeat Quick Man"},
        {"Flash Man", "Defeat Flash Man"},
        {"Metal Man", "Defeat Metal Man"},
        {"Crash Man", "Defeat Crash Man"},
        {"Wily Castle 1", "Clear Wily Castle Stage 1"},
        {"Wily Castle 2", "Clear Wily Castle Stage 2"},
        {"Wily Castle 3", "Clear Wily Castle Stage 3"},
        {"Wily Castle 4", "Clear Wily Castle Stage 4"},
        {"Wily Castle 5", "Defeat the Wily Machine"},
        {"Wily Castle 6", "Defeat the Alien"},
    };
    static constexpr MegaManStageSpec mm3Stages[] = {
        {"Needle Man", "Defeat Needle Man"},
        {"Magnet Man", "Defeat Magnet Man"},
        {"Gemini Man", "Defeat Gemini Man"},
        {"Hard Man", "Defeat Hard Man"},
        {"Top Man", "Defeat Top Man"},
        {"Snake Man", "Defeat Snake Man"},
        {"Spark Man", "Defeat Spark Man"},
        {"Shadow Man", "Defeat Shadow Man"},
        {"Doc Robot · Spark", "Clear Doc Robot Spark Stage"},
        {"Doc Robot · Needle", "Clear Doc Robot Needle Stage"},
        {"Doc Robot · Gemini", "Clear Doc Robot Gemini Stage"},
        {"Doc Robot · Shadow", "Clear Doc Robot Shadow Stage"},
        {"Wily Castle 1", "Clear Wily Castle Stage 1"},
        {"Wily Castle 2", "Clear Wily Castle Stage 2"},
        {"Wily Castle 3", "Clear Wily Castle Stage 3"},
        {"Wily Castle 4", "Clear Wily Castle Stage 4"},
        {"Wily Castle 5", "Clear Wily Castle Stage 5"},
        {"Wily Castle 6", "Defeat Gamma"},
    };
    static constexpr MegaManStageSpec mm4Stages[] = {
        {"Bright Man", "Defeat Bright Man"},
        {"Toad Man", "Defeat Toad Man"},
        {"Drill Man", "Defeat Drill Man"},
        {"Pharaoh Man", "Defeat Pharaoh Man"},
        {"Ring Man", "Defeat Ring Man"},
        {"Dust Man", "Defeat Dust Man"},
        {"Dive Man", "Defeat Dive Man"},
        {"Skull Man", "Defeat Skull Man"},
        {"Cossack Citadel 1", "Clear Cossack Citadel Stage 1"},
        {"Cossack Citadel 2", "Clear Cossack Citadel Stage 2"},
        {"Cossack Citadel 3", "Clear Cossack Citadel Stage 3"},
        {"Cossack Citadel 4", "Defeat Dr. Cossack"},
        {"Wily Castle 1", "Clear Wily Castle Stage 1"},
        {"Wily Castle 2", "Clear Wily Castle Stage 2"},
        {"Wily Castle 3", "Clear Wily Castle Stage 3"},
        {"Wily Castle 4", "Defeat Dr. Wily"},
    };
    static constexpr MegaManStageSpec mm5Stages[] = {
        {"Gravity Man", "Defeat Gravity Man"},
        {"Wave Man", "Defeat Wave Man"},
        {"Stone Man", "Defeat Stone Man"},
        {"Gyro Man", "Defeat Gyro Man"},
        {"Star Man", "Defeat Star Man"},
        {"Charge Man", "Defeat Charge Man"},
        {"Napalm Man", "Defeat Napalm Man"},
        {"Crystal Man", "Defeat Crystal Man"},
        {"Proto Man’s Castle 1", "Clear Proto Man’s Castle Stage 1"},
        {"Proto Man’s Castle 2", "Clear Proto Man’s Castle Stage 2"},
        {"Proto Man’s Castle 3", "Clear Proto Man’s Castle Stage 3"},
        {"Proto Man’s Castle 4", "Defeat Dark Man IV"},
        {"Wily Castle 1", "Clear Wily Castle Stage 1"},
        {"Wily Castle 2", "Clear Wily Castle Stage 2"},
        {"Wily Castle 3", "Clear Wily Castle Stage 3"},
        {"Wily Castle 4", "Defeat Dr. Wily"},
    };
    static constexpr MegaManStageSpec mm6Stages[] = {
        {"Blizzard Man", "Defeat Blizzard Man"},
        {"Centaur Man", "Defeat Centaur Man"},
        {"Plant Man", "Defeat Plant Man"},
        {"Flame Man", "Defeat Flame Man"},
        {"Yamato Man", "Defeat Yamato Man"},
        {"Tomahawk Man", "Defeat Tomahawk Man"},
        {"Knight Man", "Defeat Knight Man"},
        {"Wind Man", "Defeat Wind Man"},
        {"Mr. X’s Fortress 1", "Clear Mr. X’s Fortress Stage 1"},
        {"Mr. X’s Fortress 2", "Clear Mr. X’s Fortress Stage 2"},
        {"Mr. X’s Fortress 3", "Clear Mr. X’s Fortress Stage 3"},
        {"Mr. X’s Fortress 4", "Defeat Mr. X"},
        {"Wily Castle 1", "Clear Wily Castle Stage 1"},
        {"Wily Castle 2", "Clear Wily Castle Stage 2"},
        {"Wily Castle 3", "Clear Wily Castle Stage 3"},
        {"Wily Castle 4", "Defeat Dr. Wily"},
    };
    const MegaManStageSpec* table = nullptr;
    int count = 0;
    if (title == "Mega Man") { table = mm1Stages; count = static_cast<int>(std::size(mm1Stages)); }
    else if (title == "Mega Man 2") { table = mm2Stages; count = static_cast<int>(std::size(mm2Stages)); }
    else if (title == "Mega Man 3") { table = mm3Stages; count = static_cast<int>(std::size(mm3Stages)); }
    else if (title == "Mega Man 4") { table = mm4Stages; count = static_cast<int>(std::size(mm4Stages)); }
    else if (title == "Mega Man 5") { table = mm5Stages; count = static_cast<int>(std::size(mm5Stages)); }
    else if (title == "Mega Man 6") { table = mm6Stages; count = static_cast<int>(std::size(mm6Stages)); }
    return (table && index >= 0 && index < count) ? &table[index] : nullptr;
}
QString punchOutOpponentName(int index) {
    static const char* const opponents[] = {
        "Glass Joe (Minor #3)",
        "Von Kaiser (Minor #2)",
        "Piston Honda 1 (Minor Champ)",
        "Don Flamenco 1 (Major #3)",
        "King Hippo (Major #2)",
        "Great Tiger (Major #1)",
        "Bald Bull 1 (Major Champ)",
        "Piston Honda 2 (World #5)",
        "Soda Popinski (World #4)",
        "Bald Bull 2 (World #3)",
        "Don Flamenco 2 (World #2)",
        "Mr. Sandman (World #1)",
        "Super Macho Man (World Champ)",
        "Mike Tyson (Dream Fight)"
    };
    return index >= 0 && index < static_cast<int>(std::size(opponents))
        ? QString::fromLatin1(opponents[index]) : QStringLiteral("Bout %1").arg(index + 1);
}
QString ninjaGaidenStageName(int index) {
    static const char* const stages[] = {
        "Act 1-1", "Act 1-2 (Boss: Barbarian)",
        "Act 2-1", "Act 2-2", "Act 2-3 (Boss: Bomberhead)",
        "Act 3-1", "Act 3-2", "Act 3-3", "Act 3-4 (Boss: Basquer)",
        "Act 4-1", "Act 4-2", "Act 4-3", "Act 4-4 (Boss: Kelbeross)",
        "Act 5-1", "Act 5-2", "Act 5-3", "Act 5-4 (Boss: Bloody Malth)",
        "Act 6-1", "Act 6-2", "Act 6-3", "Act 6-4", "Act 6-5 (Final Boss)"
    };
    return index >= 0 && index < static_cast<int>(std::size(stages))
        ? QString::fromLatin1(stages[index]) : QStringLiteral("Stage %1").arg(index + 1);
}
QString tmnt4StageName(int index) {
    static const char* const stages[] = {
        "Big Apple, 3 A.M.",
        "Alleycat Blues",
        "Sewer Surfin'",
        "Technodrome: Let's Kick Shell!",
        "Prehistoric Turtlesaurus",
        "Skull and Crossbones",
        "Bury My Shell at Wounded Knee",
        "Neon Night-Riders",
        "Starbase: Where No Turtle Has Gone Before",
        "Technodrome: The Final Shell Shock"
    };
    return index >= 0 && index < static_cast<int>(std::size(stages))
        ? QString::fromLatin1(stages[index]) : QStringLiteral("Scene %1").arg(index + 1);
}
struct NamedSnesLevel {
    int id;
    const char* name;
    int difficulty;
};
const NamedSnesLevel* smwLevelsTable(int& countOut) {
    static const NamedSnesLevel kSmwLevels[] = {
        // Yoshi's Island
        {0x105, "Yoshi's Island 1", 2}, {0x106, "Yoshi's Island 2", 3},
        {0x103, "Yoshi's Island 3", 3}, {0x102, "Yoshi's Island 4", 4},
        {0x101, "Iggy's Castle", 5},
        // Donut Plains
        {0x015, "Donut Plains 1", 4}, {0x009, "Donut Plains 2", 5},
        {0x005, "Donut Plains 3", 5}, {0x006, "Donut Plains 4", 6},
        {0x00A, "Donut Secret 1", 5}, {0x10B, "Donut Secret 2", 6},
        {0x004, "Donut Ghost House", 4}, {0x007, "Morton's Castle", 6},
        // Vanilla Dome
        {0x11A, "Vanilla Dome 1", 5}, {0x118, "Vanilla Dome 2", 6},
        {0x10A, "Vanilla Dome 3", 6}, {0x119, "Vanilla Dome 4", 7},
        {0x107, "Vanilla Ghost House", 5}, {0x00B, "Vanilla Fortress", 7},
        {0x109, "Vanilla Secret 1", 6},
        // Twin Bridges
        {0x00C, "Butter Bridge 1", 6}, {0x00D, "Butter Bridge 2", 6},
        {0x00F, "Cheese Bridge Area", 7}, {0x011, "Soda Lake", 7},
        {0x00E, "Ludwig's Castle", 7},
        // Forest of Illusion
        {0x11E, "Forest of Illusion 1", 7}, {0x120, "Forest of Illusion 2", 7},
        {0x123, "Forest of Illusion 3", 8}, {0x11F, "Forest of Illusion 4", 8},
        {0x122, "Forest Secret Area", 7}, {0x11D, "Forest Ghost House", 6},
        {0x11B, "Red Switch Palace", 4},
        // Chocolate Island
        {0x022, "Chocolate Island 1", 8}, {0x024, "Chocolate Island 2", 8},
        {0x023, "Chocolate Island 3", 8}, {0x01D, "Chocolate Island 4", 9},
        {0x01C, "Chocolate Island 5", 9}, {0x021, "Choco-Ghost House", 7},
        {0x01B, "Chocolate Fortress", 9}, {0x117, "Chocolate Secret", 9},
        {0x01A, "Wendy's Castle", 9},
        // Valley of Bowser
        {0x116, "Valley of Bowser 1", 8}, {0x115, "Valley of Bowser 2", 9},
        {0x113, "Valley of Bowser 3", 9}, {0x10F, "Valley of Bowser 4", 9},
        {0x114, "Valley Ghost House", 8}, {0x111, "Valley Fortress", 9},
        {0x110, "Larry's Castle", 10},
        // Star World
        {0x134, "Star World 1", 7}, {0x130, "Star World 2", 7},
        {0x132, "Star World 3", 8}, {0x135, "Star World 4", 8},
        {0x136, "Star World 5", 9},
        // Special World
        {0x125, "Funky", 10}, {0x126, "Outrageous", 10}, {0x127, "Mondo", 10},
        {0x128, "Groovy", 10}, {0x12A, "Gnarly", 10}, {0x12B, "Tubular", 10},
        {0x12C, "Way Cool", 10}, {0x12D, "Awesome", 10}
    };
    countOut = static_cast<int>(std::size(kSmwLevels));
    return kSmwLevels;
}
const NamedSnesLevel* dkcLevelsTable(int& countOut) {
    static const NamedSnesLevel kDkcLevels[] = {
        // Kongo Jungle
        {0x16, "1-1 Jungle Hijinxs", 2}, {0x0C, "1-2 Ropey Rampage", 3},
        {0x01, "1-4 Reptile Rumble", 4}, {0xBF, "1-5 Coral Capers", 5},
        {0x17, "1-7 Barrel Cannon Canyon", 5}, {0xE0, "1-9 Very Gnawty's Lair", 6},
        // Monkey Mines
        {0xD9, "2-1 Winky's Walkway", 4}, {0x2E, "2-2 Mine Cart Carnage", 6},
        {0x07, "2-3 Bouncy Bonanza", 4}, {0x31, "2-4 Stop & Go Station", 5},
        {0x42, "2-7 Millstone Mayhem", 6}, {0xE1, "2-9 Necky's Nuts", 6},
        // Vine Valley
        {0xA5, "3-1 Vulture Culture", 5}, {0xA4, "3-2 Tree Top Town", 6},
        {0xD0, "3-4 Forest Frenzy", 6}, {0x43, "3-5 Temple Tempest", 7},
        {0x0D, "3-7 Orang-utan Gang", 7}, {0xDE, "3-9 Clam City", 7},
        {0xE5, "3-10 Bumble B Rumble", 7},
        // Gorilla Glacier
        {0x24, "4-1 Snow Barrel Blast", 7}, {0x6D, "4-2 Slip Slide Ride", 8},
        {0xA7, "4-3 Ice Age Alley", 8}, {0x3E, "4-4 Croctopus Chase", 8},
        {0x14, "4-6 Torchlight Trouble", 8}, {0xCE, "4-9 Rope Bridge Rumble", 8},
        {0xE2, "4-10 Really Gnawty Rampage", 8},
        // Kremkroc Industries Inc.
        {0x40, "5-1 Oil Drum Alley", 8}, {0x2F, "5-2 Trick Track Trek", 8},
        {0x18, "5-3 Elevator Antics", 8}, {0x22, "5-4 Poison Pond", 9},
        {0x27, "5-6 Mine Cart Madness", 9}, {0x41, "5-8 Blackout Basement", 9},
        {0xE3, "5-9 Boss Dumb Drum", 9},
        // Chimp Caverns
        {0x30, "6-1 Tanked Up Trouble", 9}, {0x12, "6-2 Manic Mincers", 9},
        {0x0A, "6-3 Misty Mine", 9}, {0x36, "6-5 Loopy Lights", 9},
        {0x2B, "6-7 Platform Perils", 10}, {0xE4, "6-9 Necky's Revenge", 9},
        // Gangplank Galleon
        {0x68, "7-1 Gangplank Galleon", 10}
    };
    countOut = static_cast<int>(std::size(kDkcLevels));
    return kDkcLevels;
}
const NamedSnesLevel* yiLevelsTable(int& countOut) {
    static const NamedSnesLevel kYiLevels[] = {
        // World 1
        {0x00, "1-1 Make Eggs, Throw Eggs", 1},
        {0x01, "1-2 Watch Out Below!", 2},
        {0x02, "1-3 The Cave Of Chomp Rock", 2},
        {0x03, "1-4 Burt The Bashful's Fort", 4},
        {0x04, "1-5 Hop! Hop! Donut Lifts", 3},
        {0x05, "1-6 Shy-Guys On Stilts", 3},
        {0x06, "1-7 Touch Fuzzy, Get Dizzy", 3},
        {0x07, "1-8 Salvo The Slime's Castle", 5},
        {0x08, "1-Extra Poochy Ain't Stupid", 6},
        // World 2
        {0x0C, "2-1 Visit Koopa And Para-Koopa", 3},
        {0x0D, "2-2 The Baseball Boys", 4},
        {0x0E, "2-3 What's Gusty Taste Like?", 4},
        {0x0F, "2-4 Bigger Boo's Fort", 5},
        {0x10, "2-5 Watch Out For Lakitu", 5},
        {0x11, "2-6 The Cave Of The Mystery Maze", 5},
        {0x12, "2-7 Lakitu's Wall", 5},
        {0x13, "2-8 The Potted Ghost's Castle", 6},
        {0x14, "2-Extra Hit That Switch!!", 7},
        // World 3
        {0x18, "3-1 Welcome To Monkey World!", 5},
        {0x19, "3-2 Jungle Rhythm...", 5},
        {0x1A, "3-3 Nep-Enuts' Domain", 6},
        {0x1B, "3-4 Prince Froggy's Fort", 6},
        {0x1C, "3-5 Jammin' Through The Trees", 6},
        {0x1D, "3-6 The Cave Of Harry Hedgehog", 6},
        {0x1E, "3-7 Monkeys' Favorite Lake", 7},
        {0x1F, "3-8 Naval Piranha's Castle", 7},
        {0x20, "3-Extra More Monkey Madness", 8},
        // World 4
        {0x24, "4-1 GO! GO! MARIO!!", 6},
        {0x25, "4-2 The Cave Of The Lakitus", 7},
        {0x26, "4-3 Don't Look Back!", 7},
        {0x27, "4-4 Marching Milde's Fort", 7},
        {0x28, "4-5 Chomp Rock Zone", 7},
        {0x29, "4-6 Lake Shore Paradise", 7},
        {0x2A, "4-7 Ride Like The Wind", 8},
        {0x2B, "4-8 Hookbill The Koopa's Castle", 8},
        {0x2C, "4-Extra The Impossible? Maze", 9},
        // World 5
        {0x30, "5-1 BLIZZARD!!!", 7},
        {0x31, "5-2 Ride The Ski Lifts", 8},
        {0x32, "5-3 Danger - Icy Conditions Ahead", 8},
        {0x33, "5-4 Sluggy The Unshaven's Fort", 8},
        {0x34, "5-5 Goonie Rides!", 8},
        {0x35, "5-6 Welcome To Cloud World", 8},
        {0x36, "5-7 Shifting Platforms Ahead", 9},
        {0x37, "5-8 Raphael The Raven's Castle", 9},
        {0x38, "5-Extra Kamek's Revenge", 10},
        // World 6
        {0x3C, "6-1 Scary Skeleton Goonies!", 8},
        {0x3D, "6-2 The Cave Of The Bandits", 9},
        {0x3E, "6-3 Beware The Spinning Logs", 9},
        {0x3F, "6-4 Tap-Tap The Red Nose's Fort", 9},
        {0x40, "6-5 The Very Loooooong Cave", 9},
        {0x41, "6-6 The Deep, Underground Maze", 9},
        {0x42, "6-7 KEEP MOVING!!!!", 10},
        {0x43, "6-8 King Bowser's Castle", 10},
        {0x44, "6-Extra Castles - Masterpiece Set", 10}
    };
    countOut = static_cast<int>(std::size(kYiLevels));
    return kYiLevels;
}
QString findSnesLevelName(const NamedSnesLevel* table, int count, int id, const QString& fallbackPrefix) {
    for (int i = 0; i < count; ++i) {
        if (table[i].id == id) return QString::fromLatin1(table[i].name);
    }
    return QStringLiteral("%1 0x%2").arg(fallbackPrefix, QString::number(id, 16).toUpper());
}

struct StageTargetText {
    QString headline;
    QString detail;
};

StageTargetText formatStageTargetLabel(const rr::Game& game, const rr::Stage& stage,
                                       int resolvedSnesTarget = -1,
                                       int tetrisGoalLines = -1,
                                       int tetrisTimeLimitSeconds = -1) {
    auto wrap = [](const QString& label) -> StageTargetText {
        return {QStringLiteral("TARGET: ") + label, label};
    };
    if (game.title == "Pac-Man" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Level %1").arg(stage.gameLevel + 1));
    }
    if (game.title == "Yoshi’s Cookie" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Round %1, Stage %2")
            .arg(stage.gameLevel / 10 + 1).arg(stage.gameLevel % 10 + 1));
    }
    if (game.title == "Wario’s Woods" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Round %1 (of 104)").arg(stage.gameLevel + 1));
    }
    if (game.title == "Dr. Mario" && stage.gameLevel >= 0) {
        const int viruses = (stage.gameLevel + 1) * 4;
        const int pillSpeed = std::clamp(QSettings().value("drMario/pillSpeed", 1).toInt(), 0, 2);
        const QString speedName = pillSpeed == 0 ? QStringLiteral("LOW")
            : pillSpeed == 2 ? QStringLiteral("HI") : QStringLiteral("MED");
        return {
            QStringLiteral("TARGET: Level %1 (%2 viruses · %3 speed)").arg(stage.gameLevel).arg(viruses).arg(speedName),
            QStringLiteral("level %1 · %2").arg(stage.gameLevel).arg(speedName),
        };
    }
    if (game.title == "Super Mario Bros." && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("World %1-%2").arg(stage.gameLevel / 4 + 1).arg(stage.gameLevel % 4 + 1));
    }
    if (game.title == "Mario & Yoshi") {
        return wrap(QStringLiteral("1-Player · A-Type (Level 1)"));
    }
    if (game.title == "Mike Tyson’s Punch-Out!!" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Bout %1/14 · %2").arg(stage.gameLevel + 1).arg(punchOutOpponentName(stage.gameLevel)));
    }
    if (game.title == "Ninja Gaiden" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("%1 (%2/22)").arg(ninjaGaidenStageName(stage.gameLevel)).arg(stage.gameLevel + 1));
    }
    if (game.title == "Contra" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Stage %1/8").arg(stage.gameLevel + 1));
    }
    if (game.title == "Tetris" && stage.gameLevel >= 0) {
        const int goal = tetrisGoalLines > 0
            ? tetrisGoalLines
            : std::clamp(QSettings().value("tetris/goalLines", 10).toInt(), 1, 100);
        const int limit = tetrisTimeLimitSeconds > 0
            ? tetrisTimeLimitSeconds
            : std::clamp(QSettings().value("tetris/timeLimitSeconds", 180).toInt(), 30, 600);
        return wrap(QStringLiteral("Speed Level %1 · Clear %2 lines in %3s").arg(stage.gameLevel).arg(goal).arg(limit));
    }
    if (game.title == "Zelda II: The Adventure of Link" && stage.gameLevel >= 0) {
        if (const auto* spec = zelda2StageFor(stage.gameLevel)) {
            return wrap(QStringLiteral("%1 · %2").arg(QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
        }
        return wrap(QStringLiteral("Zelda II stage %1").arg(stage.gameLevel + 1));
    }
    if (game.title == "Kirby’s Adventure" && stage.gameLevel >= 0) {
        if (const auto* spec = kirbyStageFor(stage.gameLevel)) {
            return wrap(QStringLiteral("%1 · %2").arg(QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
        }
        return wrap(QStringLiteral("Kirby’s Adventure stage %1").arg(stage.gameLevel + 1));
    }
    if (isMegaManTitle(qs(game.title)) && stage.gameLevel >= 0) {
        const QString title = qs(game.title);
        if (const auto* spec = megaManStageFor(title, stage.gameLevel)) {
            return wrap(QStringLiteral("%1 · %2").arg(QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
        }
        return wrap(QStringLiteral("%1 stage %2").arg(title).arg(stage.gameLevel + 1));
    }
    if (game.title == "Donkey Kong Country") {
        if (resolvedSnesTarget >= 0) {
            int count = 0;
            const auto* table = dkcLevelsTable(count);
            return wrap(findSnesLevelName(table, count, resolvedSnesTarget, QStringLiteral("DKC Stage")));
        }
        return wrap(QStringLiteral("Weighted SNES stage (pressure %1/5)").arg(stage.pressure));
    }
    if (game.title == "Super Mario World") {
        if (resolvedSnesTarget >= 0) {
            int count = 0;
            const auto* table = smwLevelsTable(count);
            return wrap(findSnesLevelName(table, count, resolvedSnesTarget, QStringLiteral("SMW Room")));
        }
        return wrap(QStringLiteral("Weighted SNES stage (pressure %1/5)").arg(stage.pressure));
    }
    if (game.title == "Super Mario World 2: Yoshi’s Island") {
        if (resolvedSnesTarget >= 0) {
            int count = 0;
            const auto* table = yiLevelsTable(count);
            return wrap(findSnesLevelName(table, count, resolvedSnesTarget, QStringLiteral("Yoshi's Island")));
        }
        return wrap(QStringLiteral("Weighted SNES stage (pressure %1/5)").arg(stage.pressure));
    }
    if (game.title == "Teenage Mutant Ninja Turtles IV: Turtles in Time" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Scene %1/10 · %2").arg(stage.gameLevel + 1).arg(tmnt4StageName(stage.gameLevel)));
    }
    if (rr::isSuperBombermanTitle(game.title) && stage.gameLevel >= 0) {
        if (const auto* spec = rr::superBombermanStageFor(game.title, stage.gameLevel)) {
            QString label = QString::fromLatin1(spec->name);
            if (game.title == "Super Bomberman 3" &&
                QSettings().value("superBomberman3/allSubstages", false).toBool()) {
                label += QStringLiteral(" · All substages");
            }
            return wrap(label);
        }
    }
    if (game.title == "Arkanoid: Doh It Again" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Round %1/%2").arg(stage.gameLevel + 1).arg(rr::kArkanoidStageCount));
    }
    if (game.title == "Bust-A-Move" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Round %1/%2").arg(stage.gameLevel + 1).arg(rr::kBustAMoveStageCount));
    }
    if (game.title == "Contra III: The Alien Wars" && stage.gameLevel >= 0) {
        return wrap(QString::fromLatin1(rr::contra3StageName(stage.gameLevel)));
    }
    if (rr::isSnesHostedStageTitle(game.title) && stage.gameLevel >= 0) {
        if (const auto* spec = rr::snesStageFor(game.title, stage.gameLevel)) {
            return wrap(QString::fromLatin1(spec->name));
        }
    }
    if (rr::isSonicTitle(game.title) && stage.gameLevel >= 0) {
        if (const auto* spec = rr::sonicStageFor(game.title, stage.gameLevel)) {
            return wrap(QString::fromLatin1(spec->name));
        }
    }
    if (game.title == "Donkey Kong Classics" && stage.gameLevel >= 0) {
        const QString modeName = stage.gameLevel >= 2 ? QStringLiteral("Donkey Kong Jr.") : QStringLiteral("Donkey Kong");
        const QString gameType = (stage.gameLevel % 2) == 0 ? QStringLiteral("Game A") : QStringLiteral("Game B");
        return wrap(QStringLiteral("%1 · %2").arg(modeName, gameType));
    }
    if (game.title == "Metroid" && stage.gameLevel >= 0) {
        static const char* const areas[] = {"Brinstar", "Norfair", "Kraid", "Tourian", "Ridley"};
        return wrap(QStringLiteral("%1 Area").arg(QString::fromLatin1(areas[std::clamp(stage.gameLevel, 0, 4)])));
    }
    if (game.title == "Ghosts’n Goblins (USA)" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Stage %1").arg(ghostsStageName(stage.gameLevel)));
    }
    if (game.title == "Teenage Mutant Hero Turtles" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Area %1").arg(stage.gameLevel + 1));
    }
    if (game.title == "Excitebike") {
        return wrap(QStringLiteral("Selection A · Track 1"));
    }
    if (game.title == "Lemmings" && stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Level %1 (select in-game)").arg(stage.gameLevel + 1));
    }
    if (stage.gameLevel >= 0) {
        return wrap(QStringLiteral("Stage %1").arg(stage.gameLevel + 1));
    }
    return wrap(QStringLiteral("Stage 1 (Default Start)"));
}
enum class WindowPositionMemory { Off = 0, SessionOnly = 1, Persistent = 2 };

struct ConsoleWindowPlacement {
    std::optional<QPoint> pos;
    std::optional<bool> maximized;
};

struct WindowPlacementStore {
    std::optional<QPoint> mainPos;
    std::optional<QPoint> runPos;
    QHash<QString, ConsoleWindowPlacement> gamePlacements;
};

WindowPlacementStore& windowPlacementStore() {
    static WindowPlacementStore store;
    return store;
}

#ifdef Q_OS_WIN
QString normalizeConsoleWindowKey(const QString& console) {
    const QString lower = console.trimmed().toLower();
    if (lower == QLatin1String("nes") ||
        lower == QLatin1String("snes") ||
        lower == QLatin1String("genesis")) {
        return lower;
    }
    return QStringLiteral("nes");
}
#endif

WindowPositionMemory configuredWindowPositionMemory() {
    const int raw = QSettings().value("graphics/windowPositionMemory",
                                      static_cast<int>(WindowPositionMemory::Persistent)).toInt();
    return static_cast<WindowPositionMemory>(std::clamp(raw, 0, 2));
}

QPoint clampWindowPosition(const QPoint& pos, const QSize& windowSize) {
    const QList<QScreen*> screens = QGuiApplication::screens();
    if (screens.isEmpty()) return pos;
    const QSize effectiveSize(std::max(160, windowSize.width()), std::max(120, windowSize.height()));
    const QRect candidateRect(pos, effectiveSize);
    QScreen* bestScreen = nullptr;
    qint64 bestOverlap = -1;
    for (QScreen* screen : screens) {
        if (!screen) continue;
        const QRect inter = screen->availableGeometry().intersected(candidateRect);
        const qint64 area = static_cast<qint64>(inter.width()) * static_cast<qint64>(inter.height());
        if (area > bestOverlap) {
            bestOverlap = area;
            bestScreen = screen;
        }
    }
    if (!bestScreen) bestScreen = QGuiApplication::primaryScreen();
    if (!bestScreen) return pos;
    const QRect avail = bestScreen->availableGeometry();
    const int minVisibleW = std::min(160, effectiveSize.width());
    const int minVisibleH = std::min(80, effectiveSize.height());
    const int minX = avail.left() - (effectiveSize.width() - minVisibleW);
    const int maxX = avail.right() - minVisibleW + 1;
    const int minY = avail.top();
    const int maxY = avail.bottom() - minVisibleH + 1;
    return QPoint(std::clamp(pos.x(), minX, std::max(minX, maxX)),
                  std::clamp(pos.y(), minY, std::max(minY, maxY)));
}

std::optional<QPoint> loadRememberedWindowPos(const char* settingsKey, const std::optional<QPoint>& sessionPos) {
    const auto mode = configuredWindowPositionMemory();
    if (mode == WindowPositionMemory::Off) return std::nullopt;
    if (sessionPos.has_value()) return sessionPos;
    if (mode == WindowPositionMemory::Persistent) {
        const QVariant stored = QSettings().value(QStringLiteral("windows/%1").arg(QLatin1String(settingsKey)));
        if (stored.canConvert<QPoint>()) return stored.toPoint();
    }
    return std::nullopt;
}

void saveRememberedWindowPos(const char* settingsKey, std::optional<QPoint>& sessionPos, const QPoint& pos) {
    const auto mode = configuredWindowPositionMemory();
    if (mode == WindowPositionMemory::Off) return;
    sessionPos = pos;
    if (mode == WindowPositionMemory::Persistent) {
        QSettings().setValue(QStringLiteral("windows/%1").arg(QLatin1String(settingsKey)), pos);
    }
}

#ifdef Q_OS_WIN
ConsoleWindowPlacement loadRememberedConsoleWindowPlacement(const QString& console) {
    ConsoleWindowPlacement out;
    const auto mode = configuredWindowPositionMemory();
    if (mode == WindowPositionMemory::Off) return out;
    const QString key = normalizeConsoleWindowKey(console);
    out = windowPlacementStore().gamePlacements.value(key);
    if (mode == WindowPositionMemory::Persistent) {
        QSettings settings;
        if (!out.pos.has_value()) {
            const QVariant storedPos = settings.value(QStringLiteral("windows/gamePos_%1").arg(key));
            if (storedPos.canConvert<QPoint>()) out.pos = storedPos.toPoint();
        }
        if (!out.maximized.has_value()) {
            const QString maxKey = QStringLiteral("windows/gameMax_%1").arg(key);
            if (settings.contains(maxKey)) out.maximized = settings.value(maxKey).toBool();
        }
    }
    return out;
}

void saveRememberedConsoleWindowPos(const QString& console, const QPoint& pos) {
    const auto mode = configuredWindowPositionMemory();
    if (mode == WindowPositionMemory::Off) return;
    const QString key = normalizeConsoleWindowKey(console);
    windowPlacementStore().gamePlacements[key].pos = pos;
    if (mode == WindowPositionMemory::Persistent) {
        QSettings().setValue(QStringLiteral("windows/gamePos_%1").arg(key), pos);
    }
}

void saveRememberedConsoleWindowMaximized(const QString& console, bool maximized) {
    const auto mode = configuredWindowPositionMemory();
    if (mode == WindowPositionMemory::Off) return;
    const QString key = normalizeConsoleWindowKey(console);
    windowPlacementStore().gamePlacements[key].maximized = maximized;
    if (mode == WindowPositionMemory::Persistent) {
        QSettings().setValue(QStringLiteral("windows/gameMax_%1").arg(key), maximized);
    }
}
#endif

void clearRememberedWindowPositions(bool clearPersistent) {
    auto& store = windowPlacementStore();
    store.mainPos.reset();
    store.runPos.reset();
    store.gamePlacements.clear();
    if (clearPersistent) {
        QSettings settings;
        settings.remove(QStringLiteral("windows/mainPos"));
        settings.remove(QStringLiteral("windows/runPos"));
        settings.remove(QStringLiteral("windows/gamePos"));
        for (const QString& key : {QStringLiteral("nes"), QStringLiteral("snes"), QStringLiteral("genesis")}) {
            settings.remove(QStringLiteral("windows/gamePos_%1").arg(key));
            settings.remove(QStringLiteral("windows/gameMax_%1").arg(key));
        }
    }
}

#ifdef Q_OS_WIN
struct ProcessWindowSearch {
    DWORD pid = 0;
    HWND found = nullptr;
};
BOOL CALLBACK findProcessWindowProc(HWND hwnd, LPARAM lParam) {
    auto* search = reinterpret_cast<ProcessWindowSearch*>(lParam);
    DWORD windowPid = 0;
    GetWindowThreadProcessId(hwnd, &windowPid);
    if (windowPid != search->pid) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0) return TRUE;
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 100 || (rc.bottom - rc.top) < 100)
        return TRUE;
    search->found = hwnd;
    return FALSE;
}
HWND findProcessMainWindow(DWORD pid) {
    ProcessWindowSearch search{pid, nullptr};
    EnumWindows(findProcessWindowProc, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
#endif

struct RomHashes { std::uint64_t bytes; QString sha1; QString sha256; std::uint32_t crc32 = 0; };
/* Hashing is the launcher's only CPU-heavy file work and the same cartridge is
 * asked for its hashes from several places: once while loading the library,
 * again every time the table is rebuilt to match the catalog's CRC-only
 * entries, once before a native build, and once in a support report. A 4 MiB
 * SNES image is three digest passes over the whole file, so doing that work
 * twice per table refresh is visible.
 *
 * The cache is keyed by absolute path and invalidated by size plus mtime, so a
 * replaced ROM is hashed again on the next look. It is in memory only: a
 * persisted cache would let a tampered image keep its old "verified" hashes,
 * and this project's whole import story is that the bytes are checked. */
struct RomHashCacheEntry {
    qint64 size = -1;
    qint64 mtimeMs = 0;
    RomHashes hashes;
};
QMutex romHashCacheMutex;
QHash<QString, RomHashCacheEntry> romHashCache;

std::optional<RomHashes> hashRomFileUncached(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return std::nullopt;
    const auto bytes = static_cast<std::uint64_t>(file.size());
    QCryptographicHash sha1(QCryptographicHash::Sha1);
    QCryptographicHash sha256(QCryptographicHash::Sha256);
    std::uint32_t crc32 = 0;
    while (!file.atEnd()) {
        const QByteArray chunk = file.read(1024 * 1024);
        sha1.addData(chunk);
        sha256.addData(chunk);
        crc32 = rr::crc32Update(crc32,
                                reinterpret_cast<const std::uint8_t*>(chunk.constData()),
                                static_cast<std::size_t>(chunk.size()));
    }
    return RomHashes{bytes, QString::fromLatin1(sha1.result().toHex()), QString::fromLatin1(sha256.result().toHex()), crc32};
}
std::optional<RomHashes> hashRomFile(const QString& path) {
    if (path.isEmpty()) return std::nullopt;
    const QFileInfo info(path);
    if (!info.isFile()) return std::nullopt;
    const QString key = info.absoluteFilePath();
    const qint64 size = info.size();
    const qint64 mtimeMs = info.lastModified().toMSecsSinceEpoch();
    {
        QMutexLocker locker(&romHashCacheMutex);
        const auto found = romHashCache.constFind(key);
        if (found != romHashCache.constEnd() && found->size == size && found->mtimeMs == mtimeMs)
            return found->hashes;
    }
    const std::optional<RomHashes> hashes = hashRomFileUncached(path);
    if (!hashes) return std::nullopt;
    {
        QMutexLocker locker(&romHashCacheMutex);
        romHashCache.insert(key, RomHashCacheEntry{size, mtimeMs, *hashes});
    }
    return hashes;
}
/* One cartridge on its way into the library. Import runs on the thread pool,
 * so this carries everything the UI thread needs afterwards; nothing in here
 * touches widgets. */
struct RomImportOutcome {
    QString sourcePath;
    QString failure;
    QString id;
    QString destinationPath;
    RomHashes hashes{};
    const rr::SupportedRom* catalog = nullptr;
    bool ok = false;
};
RomImportOutcome importRomFile(const QString& path, const QString& romDirectory) {
    RomImportOutcome outcome;
    outcome.sourcePath = path;
    const QFileInfo source(path);
    const auto hashes = hashRomFile(path);
    if (!hashes) {
        outcome.failure = source.fileName() + ": cannot read file";
        return outcome;
    }
    const auto* catalog = rr::findSupportedRom(hashes->bytes, ss(hashes->sha1), hashes->crc32);
    if (!catalog) {
        if (hashes->bytes == 0x80000u && hashes->crc32 == 0x6382B2C5u) {
            outcome.failure = QString("%1: Sonic 1 REV01 (CRC32 6382B2C5) is not supported by SonicTheHedgehogRecomp; import Sonic & Knuckles + Sonic 1 (CRC32 E01F6ED5) instead")
                .arg(source.fileName());
        } else if (hashes->bytes == 0x100000u && hashes->crc32 == 0x24AB4C3Au) {
            outcome.failure = QString("%1: Sonic 2 REV00 (CRC32 24AB4C3A) is not supported by SonicTheHedgehog2Recomp; import Knuckles in Sonic 2 (CRC32 2AC1E7C6) instead")
                .arg(source.fileName());
        } else {
            outcome.failure = QString("%1: ROM is not in the supported hash catalog (SHA-1 %2, CRC32 %3)")
                .arg(source.fileName(), hashes->sha1,
                     QString("%1").arg(hashes->crc32, 8, 16, QChar('0')).toUpper());
        }
        return outcome;
    }
    const QString id = hashes->sha256.left(16);
    const QString destination = romDirectory + "/" + id + "." + source.suffix();
    if (source.canonicalFilePath() != QFileInfo(destination).canonicalFilePath() && !QFile::exists(destination)) {
        if (!QFile::copy(path, destination) && !QFile::exists(destination)) {
            outcome.failure = source.fileName() + ": could not copy into app data";
            return outcome;
        }
    }
    /* The bytes just written are the bytes that were hashed, so seed the cache
     * for the copy: the table refresh that follows the import would otherwise
     * read every new cartridge a second time. */
    const QFileInfo destinationInfo(destination);
    if (destinationInfo.isFile()) {
        QMutexLocker locker(&romHashCacheMutex);
        romHashCache.insert(destinationInfo.absoluteFilePath(),
            RomHashCacheEntry{destinationInfo.size(), destinationInfo.lastModified().toMSecsSinceEpoch(), *hashes});
    }
    outcome.ok = true;
    outcome.id = id;
    outcome.destinationPath = destination;
    outcome.hashes = *hashes;
    outcome.catalog = catalog;
    return outcome;
}
QString snesPatchRevision() {
#ifdef RR_SNES_PATCH_REVISION
    return QStringLiteral(RR_SNES_PATCH_REVISION);
#else
    return QStringLiteral("unknown");
#endif
}
QString genesisPatchRevision() {
#ifdef RR_GENESIS_PATCH_REVISION
    return QStringLiteral(RR_GENESIS_PATCH_REVISION);
#else
    return QStringLiteral("unknown");
#endif
}
/* ── Per-title patch scopes ────────────────────────────────────────────────
 *
 * `scripts/build_snes.py --describe` and `scripts/build_genesis.py --describe`
 * print, for every title, the patches that apply to it and a fingerprint over
 * them. This is that output, once per launcher run: the launcher needs it to
 * key build directories (so a DKC3-only fix does not move every SNES game) and
 * to name the patches behind an UPDATE.
 *
 * A failed describe is not fatal: `available` stays false and callers fall back
 * to the console-wide revision, which is exactly the old behaviour.
 * Over-invalidating is recoverable; silently launching a binary built without
 * the fix is not.
 */

/* The whole-console NES lever. Per-title NES scoping lives in
 * src/runner_patch_scope.cpp, which carries the same table and the same
 * promise; SNES and Genesis get theirs from scripts/patch_scope.py. */
inline constexpr int kNesRunnerBuildVersion = 29;

QStringList buildPatchIdentities(const rr::Game& game);
QString patchIdentitiesFor(const rr::Game& game, const QJsonObject& helperResult);

struct PatchDescription {
    //: False when the helper could not be asked or did not answer.
    bool available = false;
    //: game title -> fingerprint
    std::map<QString, QString> fingerprints;
    //: game title -> { patch name -> identity }
    std::map<QString, std::map<QString, QString>> identities;
    //: patch name -> human label
    std::map<QString, QString> labels;
};

/* A Python 3.11+ interpreter, for the `--describe` questions below. The build
 * path has its own member on MainWindow (it reports to the build log); this one
 * is deliberately quiet and file-scope, because describing patches is also
 * wanted before a build starts and outside the window. */
QString patchDescriptionPython() {
    static QString cached;
    static bool searched = false;
    if (searched) return cached;
    searched = true;
    const QStringList names{
#ifdef Q_OS_WIN
        "python.exe", "python3.exe", "python", "python3"
#else
        "python3", "python"
#endif
    };
    for (const QString& name : names) {
        const QString python = QStandardPaths::findExecutable(name);
        if (python.isEmpty()) continue;
#ifdef Q_OS_WIN
        // The Store alias is a stub that cannot run a script.
        if (python.contains(QStringLiteral("WindowsApps"), Qt::CaseInsensitive)) continue;
#endif
        QProcess probe;
        probe.start(python, {"--version"});
        if (!probe.waitForStarted(2000) || !probe.waitForFinished(5000)) {
            probe.kill();
            probe.waitForFinished();
            continue;
        }
        const QString output = QString::fromLocal8Bit(
            probe.readAllStandardOutput() + probe.readAllStandardError());
        const auto match =
            QRegularExpression(QStringLiteral("Python\\s+(\\d+)\\.(\\d+)")).match(output);
        if (!match.hasMatch()) continue;
        if (match.captured(1).toInt() > 3 ||
            (match.captured(1).toInt() == 3 && match.captured(2).toInt() >= 11)) {
            cached = QFileInfo(python).absoluteFilePath();
            break;
        }
    }
    return cached;
}

PatchDescription& patchDescription(const QString& console) {
    static std::map<QString, PatchDescription> cache;
    auto found = cache.find(console);
    if (found != cache.end()) return found->second;
    PatchDescription& description = cache[console];

    QElapsedTimer describeTimer;
    describeTimer.start();
    const QString script = supportRoot() + (console == "SNES"
        ? "/scripts/build_snes.py" : "/scripts/build_genesis.py");
    if (!QFileInfo::exists(script)) return description;

    QStringList arguments{script, "--describe"};
    if (console == "SNES") {
#ifdef RR_SNESRECOMP_REF
        arguments << "--framework-ref" << QStringLiteral(RR_SNESRECOMP_REF);
#endif
    } else {
        /* Genesis stages each title from its OWN engine pin, and that pin is
         * part of the title's fingerprint. Passing the console-wide
         * RR_SEGAGENESISRECOMP_REF here made the launcher's expectation differ
         * from every build's report, so all four Sonic titles failed to build.
         * These are the same refs the build path passes, in the same order. */
        const QStringList titles = genesisTitles();
        for (const QString& title : titles) {
            arguments << "--engine-refs"
                      << (title + QLatin1Char('=') + genesisEngineRefFor(title));
        }
    }
    /* `--describe` imports the helper and reads its own source: ~180 ms on the
     * UI thread for the two consoles, on every launch, for data that only
     * changes when the helper or patch_scope.py changes. Cache the helper's
     * own JSON under app data, keyed by the *content* of both scripts and the
     * exact arguments, so editing a patch misses the cache immediately and a
     * stale fingerprint can never make a binary look current. */
    auto readScriptBytes = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    QCryptographicHash cacheKey(QCryptographicHash::Sha256);
    cacheKey.addData("retro-roulette-patch-description-v1");
    cacheKey.addData(script.toUtf8());
    cacheKey.addData(readScriptBytes(script));
    const QString scopeScript = supportRoot() + "/scripts/patch_scope.py";
    cacheKey.addData(scopeScript.toUtf8());
    cacheKey.addData(readScriptBytes(scopeScript));
    for (const QString& argument : arguments) {
        cacheKey.addData(QByteArray(1, '\0'));
        cacheKey.addData(argument.toUtf8());
    }
    const QString cacheDirectory = appDataRoot() + "/patch-description-cache";
    const QString cachePath = cacheDirectory + "/"
        + QString::fromLatin1(cacheKey.result().toHex()) + ".json";

    QJsonObject payload;
    bool fromCache = false;
    QFile cachedFile(cachePath);
    if (cachedFile.open(QIODevice::ReadOnly)) {
        const QJsonObject cached = QJsonDocument::fromJson(cachedFile.readAll()).object();
        if (!cached.value("games").toObject().isEmpty()) {
            payload = cached;
            fromCache = true;
        }
    }
    if (!fromCache) {
        const QString python = patchDescriptionPython();
        if (python.isEmpty()) return description;
        /* This runs on the UI thread, so it must never block on a hung child.
         * A helper that does not finish in a second and a half is treated as
         * "no information" and the caller falls back to the console-wide
         * revision, which is the old behaviour. */
        QProcess process;
        process.setProcessChannelMode(QProcess::SeparateChannels);
        process.start(python, arguments);
        if (!process.waitForStarted(5000)) return description;
        if (!process.waitForFinished(1500)) {
            process.kill();
            process.waitForFinished(500);
            return description;
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
            return description;
        payload = QJsonDocument::fromJson(process.readAllStandardOutput()).object();
        if (payload.value("games").toObject().isEmpty()) return description;
        if (QDir().mkpath(cacheDirectory)) {
            QSaveFile cacheFile(cachePath);
            if (cacheFile.open(QIODevice::WriteOnly)) {
                cacheFile.write(QJsonDocument(payload).toJson(QJsonDocument::Compact));
                if (cacheFile.commit()) {
                    /* One small file per helper/scope revision; keep a handful
                     * so an edit-test-edit cycle does not accumulate them. */
                    const QFileInfoList old = QDir(cacheDirectory).entryInfoList(
                        {QStringLiteral("*.json")}, QDir::Files, QDir::Time);
                    for (int index = 8; index < old.size(); ++index)
                        QFile::remove(old.at(index).absoluteFilePath());
                }
            }
        }
    }
    const QJsonObject games = payload.value("games").toObject();
    if (games.isEmpty()) return description;
    // Copies, not two temporaries: `payload.value(...).toArray()` returns a
    // value whose iterators die at the end of the full expression.
    const QJsonArray patches = payload.value("patches").toArray();
    for (const QJsonValue& patch : patches) {
        const QJsonObject object = patch.toObject();
        description.labels[object.value("name").toString()] =
            object.value("label").toString();
    }
    for (auto game = games.begin(); game != games.end(); ++game) {
        const QJsonObject object = game.value().toObject();
        description.fingerprints[game.key()] = object.value("fingerprint").toString();
        std::map<QString, QString>& identities = description.identities[game.key()];
        const QJsonObject applied = object.value("patches").toObject();
        for (auto patch = applied.begin(); patch != applied.end(); ++patch)
            identities[patch.key()] = patch.value().toString();
    }
    description.available = !description.fingerprints.empty();
    if (performanceDiagnosticsEnabled()) {
        writeDiagnosticMessage(
            QString("Patch description (%1): %2 title(s) in %3 ms%4")
                .arg(console)
                .arg(description.fingerprints.size())
                .arg(describeTimer.elapsed())
                .arg(fromCache ? QStringLiteral(" (cached)") : QString()),
            "performance");
    }
    return description;
}

/* The identity of everything this title's native build contains.
 *
 * SNES and Genesis answer with the helper's fingerprint. NES has no patch
 * script -- its steps are C++ compiled into the launcher -- so it answers from
 * src/runner_patch_scope.cpp, which carries the same per-title table and the
 * same promise: a step scoped to one title retires that title alone. */
QString patchFingerprintFor(const rr::Game& game) {
    /* A GB build is the engine's own compilation of the cartridge; there is no
     * patch list to fingerprint. The flavour carries the identity instead. */
    if (game.console == "GB") return gameboyBuildRevision();
    if (game.console == "SNES" || game.console == "Genesis") {
        const QString console = qs(game.console);
        const PatchDescription& description = patchDescription(console);
        if (description.available) {
            const auto found = description.fingerprints.find(qs(game.title));
            if (found != description.fingerprints.end() && !found->second.isEmpty())
                return found->second;
        }
        // No description: fall back to the console-wide revision, which is
        // what keyed this build before per-title scopes existed.
        return game.console == "SNES" ? snesPatchRevision() : genesisPatchRevision();
    }
    return QString::fromStdString(
        rr::runnerPatchFingerprint(game.title, kNesRunnerBuildVersion));
}

/* Which patches moved, in words, for the UPDATE message. Empty when the reason
 * is not patch-level (a launcher update, a missing build), so callers can fall
 * back to the revision text rather than claim a patch changed when none did. */
QStringList patchRebuildReasons(const rr::Game& game) {
    if (game.console == "GB") return {};
    const QStringList recorded = buildPatchIdentities(game);
    if (recorded.isEmpty()) return {};
    QStringList reasons;
    if (game.console == "SNES" || game.console == "Genesis") {
        const QString console = qs(game.console);
        const PatchDescription& description = patchDescription(console);
        if (!description.available) return {};
        const auto found = description.identities.find(qs(game.title));
        if (found == description.identities.end()) return {};
        for (const auto& [name, identity] : found->second) {
            const QString entry = name + QStringLiteral("=") + identity;
            if (!recorded.contains(entry)) {
                const auto label = description.labels.find(name);
                reasons << (label != description.labels.end() && !label->second.isEmpty()
                                ? label->second : name);
            }
        }
        return reasons;
    }
    // NES: the recorded list is the runner's own "name=identity" pairs.
    std::vector<std::string> previous;
    for (const QString& entry : recorded) previous.push_back(entry.toStdString());
    for (const std::string& name :
         rr::runnerPatchChangedSteps(game.title,
                                     kNesRunnerBuildVersion, previous)) {
        reasons << QString::fromStdString(name);
    }
    return reasons;
}

/* What a build recorded, so the next launcher run can say what moved.
 *
 * Recorded per game rather than derived: the point is to compare against the
 * inputs of the build that *happened*, not the ones this launcher would use
 * now. An empty list means the build predates per-title scopes, which is why
 * callers treat it as "no patch-level reason available". */
QStringList buildPatchIdentities(const rr::Game& game) {
    return QString::fromStdString(game.buildPatchIdentities)
        .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

/* The identities a build just recorded, as the newline-separated string the
 * library stores. Taken from the helper's own result when it reported them --
 * that is the build that actually happened -- and otherwise from this
 * launcher's table, which is the best available answer for a helper too old to
 * report. */
QString patchIdentitiesFor(const rr::Game& game, const QJsonObject& helperResult) {
    if (game.console == "GB") return QString();
    const QJsonObject reported =
        helperResult.value("patch_identities").toObject();
    QStringList lines;
    if (!reported.isEmpty()) {
        auto names = reported.keys();
        names.sort();
        for (const QString& name : names)
            lines << name + QStringLiteral("=") + reported.value(name).toString();
        return lines.join(QStringLiteral("\n"));
    }
    if (game.console == "SNES" || game.console == "Genesis") {
        const QString console = qs(game.console);
        const PatchDescription& description = patchDescription(console);
        const auto found = description.identities.find(qs(game.title));
        if (found != description.identities.end()) {
            for (const auto& [name, identity] : found->second)
                lines << name + QStringLiteral("=") + identity;
            return lines.join(QStringLiteral("\n"));
        }
        return QString();
    }
    for (const std::string& entry :
         rr::runnerPatchIdentities(game.title, kNesRunnerBuildVersion)) {
        lines << QString::fromStdString(entry);
    }
    return lines.join(QStringLiteral("\n"));
}

QString baseBuildFlavorFor(const rr::Game& game) {
    if (game.console == "SNES") {
        // Keyed to the framework pin *and* the runtime compatibility patch that
        // scripts/build_snes.py applies on top of it. Bumping the patch
        // revision therefore retires every existing SNES build: the library
        // drops the stale executable and shows BUILD NATIVE again rather than
        // launching a binary built before the fix. Both halves also key the
        // app-data build directory, so the patched framework is regenerated in
        // a fresh tree instead of being reused.
#ifdef RR_SNESRECOMP_REF
        const QString frameworkRef = QStringLiteral(RR_SNESRECOMP_REF);
#else
        const QString frameworkRef = QStringLiteral("80a41241e39bfffd384506fbe7ca65b386e03050");
#endif
        /* Keyed to the patch fingerprint, not the console-wide revision: a fix
         * scoped to one title no longer retires the other twenty-four. The
         * fingerprint covers the framework pin, every patch that applies to
         * this title, and the revision of each, so a CORE change still moves
         * every SNES game. See scripts/patch_scope.py. */
        const QString fingerprint = patchFingerprintFor(game);
        return QStringLiteral("snesrecomp-%1-generic-frame-v1-%2")
            .arg(frameworkRef, fingerprint);
    }
    if (game.console == "Genesis") {
        const QString engineRef = genesisEngineRefFor(QString::fromStdString(game.title));
        /* Per-title fingerprint, as for SNES: a staging change for Sonic 2 no
         * longer retires Sonic 3 & Knuckles. */
        return QStringLiteral("genesisrecomp-%1-sonic-v1-%2")
            .arg(engineRef, patchFingerprintFor(game));
    }
    if (game.console == "GB") {
        /* No per-title scopes yet: every GB build is produced by the same
         * helper against the same engine pin, and the helper's revision is
         * text in one file, so one identity is enough. */
        return QStringLiteral("gbcllr-%1-%2")
            .arg(gameboyEngineRef(), gameboyBuildRevision());
    }
    /* These per-title branches predate per-title patch scopes and only name the
     * player module a title gets; `patchFingerprintFor` is what decides whether
     * a build is current. Several name titles `src/rom_catalog.cpp` does not
     * accept (Metroid, Excitebike, ...), so they can never match -- harmless,
     * and left in place rather than pruned in the same change that introduces
     * the scopes. */
    if (game.title == "Pac-Man") return QStringLiteral("pacman-autostart-v1-audio-v2-window-v1-visual-hold-v1-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Dr. Mario") return QStringLiteral("dr-mario-autostart-v1-audio-v2-window-v1-visual-hold-v1-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Super Mario Bros.") return QStringLiteral("smb-autostart-v1-world-select-v1-audio-v2-window-v1-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Excitebike") return QStringLiteral("excitebike-menu-start-v1-audio-v2-visual-hold-v1-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Donkey Kong Classics") return QStringLiteral("dk-classics-cnrom-mapper3-fix-v2-audio-v2-visual-hold-v1-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mario & Yoshi") return QStringLiteral("mario-yoshi-mode-start-v1-audio-v2-visual-hold-v1-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Ghosts’n Goblins (USA)") return QStringLiteral("gng-ram-stage-select-v2-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Metroid") return QStringLiteral("metroid-runtime-area-select-v2-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mike Tyson’s Punch-Out!!") return QStringLiteral("punchout-runtime-opponent-select-v2-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Teenage Mutant Hero Turtles") return QStringLiteral("tmht-stage-select-v1-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Zelda II: The Adventure of Link") return QStringLiteral("zelda2-stage-select-v3-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Kirby’s Adventure") return QStringLiteral("kirby-stage-select-v1-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mega Man") return QStringLiteral("megaman1-stage-select-v1-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mega Man 2") return QStringLiteral("megaman2-stage-select-v2-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mega Man 3") return QStringLiteral("megaman3-stage-select-v2-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mega Man 4") return QStringLiteral("megaman4-stage-select-v1-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mega Man 5") return QStringLiteral("megaman5-stage-select-v1-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    if (game.title == "Mega Man 6") return QStringLiteral("megaman6-stage-select-v2-audio-v2-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-stage-overlay-v1-sigpipe-v1-savestate-gate-v1");
    return QStringLiteral("runner-audio-v2-visual-hold-v1-full-pause-v1-bgpad-v1-input-passthrough-v4-rewind-tcp-v1-tetris-overlay-v1-sigpipe-v1-savestate-gate-v1");
}

/* The flavour a NES build is keyed to: the per-title NES module chain plus the
 * runner patch fingerprint from src/runner_patch_scope.cpp.
 *
 * The chain below still names the per-title player modules, because it is what
 * says "this title gets Super Mario Bros.' startup schedule". The fingerprint is
 * what moves when one of those modules changes: it covers each step's declared
 * revision and only the steps that reach this title, so a Punch-Out!! change
 * retires Punch-Out!! and leaves the other NES builds alone.
 *
 * The launcher version and the launcher's own source stay in the stamp, not the
 * flavour, so a launcher-only update does not force a re-cycle of every NES
 * game -- nativeBuildStampFor already catches a changed launcher. */
QString buildFlavorFor(const rr::Game& game) {
    const QString base = baseBuildFlavorFor(game);
    if (game.console == "SNES" || game.console == "Genesis" || game.console == "GB") return base;
    return base + QStringLiteral("-patches-") + patchFingerprintFor(game);
}
/* A native build belongs to the inputs that produced it, and the flavour alone
 * does not name all of them. `buildFlavorFor` covers the ROM-specific
 * generation choices plus the framework pin and its runtime patch revision, so
 * a patch bump retires builds; it says nothing about the rest of
 * `scripts/build_snes.py` (the hosted modules, the level tables, the analysis
 * flags) or about `scripts/build_bnes.py`, and it cannot: those change without
 * anyone remembering to bump a revision string. This digest closes that gap.
 *
 * Since per-title patch scopes, the flavour no longer carries the console-wide
 * SNES or Genesis revision -- a per-game fingerprint does, so a patch scoped to
 * one title does not retire its siblings. The digest below is unchanged and
 * still covers the whole script and the launcher version, which is why the
 * code-only page is still right: a stale binary must never launch silently.
 *
 * It is deliberately the *launcher version too*. An update that changes how a
 * game is launched without changing how it is built does not need a rebuild,
 * but the two are indistinguishable from the outside, and a stale binary that
 * silently keeps the old behaviour is the one failure this project cannot
 * afford -- the fix is then reported as "did nothing". Rebuilding once per
 * update costs a few minutes; believing a fix was applied when it was not costs
 * a whole round of reports.
 *
 * Every place that used to compare `buildFlavor` alone asks this instead. */
inline constexpr int kMaxSimultaneousBuilds = 8;

QString snesPatchVersionNumber() {
    const QString rev = snesPatchRevision();
    const auto match = QRegularExpression(QStringLiteral("(\\d+)$")).match(rev);
    if (match.hasMatch()) return match.captured(1);
    return rev;
}
QString genesisPatchVersionNumber() {
    const QString rev = genesisPatchRevision();
    const auto match = QRegularExpression(QStringLiteral("(\\d+)$")).match(rev);
    if (match.hasMatch()) return match.captured(1);
    return rev;
}
QString requiredRunnerVersionFor(const rr::Game& game) {
    if (game.console == "SNES") return QStringLiteral("v") + snesPatchVersionNumber();
    if (game.console == "Genesis") return QStringLiteral("v") + genesisPatchVersionNumber();
    if (game.console == "GB") return QStringLiteral("gb-") + gameboyBuildRevision();
    return QStringLiteral("v%1").arg(kNesRunnerBuildVersion);
}
QString requiredRunnerSummaryText() {
    return QStringLiteral("Required Runner: NES v%1 · SNES v%2 · Genesis v%3 · GB %4")
        .arg(kNesRunnerBuildVersion)
        .arg(snesPatchVersionNumber(), genesisPatchVersionNumber(), gameboyBuildRevision());
}
QString nativeBuildStampFor(const rr::Game& game) {
    QCryptographicHash digest(QCryptographicHash::Sha256);
    digest.addData(QStringLiteral(RR_VERSION).toUtf8());
    const QString script = game.console == "SNES" ? QStringLiteral("scripts/build_snes.py")
                         : game.console == "Genesis" ? QStringLiteral("scripts/build_genesis.py")
                         : game.console == "GB" ? QStringLiteral("scripts/build_gb.py")
                                                : QStringLiteral("scripts/build_bnes.py");
    QFile source(supportRoot() + "/" + script);
    if (source.open(QIODevice::ReadOnly)) digest.addData(source.readAll());
    else digest.addData("<unreadable>");
    /* A Game Boy build is the helper *and* the engine patch it applies, so the
     * stamp has to cover both. Hashing only build_gb.py meant an edit to
     * gb_engine_patch.py could leave a build looking current. */
    if (game.console == "GB") {
        QFile patchScript(supportRoot() + "/scripts/gb_engine_patch.py");
        if (patchScript.open(QIODevice::ReadOnly)) digest.addData(patchScript.readAll());
        else digest.addData("<no engine patch script>");
    }
    /* SNES, Genesis and Game Boy all embed scripts/runner_effects_console.c. It
     * is *not* part of any build script -- each one copies it into the staged
     * engine -- so without it here a change to the effect runtime would leave
     * every console build looking current and the library would offer no UPDATE.
     * That is the same trap the GB engine patch set, and it is worth paying the
     * extra read to close it for all three consoles at once. */
    if (game.console == "SNES" || game.console == "Genesis" || game.console == "GB") {
        QFile effects(supportRoot() + "/scripts/runner_effects_console.c");
        if (effects.open(QIODevice::ReadOnly)) digest.addData(effects.readAll());
        else digest.addData("<no console effects runtime>");
    }
    digest.addData(buildFlavorFor(game).toUtf8());
    return QString::fromLatin1(digest.result().toHex().left(16));
}
bool nativeBuildVersionMatches(const rr::Game& game) {
    /* SNES and Genesis: the flavour is the authority, because it carries the
     * per-title patch fingerprint. Comparing the console-wide revision here as
     * well would put the old behaviour straight back -- bumping
     * `_FRAMEWORK_PATCH_REVISION` moves every SNES title's "required version",
     * so a fix scoped to one game would still retire all twenty-five. The
     * revision stays for display and for the helper/launcher match check.
     *
     * NES keeps the numeric gate: `kNesRunnerBuildVersion` is the deliberate
     * whole-console lever, and a player-scoped step changes that title's
     * flavour without touching it. */
    /* GB joins them: the flavour carries the engine pin and the helper's
     * revision, which is the whole of what a GB build contains. */
    if (game.console == "SNES" || game.console == "Genesis" || game.console == "GB") return true;
    return game.buildVersion == ss(requiredRunnerVersionFor(game));
}
// Allow launching whenever the built runner's version and flavor match what
// Retro Roulette currently requires, even across launcher-only updates.
bool nativeBuildIsCurrent(const rr::Game& game) {
    return nativeBuildVersionMatches(game) &&
        game.buildFlavor == ss(buildFlavorFor(game));
}

/* ── Retro Roulette: what a native run actually did ────────────────────────
 * A support log for a native game is thousands of register lines, and the
 * question that decides the next move -- did the guest run its own code, stop
 * in place, or end up executing where no program lives -- is answerable from a
 * handful of them. The framework prints all of it already: a [heartbeat] window
 * every 60 fields (resume pc, NMI count, whether a handler never returned),
 * [apu_spin] when the guest polls the sound CPU without an answer, and
 * [frame-pixels] whenever a field is presented.
 *
 * This reads those lines as they arrive and writes one verdict when the run
 * ends, so neither the user nor the next person reading the log has to know how
 * to find any of it:
 *
 *   OFF THE RAILS   the guest executed from WRAM ($7E/$7F) -- recompiled code
 *                   left its own text and ran data
 *   STUCK           a handler that never returned, or no NMI delivered at all
 *   FROZEN PICTURE  the guest runs but presents the same field hash
 *   AUDIO SPINS     the picture may be fine; the sound handshake is not
 *   HEALTHY         its own code, interrupts delivered, new fields presented
 */
struct NativeRunTriage {
    int heartbeats = 0;
    int withoutNmi = 0;
    int suspended = 0;
    /* Retro Roulette: nested interrupt deliveries (0.14.98). A suspended
     * handler is interrupted by the next vblank's NMI the way the console does
     * it; TMNT IV only leaves its $008324 wait if that second delivery
     * happens, so the counts belong in the verdict. */
    int nestedDeliveries = 0;
    int nestedReturns = 0;
    int nestedDepthMax = 0;
    int apuSpins = 0;
    int framesSeen = 0;
    QSet<QString> frameHashes;
    QString lastPc;
    QString lastHandlerPc;
    QString lastMarker;
    QString lastApuPc;
    QString lastApuExpected;
    QString lastApuA;
    int lastApuASeen = -1;
    QString lastApuLast;
    QString lastApuSeenByte;
    QString lastSpcPc;
    /* The boot ROM's transfer index at the first and last spin report. A
     * counter that moves means bytes are reaching the SPC and the upload
     * is simply not finishing; a counter that never moves means the
     * handshake itself is stuck. Those are different faults. */
    QString firstSpcY;
    QString lastSpcY;
    /* Where the guest left mapped memory, and the first BRK it reached
     * afterwards. A guest executing in an unmapped bank reads open bus,
     * which is $00, which is BRK -- so the BRK is the symptom and the
     * landing site is the fault. */
    int offRailsHits = 0;
    QString offRailsAt;
    QString offRailsFrom;
    int brkCount = 0;
    QString firstBrk;
    QString offRailsPc;
    bool sawHeartbeat = false;
    bool offRails = false;

    static QString field(const QString& line, const char* name) {
        const int at = line.indexOf(QLatin1String(name));
        if (at < 0) return QString();
        const int start = at + static_cast<int>(qstrlen(name));
        int end = start;
        while (end < line.size() && line.at(end) != QLatin1Char(' ')) ++end;
        return line.mid(start, end - start);
    }
    static bool isWram(const QString& text) {
        bool ok = false;
        const uint value = text.toUInt(&ok, 16);
        return ok && value >= 0x7E0000u && value <= 0x7FFFFFu;
    }
    void noteOffRails(const QString& pc) {
        if (!offRails) offRailsPc = pc;
        offRails = true;
    }
    void feed(const QString& line) {
        if (line.contains(QStringLiteral("[heartbeat]"))) {
            sawHeartbeat = true;
            ++heartbeats;
            lastPc = field(line, " pc=$");
            lastHandlerPc = field(line, "hpc=$");
            if (field(line, "nmi=").toInt() == 0 && field(line, "nmi_en=").toInt() == 1)
                ++withoutNmi;
            nestedDeliveries += field(line, "hnested=").toInt();
            nestedReturns += field(line, "hnestret=").toInt();
            {
                const int depth = field(line, "depth=").toInt();
                if (depth > nestedDepthMax) nestedDepthMax = depth;
            }
            if (field(line, "handler=").toInt() == 1) {
                ++suspended;
                if (isWram(lastHandlerPc)) noteOffRails(lastHandlerPc);
            }
            if (isWram(lastPc)) noteOffRails(lastPc);
        } else if (line.contains(QStringLiteral("[apu_spin]")) &&
                   line.contains(QStringLiteral("expected=$"))) {
            // Only the full report carries the register set; the runner follows
            // it with "reads saw ..." lines that must not overwrite these.
            ++apuSpins;
            lastApuPc = field(line, "pc=$");
            lastApuExpected = field(line, "expected=$");
            lastApuA = field(line, "a=$");
            lastApuASeen = line.contains(QStringLiteral("a_seen="))
                               ? field(line, "a_seen=").toInt()
                               : -1;
            lastApuLast = field(line, "last=$");
            lastSpcPc = field(line, "spc_pc=$");
            lastSpcY = field(line, "spc_y=");  // printed without a $ sign
            if (firstSpcY.isEmpty()) firstSpcY = lastSpcY;
        } else if (line.contains(QStringLiteral("[off_rails] executing at $"))) {
            // "[off_rails] executing at $845406 (byte $00, sp=$1DE5) after $009F21"
            ++offRailsHits;
            if (offRailsAt.isEmpty()) {
                offRailsAt = field(line, "at $");
                offRailsFrom = field(line, "after $");
            }
        } else if (line.contains(QStringLiteral("[brk] architectural BRK at $"))) {
            ++brkCount;
            if (firstBrk.isEmpty()) firstBrk = field(line, "at $");
        } else if (line.contains(QStringLiteral("[apu_spin] reads saw $"))) {
            // "reads saw $AA x29": what the guest actually got back.
            lastApuSeenByte = field(line, "reads saw $");
        } else if (line.contains(QStringLiteral("[frame-pixels]"))) {
            ++framesSeen;
            frameHashes.insert(field(line, " hash="));
        } else if (line.contains(QStringLiteral("frame service:"))) {
            lastMarker = line;
        }
    }
    /* The IPL ROM occupies $FFC0-$FFFF. An SPC parked there has not taken the
     * kick byte the guest sent, so no sound driver of the guest's is running. */
    bool spcInIplRom() const {
        bool ok = false;
        const uint value = lastSpcPc.toUInt(&ok, 16);
        return ok && value >= 0xFFC0u;
    }
    QString verdict() const {
        if (!sawHeartbeat)
            return QStringLiteral("NO HEARTBEAT - the runner produced no field window (too short a run, or it never booted)");
        if (offRails)
            return QStringLiteral("OFF THE RAILS - the guest executed from $%1, which is WRAM, not program text")
                .arg(offRailsPc);
        if (suspended > 0 && suspended == heartbeats) {
            if (nestedDeliveries > 0)
                return QStringLiteral("STUCK - a handler never returned in %1 windows even with %2 nested delivery(ies), %3 of which returned into the older handler")
                    .arg(heartbeats).arg(nestedDeliveries).arg(nestedReturns);
            return QStringLiteral("STUCK - an interrupt handler has not returned in any of %1 windows, and no field nested into it (nmi_en was 0 while it ran)").arg(heartbeats);
        }
        if (withoutNmi == heartbeats)
            return QStringLiteral("STUCK - no NMI was delivered in any of %1 windows").arg(heartbeats);
        if (framesSeen > 20 && frameHashes.size() <= 1)
            return QStringLiteral("FROZEN PICTURE - %1 fields presented, all with the same hash").arg(framesSeen);
        if (offRailsHits > 0 || brkCount > 0) {
            /* This outranks every handshake reading: a guest executing outside
             * mapped memory is not waiting for anything, it is running
             * garbage, and the report has to say so before it says "stalled". */
            if (offRailsHits > 0)
                return QStringLiteral("GUEST WENT OFF THE RAILS - it executed at $%1 (reached from $%2) and %3 BRK(s) followed, the first at $%4; everything after that is garbage, so this, not the sound handshake, is why the picture stops")
                    .arg(offRailsAt, offRailsFrom.isEmpty() ? QStringLiteral("?") : offRailsFrom)
                    .arg(brkCount)
                    .arg(firstBrk.isEmpty() ? QStringLiteral("?") : firstBrk);
            return QStringLiteral("GUEST EXECUTED A BRK at $%1 (%2 of them) - on hardware this is off-rails execution, not a wait")
                .arg(firstBrk, QString::number(brkCount));
        }
        if (apuSpins > 0) {
            /* A is the byte `CMP $2140` actually compares; the direct-page
             * token is only what the loader keeps beside it. When A is printed,
             * say which of the two the guest is waiting for, and whether the
             * poll has already returned A (it has, and the loop still spins,
             * means the guest is not comparing A at all). */
            QString waited = lastApuExpected;
            QString waitDetail;
            if (!lastApuA.isEmpty()) {
                waited = lastApuA;
                waitDetail = QStringLiteral(" (A; the direct-page token is $%1%2)")
                                 .arg(lastApuExpected,
                                      lastApuASeen == 1 ? QStringLiteral(", already returned once")
                                                        : lastApuASeen == 0 ? QStringLiteral(", never returned") : QString());
            }
            const bool moving = !firstSpcY.isEmpty() && !lastSpcY.isEmpty()
                                && firstSpcY != lastSpcY;
            if (moving)
                return QStringLiteral("SOUND UPLOAD NOT FINISHING - the guest sits in its per-byte handshake at $%1 and the SPC's transfer index ran $%2 -> $%3, so bytes are moving, but the upload never completes; the SPC was last at $%4%5")
                    .arg(lastApuPc, firstSpcY, lastSpcY, lastSpcPc,
                         spcInIplRom() ? QStringLiteral(", still in its IPL ROM, so no driver of the guest's is running")
                                       : QString());
            if (waited.isEmpty())
                return QStringLiteral("SOUND HANDSHAKE STALLED - the guest polls the sound ports at $%1 and reads $%2; the SPC was last at $%3%4")
                    .arg(lastApuPc,
                         lastApuSeenByte.isEmpty() ? QStringLiteral("?") : lastApuSeenByte, lastSpcPc,
                         spcInIplRom() ? QStringLiteral(", still in its IPL ROM, so no driver of the guest's is running")
                                       : QString());
            return QStringLiteral("SOUND HANDSHAKE STALLED - the guest compares $%1 at $%2%3 and reads $%4; the SPC was last at $%5%6")
                .arg(waited, lastApuPc, waitDetail,
                     lastApuSeenByte.isEmpty() ? QStringLiteral("?") : lastApuSeenByte, lastSpcPc,
                     spcInIplRom() ? QStringLiteral(", still in its IPL ROM, so no driver of the guest's is running")
                                   : QString());
        }
        return QStringLiteral("HEALTHY - the guest ran its own code, took its interrupts and presented new fields");
    }
    QString summary() const {
        QStringList out;
        out << QStringLiteral("[triage] verdict: %1").arg(verdict());
        if (!sawHeartbeat) return out.join(QLatin1Char('\n'));
        out << QStringLiteral("[triage] guest: %1 windows, NMI delivered in %2, suspended handler in %3, last pc=$%4")
                   .arg(heartbeats).arg(heartbeats - withoutNmi).arg(suspended).arg(lastPc);
        if (nestedDeliveries > 0 || nestedReturns > 0 || nestedDepthMax > 0)
            out << QStringLiteral("[triage] nested: %1 delivery(ies), %2 returned into the older handler, deepest stack %3")
                       .arg(nestedDeliveries).arg(nestedReturns).arg(nestedDepthMax);
        if (!lastHandlerPc.isEmpty() && suspended > 0)
            out << QStringLiteral("[triage] handler: still at pc=$%1 after %2 windows").arg(lastHandlerPc).arg(suspended);
        if (offRailsHits > 0)
            out << QStringLiteral("[triage] off the rails: executed at $%1, reached from $%2, %3 report(s)")
                       .arg(offRailsAt, offRailsFrom.isEmpty() ? QStringLiteral("?") : offRailsFrom)
                       .arg(offRailsHits);
        if (brkCount > 0)
            out << QStringLiteral("[triage] brk: %1 architectural BRK(s), first at $%2").arg(brkCount).arg(firstBrk);
        out << QStringLiteral("[triage] audio: %1 spin report(s)").arg(apuSpins);
        if (apuSpins > 0 && !lastSpcY.isEmpty())
            out << QStringLiteral("[triage] audio: SPC transfer index y=$%1 -> $%2 over %3 report(s); the guest compares $%4 at pc=$%5")
                       .arg(firstSpcY, lastSpcY).arg(apuSpins)
                       .arg(lastApuA.isEmpty() ? QStringLiteral("?") : lastApuA, lastApuPc);
        if (apuSpins > 0)
            out << QStringLiteral("[triage] audio: guest compares $%1 at pc=$%2 (dpage token $%3, A already read back: %4), reads $%5 (port last held $%6), SPC at $%7")
                       .arg(lastApuA.isEmpty() ? QStringLiteral("?") : lastApuA, lastApuPc, lastApuExpected,
                            lastApuASeen == 1 ? QStringLiteral("yes")
                                              : lastApuASeen == 0 ? QStringLiteral("no") : QStringLiteral("?"),
                            lastApuSeenByte.isEmpty() ? QStringLiteral("?") : lastApuSeenByte,
                            lastApuLast, lastSpcPc);
        out << QStringLiteral("[triage] picture: %1 fields, %2 distinct frame hash(es)").arg(framesSeen).arg(frameHashes.size());
        if (!lastMarker.isEmpty())
            out << QStringLiteral("[triage] runner: %1").arg(lastMarker.trimmed());
        return out.join(QLatin1Char('\n'));
    }
};

QString buildFlavorDirectoryKey(const QString& buildFlavor) {
    // Keep deeply nested MSBuild intermediates below Windows' legacy MAX_PATH limit.
    return QString::fromLatin1(QCryptographicHash::hash(buildFlavor.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
}
/* A build directory whose key is not the current flavour can never be launched
 * again: that flavour names a framework pin and runtime patch this launcher no
 * longer produces. Reclaim those trees when the replacement build starts so a
 * few patch cycles do not leave gigabytes of dead native builds behind.
 * Best effort — a directory still in use by a running game is skipped. */
void pruneStaleNativeBuilds(const QString& gameId, const QString& keepKey) {
    const QDir root(appDataRoot() + "/native-builds/" + gameId);
    if (!root.exists()) return;
    static const QRegularExpression buildKey(QStringLiteral("^[0-9a-f]{16}$"));
    const auto entries = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto& entry : entries) {
        const QString name = entry.fileName();
        if (name == keepKey || !buildKey.match(name).hasMatch()) continue;
        const QString path = QDir::toNativeSeparators(entry.absoluteFilePath());
        if (QDir(entry.absoluteFilePath()).removeRecursively())
            writeDiagnosticMessage(QString("Removed stale native build %1").arg(path), "native-build");
        else
            writeDiagnosticMessage(QString("Could not remove stale native build %1").arg(path), "native-build", true);
    }
}
/* One shared engine tree is a whole compiled engine -- tens of megabytes -- and
 * a tree built for an engine revision this launcher no longer expects can never
 * be launched again: the flavour check retires every build made from it. The
 * helper removes those itself when it next builds; this reclaims them without
 * waiting for that, and leaves a tree alone while a build holds its lock
 * directory, because another GB build may be writing it right now.
 * Only names the helper produces are considered, so nothing else here is at risk. */
void pruneSupersededGameboyTrees() {
    const QDir root(appDataRoot() + "/gb-engine-cache");
    if (!root.exists()) return;
    static const QRegularExpression treeName(QStringLiteral("^engine-[0-9a-f]{12}-[0-9a-f]{12}$"));
    static const QRegularExpression pinnedRevision(QStringLiteral("^engine-") + gameboyEngineRef().left(12));
    const auto entries = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto& entry : entries) {
        const QString name = entry.fileName();
        if (!treeName.match(name).hasMatch() || pinnedRevision.match(name).hasMatch()) continue;
        const QString path = entry.absoluteFilePath();
        if (QDir(path + QStringLiteral("/retro-roulette-build.lock")).exists()) continue;
        if (QDir(path).removeRecursively())
            writeDiagnosticMessage(QString("Removed superseded Game Boy engine tree %1")
                                       .arg(QDir::toNativeSeparators(path)), "native-build");
        else
            writeDiagnosticMessage(QString("Could not remove superseded Game Boy engine tree %1")
                                       .arg(QDir::toNativeSeparators(path)), "native-build", true);
    }
}
bool prepareRuntimeRom(const rr::Game& game, QString& runtimePath, QString& error) {
    const QString sourcePath = qs(game.romPath);
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        error = "The local ROM could not be read.";
        return false;
    }
    const QByteArray image = source.readAll();
    if (source.error() != QFileDevice::NoError) {
        error = "The local ROM could not be read completely.";
        return false;
    }
    const QString sha1 = QString::fromLatin1(QCryptographicHash::hash(image, QCryptographicHash::Sha1).toHex());
    const QString sha256 = QString::fromLatin1(QCryptographicHash::hash(image, QCryptographicHash::Sha256).toHex());
    const std::uint32_t crc32 = rr::computeCrc32(
        reinterpret_cast<const std::uint8_t*>(image.constData()),
        static_cast<std::size_t>(image.size()));
    const auto* catalog = rr::findSupportedRom(static_cast<std::uint64_t>(image.size()), ss(sha1), crc32);
    if (!catalog || QString::fromStdString(game.id) != sha256.left(16)) {
        error = "The local ROM no longer matches the exact supported catalog entry.";
        return false;
    }
    const bool sonic1LockOn = game.title == "Sonic the Hedgehog" && image.size() == 0x280000 && crc32 == 0xE01F6ED5u;
    const bool kis2LockOn = game.title == "Knuckles in Sonic 2" && image.size() == 0x340000 && crc32 == 0x2AC1E7C6u;
    if (sonic1LockOn || kis2LockOn) {
        const qsizetype sliceOffset = 0x200000;
        const qsizetype sliceLength = sonic1LockOn ? 0x80000 : 0x100000;
        const std::uint32_t expectedSliceCrc = sonic1LockOn ? 0xF9394E97u : 0x7B905383u;
        const QByteArray slice = image.mid(sliceOffset, sliceLength);
        const std::uint32_t actualSliceCrc = rr::computeCrc32(
            reinterpret_cast<const std::uint8_t*>(slice.constData()),
            static_cast<std::size_t>(slice.size()));
        if (slice.size() != sliceLength || actualSliceCrc != expectedSliceCrc) {
            error = QString("The %1 lock-on ROM failed internal slice verification.").arg(qs(game.title));
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-roms/" + QString::fromStdString(game.id) +
            (sonic1LockOn ? QStringLiteral("-sonic1-rev00.md") : QStringLiteral("-sonic2-reva.md"));
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private runtime-ROM directory.";
            return false;
        }
        QSaveFile output(destination);
        if (!output.open(QIODevice::WriteOnly) ||
            output.write(slice) != slice.size() ||
            !output.commit()) {
            error = "Could not write the private Genesis runtime-ROM copy.";
            return false;
        }
        runtimePath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    const bool pacman = game.title == "Pac-Man";
    const bool dkClassics = game.title == "Donkey Kong Classics";
    const bool drMario = game.title == "Dr. Mario";
    const bool smb = game.title == "Super Mario Bros.";
    const bool metroid = game.title == "Metroid";
    const bool ghostsNgUs = game.title == "Ghosts’n Goblins (USA)";
    const bool punchOut = game.title == "Mike Tyson’s Punch-Out!!";
    const bool tmnt4 = game.title == "Teenage Mutant Ninja Turtles IV: Turtles in Time";
    const bool zelda2 = game.title == "Zelda II: The Adventure of Link";
    const bool kirby = game.title == "Kirby’s Adventure";
    const bool megaMan1 = game.title == "Mega Man";
    const bool megaMan2 = game.title == "Mega Man 2";
    const bool megaMan3 = game.title == "Mega Man 3";
    const bool megaMan4 = game.title == "Mega Man 4";
    const bool megaMan5 = game.title == "Mega Man 5";
    const bool megaMan6 = game.title == "Mega Man 6";
    const bool megaMan = megaMan1 || megaMan2 || megaMan3 || megaMan4 || megaMan5 || megaMan6;
    /* None of these patches is a Game Boy patch. Without this guard a GB title
     * would fall through to the NES branch below and be handed to the NES
     * recompiler -- which is exactly the misroute this check exists to stop. */
    if (game.console == "GB") {
        runtimePath = QFileInfo(sourcePath).absoluteFilePath();
        return true;
    }
    if (!pacman && !dkClassics && !drMario && !smb && !metroid && !ghostsNgUs && !punchOut && !tmnt4 && !zelda2 && !kirby && !megaMan) {
        runtimePath = QFileInfo(sourcePath).absoluteFilePath();
        return true;
    }
    std::vector<std::uint8_t> patched(image.begin(), image.end());
    const bool patchApplied = dkClassics ? rr::applyDonkeyKongClassicsHeaderFix(patched)
        : pacman ? rr::applyPacmanStartupPatch(patched)
        : drMario ? rr::applyDrMarioStartupPatch(patched)
        : smb ? rr::applySuperMarioBrosStartupPatch(patched)
        : metroid ? rr::applyMetroidAreaStartupPatch(patched)
        : ghostsNgUs ? rr::applyGhostsNGoblinsStageStartupPatch(patched)
        : punchOut ? rr::applyPunchOutOpponentStartupPatch(patched)
        : zelda2 ? rr::applyZelda2StageStartupPatch(patched)
        : kirby ? rr::applyKirbyAdventureStageStartupPatch(patched)
        : megaMan1 ? rr::applyMegaMan1StageStartupPatch(patched)
        : megaMan2 ? rr::applyMegaMan2StageStartupPatch(patched)
        : megaMan3 ? rr::applyMegaMan3StageStartupPatch(patched)
        : megaMan4 ? rr::applyMegaMan4StageStartupPatch(patched)
        : megaMan5 ? rr::applyMegaMan5StageStartupPatch(patched)
        : megaMan6 ? rr::applyMegaMan6StageStartupPatch(patched)
        : rr::applyTmnt4AreaPatch(patched);
    if (!patchApplied) {
        error = QString("The catalogued %1 startup instructions did not match; no ROM was changed.")
            .arg(qs(game.title));
        return false;
    }
    const QString patchName = dkClassics ? QStringLiteral("dk-classics-header")
        : pacman ? QStringLiteral("pacman-start")
        : drMario ? QStringLiteral("dr-mario-start")
        : smb ? QStringLiteral("smb-start")
        : metroid ? QStringLiteral("metroid-area-select")
        : ghostsNgUs ? QStringLiteral("ghosts-stage-select")
        : punchOut ? QStringLiteral("punchout-opponent-select")
        : zelda2 ? QStringLiteral("zelda2-stage-select")
        : kirby ? QStringLiteral("kirby-stage-select")
        : megaMan1 ? QStringLiteral("megaman1-stage-select")
        : megaMan2 ? QStringLiteral("megaman2-stage-select")
        : megaMan3 ? QStringLiteral("megaman3-stage-select")
        : megaMan4 ? QStringLiteral("megaman4-stage-select")
        : megaMan5 ? QStringLiteral("megaman5-stage-select")
        : megaMan6 ? QStringLiteral("megaman6-stage-select")
        : QStringLiteral("tmnt4-area");
    const QString destination = appDataRoot() + "/runtime-roms/" + QString::fromStdString(game.id) + "-" + patchName +
        (tmnt4 ? QStringLiteral(".sfc") : QStringLiteral(".nes"));
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        error = "Could not create the private runtime-ROM directory.";
        return false;
    }
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly) ||
        output.write(reinterpret_cast<const char*>(patched.data()), static_cast<qint64>(patched.size())) != static_cast<qint64>(patched.size()) ||
        !output.commit()) {
        error = "Could not write the private startup-patched ROM copy.";
        return false;
    }
    runtimePath = QFileInfo(destination).absoluteFilePath();
    return true;
}
bool prepareRuntimeInput(const rr::Game& game, const rr::Stage& stage, QString& inputPath, QString& error) {
    if (game.title == "Donkey Kong Classics") {
        if (stage.gameLevel < 0 || stage.gameLevel > 3) {
            error = "The selected Donkey Kong Classics mode is outside the supported four-mode range.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-mode-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Donkey Kong Classics mode-selection schedule.";
            return false;
        }
        // Allow the ROM's combined title/menu to settle, select Jr with RIGHT
        // and Game B with DOWN, then launch using its ordinary START path.
        QString schedule;
        if (stage.gameLevel >= 2) schedule += "140 RIGHT\n141 -\n";
        if ((stage.gameLevel % 2) != 0) schedule += "150 DOWN\n151 -\n";
        schedule += "180 START\n181 -\n";
        QSaveFile output(destination);
        const QByteArray bytes = schedule.toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
            error = "Could not write the private Donkey Kong Classics mode-selection schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Metroid") {
        if (stage.gameLevel < 0 || stage.gameLevel > 4) {
            error = "The selected Metroid area is outside the supported Brinstar–Ridley range.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-area-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Metroid area-selection schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral(
            "0 HOLD 00FC %1\n2000 START\n2001 -\n4000 START\n4001 -\n4100 UNHOLD 00FC\n")
            .arg(0x10 + stage.gameLevel, 2, 16, QChar('0')).toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Metroid area-selection schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Ninja Gaiden") {
        if (stage.gameLevel < 0 || stage.gameLevel > 21) {
            error = "The selected Ninja Gaiden stage is outside the supported 22-stage range.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-stage-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Ninja Gaiden stage-selection schedule.";
            return false;
        }
        // $006D is the ROM's current-stage index (0..21). Hold the chosen
        // value through reset/title setup, then use the normal two-step Start
        // route: title to Act intro, then Act intro into the selected stage.
        // Release the hold at frame 420 (and again once active gameplay is
        // observed) so clearing the stage can advance $006D naturally.
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral("0 HOLD 006D %1\n100 START\n101 -\n300 START\n301 -\n420 UNHOLD 006D\n")
            .arg(stage.gameLevel, 2, 16, QChar('0')).toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Ninja Gaiden stage-selection schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Mike Tyson’s Punch-Out!!") {
        if (stage.gameLevel < 0 || stage.gameLevel > 13) {
            error = "The selected Punch-Out opponent is outside the supported 14-opponent range.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-opponent-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Punch-Out start schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral("0 HOLD 00FC %1\n1500 A\n1501 -\n6000 UNHOLD 00FC\n")
            .arg(stage.gameLevel, 2, 16, QChar('0')).toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Punch-Out start schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Ghosts’n Goblins (USA)") {
        if (stage.gameLevel < 0 || stage.gameLevel > 10) {
            error = "The selected Ghosts ’n Goblins stage is outside the 11 verified stage starts.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-stage-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Ghosts ’n Goblins stage-selection schedule.";
            return false;
        }
        // The exact US ROM's title-start routine reads its initial stage code
        // from $FC in the private patched ROM. Verified codes select 1A, 1B,
        // 1C, 2A, 2B, 2C, 3A, 3B, 4A, 5 and 6. 2D, 4B and 7 are excluded:
        // they produced blank screens in this native runner.
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral("0 HOLD 00FC %1\n240 START\n241 -\n800 UNHOLD 00FC\n")
            .arg(ghostsStageCode(stage.gameLevel), 2, 16, QChar('0')).toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Ghosts ’n Goblins stage-selection schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Teenage Mutant Hero Turtles") {
        if (stage.gameLevel < 0 || stage.gameLevel > 5) {
            error = "The selected Turtles stage is outside the supported six-stage range.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-stage-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Turtles stage-selection schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = "3100 START\n3101 -\n8200 A\n8201 -\n10200 LEFT\n10201 -\n10300 DOWN\n10301 -\n10400 A\n10401 -\n";
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Turtles stage-selection schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Excitebike") {
        // On this exact catalogued European ROM, the first START chooses the
        // default A-selection/challenge-race mode and the second accepts track 1.
        // Finite button input returns to the live SDL controller immediately.
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-challenge-race.input");
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Excitebike startup schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = "240 START\n241 -\n360 START\n361 -\n";
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Excitebike startup schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Mario & Yoshi") {
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-start-one-player.input");
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private game startup schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = "1550 START\n1551 -\n1850 START\n1851 -\n";
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private game startup schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Contra") {
        if (stage.gameLevel < 0 || stage.gameLevel > 7) {
            error = "The selected Contra stage is outside the supported eight-stage range.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-stage-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Contra stage-selection schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral("0 HOLD 0030 %1\n240 START\n241 -\n800 UNHOLD 0030\n")
            .arg(stage.gameLevel, 2, 16, QChar('0')).toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Contra stage-selection schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Tetris") {
        if (stage.gameLevel < 0 || stage.gameLevel > 19) {
            error = "The selected Tetris starting speed is outside the supported 0–19 range.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-speed-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Tetris startup schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral(
            "0 HOLD 0047 %1\n240 START\n241 -\n420 START\n421 -\n620 START\n621 -\n800 UNHOLD 0047\n")
            .arg(stage.gameLevel, 2, 16, QChar('0')).toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Tetris startup schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Zelda II: The Adventure of Link") {
        const auto* spec = zelda2StageFor(stage.gameLevel);
        if (!spec) {
            error = "The selected Zelda II stage is outside the supported 13-stage pool.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-stage-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Zelda II startup schedule.";
            return false;
        }
        QStringList lines;
        auto poke = [&lines](int addr, std::uint8_t val) {
            lines << QStringLiteral("25 POKE %1 %2")
                .arg(addr, 4, 16, QChar('0'))
                .arg(val, 2, 16, QChar('0'))
                .toUpper();
        };
        poke(0x06E0, spec->world);
        poke(0x06E1, spec->type);
        poke(0x06E2, spec->palace);
        poke(0x06E3, spec->room);
        poke(0x06E4, spec->screen);
        poke(0x06E5, spec->entrance);
        poke(0x06E6, spec->overworldLoc);
        poke(0x06E7, spec->attack);
        poke(0x06E8, spec->magic);
        poke(0x06E9, spec->life);
        for (int s = 0; s < 8; ++s)
            poke(0x06EA + s, (spec->spells & (1u << s)) ? 1 : 0);
        poke(0x06F2, spec->containers);
        poke(0x06F3, spec->containers);
        poke(0x06F4, spec->items);
        poke(0x06F5, spec->keys);
        poke(0x06F6, spec->techFlags);
        poke(0x06F7, spec->mpHp);
        poke(0x06F8, spec->mpHp);
        poke(0x06F9, 0x00);
        poke(0x06FA, spec->gpBank);
        poke(0x06FB, 0x00);
        poke(0x06FC, 0x5A);
        poke(0x06FD, 0xA5);
        lines << QStringLiteral("30 START") << QStringLiteral("31 -")
              << QStringLiteral("90 START") << QStringLiteral("91 -");
        QSaveFile output(destination);
        const QByteArray schedule = (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Zelda II startup schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Kirby’s Adventure") {
        const auto* spec = kirbyStageFor(stage.gameLevel);
        if (!spec) {
            error = "The selected Kirby’s Adventure stage is outside the supported 46-stage pool.";
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-stage-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Kirby’s Adventure startup schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral(
            "0 HOLD 07C6 %1\n0 HOLD 07C7 %2\n0 HOLD 07C8 5A\n0 HOLD 07C9 A5\n300 UNHOLD 07C6-07C9\n")
            .arg(spec->world, 2, 16, QChar('0'))
            .arg(spec->doorIndex, 2, 16, QChar('0'))
            .toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Kirby’s Adventure startup schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (isMegaManTitle(qs(game.title))) {
        const QString title = qs(game.title);
        if (!megaManStageFor(title, stage.gameLevel)) {
            error = QString("The selected %1 stage is outside the supported pool.").arg(title);
            return false;
        }
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-stage-%1.input").arg(stage.gameLevel);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = QString("Could not create the private %1 startup schedule.").arg(title);
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral(
            "0 HOLD 0180 5A\n0 HOLD 0181 %1\n300 UNHOLD 0180-0181\n")
            .arg(stage.gameLevel, 2, 16, QChar('0'))
            .toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = QString("Could not write the private %1 startup schedule.").arg(title);
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title == "Dr. Mario") {
        if (stage.gameLevel < 0 || stage.gameLevel > 20) {
            error = "The selected Dr. Mario level is outside the supported 0–20 range.";
            return false;
        }
        const int pillSpeed = std::clamp(QSettings().value("drMario/pillSpeed", 1).toInt(), 0, 2);
        const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
            QStringLiteral("-level-%1-speed-%2.input").arg(stage.gameLevel).arg(pillSpeed);
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            error = "Could not create the private Dr. Mario startup schedule.";
            return false;
        }
        QSaveFile output(destination);
        const QByteArray schedule = QStringLiteral("0 HOLD 0316 %1\n0 HOLD 030B %2\n100 UNHOLD 0316\n100 UNHOLD 030B\n")
            .arg(stage.gameLevel, 2, 16, QChar('0'))
            .arg(pillSpeed, 2, 16, QChar('0'))
            .toUpper().toLatin1();
        if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
            error = "Could not write the private Dr. Mario RAM startup schedule.";
            return false;
        }
        inputPath = QFileInfo(destination).absoluteFilePath();
        return true;
    }
    if (game.title != "Super Mario Bros.") return true;
    if (stage.gameLevel < 0 || stage.gameLevel > 31) {
        error = "The selected Super Mario Bros. world/level is outside the supported 1-1 through 8-4 range.";
        return false;
    }
    const int world = stage.gameLevel / 4;
    const int level = stage.gameLevel % 4;
    const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
        QStringLiteral("-world-%1-level-%2.input").arg(world + 1).arg(level + 1);
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        error = "Could not create the private Super Mario Bros. startup schedule.";
        return false;
    }
    QSaveFile output(destination);
    const QByteArray schedule = QStringLiteral(
        "0 POKE 07FC 00\n0 HOLD 075F %1\n0 HOLD 0760 %2\n0 HOLD 075C %2\n"
        "120 UNHOLD 075F\n120 UNHOLD 0760\n120 UNHOLD 075C\n")
        .arg(world, 2, 16, QChar('0')).arg(level, 2, 16, QChar('0')).toUpper().toLatin1();
    if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
        error = "Could not write the private Super Mario Bros. RAM startup schedule.";
        return false;
    }
    inputPath = QFileInfo(destination).absoluteFilePath();
    return true;
}
bool prepareRunnerSource(const QString& buildDir, QString& patchedPath, QString& patchedHostPath,
                         QString& patchedRewindUiPath, QString& patchedUiImguiPath, QString& error) {
    const QString sourcePath = nesrecompRoot() + "/runner/cyc/cyc_sdl.c";
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        error = "NESRecomp's SDL host source could not be read.";
        return false;
    }
    const QByteArray bytes = source.readAll();
    if (source.error() != QFileDevice::NoError) {
        error = "NESRecomp's SDL host source could not be read completely.";
        return false;
    }
    const auto audioPatched = rr::patchFastForwardAudio(std::string(bytes.constData(), static_cast<std::size_t>(bytes.size())));
    if (!audioPatched) {
        error = "The pinned NESRecomp SDL audio policy did not match the expected source; no upstream file was modified.";
        return false;
    }
    const auto visualPatched = rr::patchRunnerVisualHold(*audioPatched);
    if (!visualPatched) {
        error = "The pinned NESRecomp SDL presentation hooks did not match the expected source; no upstream file was modified.";
        return false;
    }
    const auto patched = rr::patchRunnerFullPause(*visualPatched);
    if (!patched) {
        error = "The pinned NESRecomp SDL execution hooks did not match the expected source; no upstream file was modified.";
        return false;
    }
    const auto controllerPatched = rr::patchRunnerBackgroundControllerInput(*patched);
    if (!controllerPatched) {
        error = "The pinned NESRecomp SDL controller-focus hook did not match the expected source; no upstream file was modified.";
        return false;
    }
    const auto rewindTcpPatched = rr::patchRunnerRewindTcp(*controllerPatched);
    const auto nativeRewindPatched = rewindTcpPatched
        ? rr::patchRunnerNativeRewindLoop(*rewindTcpPatched)
        : std::nullopt;
    if (!nativeRewindPatched) {
        error = "The pinned NESRecomp TCP or native rewind hook did not match the expected source; no upstream file was modified.";
        return false;
    }
    const auto tetrisTcpPatched = rr::patchRunnerTetrisOverlayTcp(*nativeRewindPatched);
    const auto stageTcpPatched = tetrisTcpPatched ? rr::patchRunnerStageOverlayTcp(*tetrisTcpPatched) : std::nullopt;
    const auto sigpipePatched = stageTcpPatched ? rr::patchRunnerIgnoreSigpipe(*stageTcpPatched) : std::nullopt;
    const auto exitDumpPatched = sigpipePatched ? rr::patchRunnerExitRamDump(*sigpipePatched) : std::nullopt;
    const auto fillWindowPatched = exitDumpPatched ? rr::patchRunnerFillWindow(*exitDumpPatched) : std::nullopt;
    const auto savestateGatePatched = fillWindowPatched ? rr::patchRunnerSavestateGate(*fillWindowPatched) : std::nullopt;
    const auto audioCtrlPatched = savestateGatePatched ? rr::patchRunnerAudioController(*savestateGatePatched) : std::nullopt;
    if (!audioCtrlPatched) {
        error = "The pinned NESRecomp stage-overlay TCP, SIGPIPE, exit RAM-dump, fill-window, savestate-gate, or audio-controller hook did not match the expected source; no upstream file was modified.";
        return false;
    }
    // Viewer effects (visual filters, slow motion, controller chaos). The
    // runtime goes in first: the three hooks below call into it, so applying a
    // hook to a file without the runtime would produce source that does not
    // compile -- a failure that would surface only in the upstream build.
    const auto fxRuntimePatched = rr::patchRunnerEffectsRuntime(*audioCtrlPatched);
    /* After the runtime, because the title patch calls the helper it defines. */
    const auto windowTitlePatched = fxRuntimePatched
        ? rr::patchRunnerWindowTitle(*fxRuntimePatched) : std::nullopt;
    if (!windowTitlePatched) {
        error = "The pinned NESRecomp window-title statement did not match the expected source; "
                "no upstream file was modified.";
        return false;
    }
    const auto fxPixelsPatched = windowTitlePatched ? rr::patchRunnerPixelEffects(*windowTitlePatched) : std::nullopt;
    const auto fxSlowMoPatched = fxPixelsPatched ? rr::patchRunnerSlowMotion(*fxPixelsPatched) : std::nullopt;
    const auto effectsPatched = fxSlowMoPatched ? rr::patchRunnerControllerChaos(*fxSlowMoPatched) : std::nullopt;
    if (!effectsPatched) {
        error = "The pinned NESRecomp viewer-effects hook did not match the expected source; no upstream file was modified.";
        return false;
    }
    const QString destination = buildDir + "/retro-roulette/cyc_sdl.c";
    const QString rewindUiDestination = buildDir + "/retro-roulette/cyc_state_ui.cpp";
    const QString rewindUiHeaderDestination = buildDir + "/retro-roulette/cyc_state_ui.h";
    const QString uiImguiDestination = buildDir + "/retro-roulette/cyc_ui_imgui.cpp";
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        error = "Could not create the per-build SDL runner patch directory.";
        return false;
    }
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly) ||
        output.write(effectsPatched->data(), static_cast<qint64>(effectsPatched->size())) != static_cast<qint64>(effectsPatched->size()) ||
        !output.commit()) {
        error = "Could not write the per-build SDL runner source copy.";
        return false;
    }
    patchedPath = QFileInfo(destination).absoluteFilePath();

    QFile stateUiSource(nesrecompRoot() + "/runner/cyc/cyc_state_ui.cpp");
    QFile stateUiHeaderSource(nesrecompRoot() + "/runner/cyc/cyc_state_ui.h");
    if (!stateUiSource.open(QIODevice::ReadOnly) || !stateUiHeaderSource.open(QIODevice::ReadOnly)) {
        error = "NESRecomp's rewind state UI source could not be read.";
        return false;
    }
    const QByteArray stateUiBytes = stateUiSource.readAll();
    const QByteArray stateUiHeaderBytes = stateUiHeaderSource.readAll();
    const auto rewindStateUi = rr::patchRunnerRewindStateUi(
        std::string_view(stateUiBytes.constData(), static_cast<std::size_t>(stateUiBytes.size())));
    const auto tetrisUiPatched = rewindStateUi ? rr::patchRunnerTetrisOverlayUi(*rewindStateUi) : std::nullopt;
    const auto stateUiPatched = tetrisUiPatched ? rr::patchRunnerStageOverlayUi(*tetrisUiPatched) : std::nullopt;
    const auto rewindStateUiHeader = rr::patchRunnerRewindStateUiHeader(
        std::string_view(stateUiHeaderBytes.constData(), static_cast<std::size_t>(stateUiHeaderBytes.size())));
    const auto tetrisUiHeaderPatched = rewindStateUiHeader
        ? rr::patchRunnerTetrisOverlayUiHeader(*rewindStateUiHeader) : std::nullopt;
    const auto stateUiHeaderPatched = tetrisUiHeaderPatched
        ? rr::patchRunnerStageOverlayUiHeader(*tetrisUiHeaderPatched) : std::nullopt;
    QFile uiImguiSource(nesrecompRoot() + "/runner/cyc/cyc_ui_imgui.cpp");
    if (!stateUiPatched || !stateUiHeaderPatched || !uiImguiSource.open(QIODevice::ReadOnly)) {
        error = "The pinned NESRecomp rewind/Tetris overlay hooks did not match the expected source; no upstream file was modified.";
        return false;
    }
    const QByteArray uiImguiBytes = uiImguiSource.readAll();
    const auto tetrisImguiPatched = rr::patchRunnerTetrisOverlayImgui(
        std::string_view(uiImguiBytes.constData(), static_cast<std::size_t>(uiImguiBytes.size())));
    const auto uiImguiPatched = tetrisImguiPatched
        ? rr::patchRunnerStageOverlayImgui(*tetrisImguiPatched) : std::nullopt;
    if (!uiImguiPatched) {
        error = "The pinned NESRecomp ImGui overlay hook did not match the expected source; no upstream file was modified.";
        return false;
    }
    QSaveFile stateUiOutput(rewindUiDestination);
    QSaveFile stateUiHeaderOutput(rewindUiHeaderDestination);
    QSaveFile uiImguiOutput(uiImguiDestination);
    if (!stateUiOutput.open(QIODevice::WriteOnly) ||
        stateUiOutput.write(stateUiPatched->data(), static_cast<qint64>(stateUiPatched->size())) != static_cast<qint64>(stateUiPatched->size()) ||
        !stateUiOutput.commit() || !stateUiHeaderOutput.open(QIODevice::WriteOnly) ||
        stateUiHeaderOutput.write(stateUiHeaderPatched->data(), static_cast<qint64>(stateUiHeaderPatched->size())) != static_cast<qint64>(stateUiHeaderPatched->size()) ||
        !stateUiHeaderOutput.commit() || !uiImguiOutput.open(QIODevice::WriteOnly) ||
        uiImguiOutput.write(uiImguiPatched->data(), static_cast<qint64>(uiImguiPatched->size())) != static_cast<qint64>(uiImguiPatched->size()) ||
        !uiImguiOutput.commit()) {
        error = "Could not write the per-build rewind and Tetris overlay sources.";
        return false;
    }
    patchedRewindUiPath = QFileInfo(rewindUiDestination).absoluteFilePath();
    patchedUiImguiPath = QFileInfo(uiImguiDestination).absoluteFilePath();

    QFile hostSource(nesrecompRoot() + "/runner/cyc/cyc_host.c");
    if (!hostSource.open(QIODevice::ReadOnly)) {
        error = "NESRecomp's windowed cycle host source could not be read.";
        return false;
    }
    const QByteArray hostBytes = hostSource.readAll();
    if (hostSource.error() != QFileDevice::NoError) {
        error = "NESRecomp's windowed cycle host source could not be read completely.";
        return false;
    }
    const auto hostPatched = rr::patchWindowInputControllerPassthrough(
        std::string(hostBytes.constData(), static_cast<std::size_t>(hostBytes.size())));
    if (!hostPatched) {
        error = "The pinned NESRecomp window-input controller hook did not match the expected source; no upstream file was modified.";
        return false;
    }
    const QString hostDestination = buildDir + "/retro-roulette/cyc_host.c";
    QSaveFile hostOutput(hostDestination);
    if (!hostOutput.open(QIODevice::WriteOnly) ||
        hostOutput.write(hostPatched->data(), static_cast<qint64>(hostPatched->size())) != static_cast<qint64>(hostPatched->size()) ||
        !hostOutput.commit()) {
        error = "Could not write the per-build windowed cycle host source copy.";
        return false;
    }
    patchedHostPath = QFileInfo(hostDestination).absoluteFilePath();
    return true;
}
QString generatedSeed() {
    static constexpr const char* kAdjectives[] = {
        "AMBER", "BLAZE", "BRAVE", "COBALT", "COSMIC", "CRISP", "DASH", "ECHO",
        "EMBER", "FROST", "HYPER", "IRON", "JADE", "LUCKY", "LUNAR", "MINT",
        "NEON", "NOVA", "PIXEL", "PRISM", "QUICK", "RETRO", "RUBY", "SOLAR",
        "SONIC", "SPARK", "STAR", "SWIFT", "TURBO", "VELVET", "VIVID", "WARP"
    };
    static constexpr const char* kNouns[] = {
        "BADGER", "COMET", "CROWN", "DRAGON", "FALCON", "FLAME", "FOX", "GEM",
        "GHOST", "HEART", "HERO", "KNIGHT", "KOOPA", "LYNX", "MAGE", "ORBIT",
        "OTTER", "OWL", "PANTHER", "PUFF", "QUEST", "RAVEN", "SHIELD", "SPARK",
        "SPRINT", "STAR", "SWORD", "TIGER", "TOAD", "WISP", "WOLF", "YOSHI"
    };
    auto* rng = QRandomGenerator::global();
    const char* adj = kAdjectives[rng->bounded(static_cast<int>(std::size(kAdjectives)))];
    const char* noun = kNouns[rng->bounded(static_cast<int>(std::size(kNouns)))];
    const int num = rng->bounded(10, 100);
    return QStringLiteral("%1-%2-%3").arg(QLatin1String(adj), QLatin1String(noun)).arg(num);
}
int availableLocalPort() {
    QTcpServer reservation;
    if (!reservation.listen(QHostAddress::LocalHost, 0)) return 0;
    const int port = reservation.serverPort();
    reservation.close();
    return port;
}
QString defaultControllerMappingValue(const QString& console, const QString& action) {
    if (console == QStringLiteral("NES")) {
        const QHash<QString, QString> defaults{{"a", "a,b"}, {"b", "x,y"}, {"select", "back"},
            {"start", "start"}, {"up", "dpup"}, {"down", "dpdown"}, {"left", "dpleft"}, {"right", "dpright"},
            {"rewind", QString::fromLatin1(rr::kDefaultNesRewindPadBinding)}};
        return defaults.value(action);
    }
    const QHash<QString, QString> defaults{{"up", "DpadUp"}, {"down", "DpadDown"}, {"left", "DpadLeft"},
        {"right", "DpadRight"}, {"select", "Back"}, {"start", "Start"}, {"a", "B"}, {"b", "A"},
        {"x", "Y"}, {"y", "X"}, {"l", "Lb"}, {"r", "Rb"},
        {"fastforward", "R2"},
        {"rewind", QString::fromLatin1(rr::kDefaultSnesRewindPadBinding)}};
    return defaults.value(action);
}
QString controllerMappingValue(const QString& console, const QString& action) {
    const QString key = QStringLiteral("controller/") + console.toLower() + QStringLiteral("/") + action;
    return QSettings().value(key, defaultControllerMappingValue(console, action)).toString();
}
bool configuredAutoAdvanceEnabled() {
    QSettings settings;
    if (!settings.contains(QStringLiteral("experimental/autoAdvanceDefaultOnMigrated"))) {
        settings.setValue(QStringLiteral("experimental/autoAdvance"), true);
        settings.setValue(QStringLiteral("experimental/autoAdvanceDefaultOnMigrated"), true);
        settings.sync();
    }
    return settings.value(QStringLiteral("experimental/autoAdvance"), true).toBool();
}
int configuredRewindSeconds() {
    QSettings settings;
    if (!settings.contains(QStringLiteral("rewind/default20Migrated"))) {
        const int stored = settings.value(QStringLiteral("rewind/seconds"), rr::kDefaultRewindSeconds).toInt();
        if (!settings.contains(QStringLiteral("rewind/seconds")) || stored < rr::kDefaultRewindSeconds) {
            settings.setValue(QStringLiteral("rewind/seconds"), rr::kDefaultRewindSeconds);
        }
        settings.setValue(QStringLiteral("rewind/default20Migrated"), true);
        settings.sync();
    }
    return rr::clampRewindSeconds(
        settings.value(QStringLiteral("rewind/seconds"), rr::kDefaultRewindSeconds).toInt());
}
bool configuredAllowBackgroundControllerInput() {
    return QSettings().value(QStringLiteral("controller/allowBackgroundInput"), true).toBool();
}
// The SNES host is a different program with its own .ini reader: [GamepadMap]
// values are a bare comma-separated button list, and that reader has no notion
// of quoting (mmx_config.c ParseGamepadArray splits on ',' and hands each piece
// straight to the button-name table). Qt's INI writer quotes any value that
// carries a comma, so a Controls line written through QSettings arrives on the
// other side as '"DpadUp' and 'Rb"' -- the first and last seat inputs are
// rejected with "Unknown gamepad button" and the pad silently falls back to the
// built-in defaults. Write the section textually instead.
QString gamepadFastForwardValue() {
    const QString value = QSettings().value(QStringLiteral("controller/snes/fastforward"),
                                            QStringLiteral("R2")).toString().trimmed();
    return value.isEmpty() ? QStringLiteral("R2") : value;
}
QString gamepadRewindValue(const QString& console) {
    const QString fallback = defaultControllerMappingValue(console, QStringLiteral("rewind"));
    const QString value = controllerMappingValue(console, QStringLiteral("rewind")).trimmed();
    return value.isEmpty() ? fallback : value;
}
bool writeIniMappingSection(const QString& path, const QString& section,
                            const QList<QPair<QString, QString>>& values, QString& error) {
    QStringList lines;
    QFile input(path);
    if (input.open(QIODevice::ReadOnly | QIODevice::Text))
        lines = QString::fromUtf8(input.readAll()).split(QLatin1Char('\n'));
    input.close();
    const QString header = QLatin1Char('[') + section + QLatin1Char(']');
    int sectionStart = -1;
    int sectionEnd = lines.size();
    for (int i = 0; i < lines.size(); ++i) {
        const QString trimmed = lines.at(i).trimmed();
        if (!trimmed.startsWith(QLatin1Char('['))) continue;
        if (sectionStart < 0 && trimmed.compare(header, Qt::CaseInsensitive) == 0) sectionStart = i;
        else if (sectionStart >= 0) { sectionEnd = i; break; }
    }
    QList<QPair<QString, QString>> pending;
    if (sectionStart >= 0) {
        pending = values;
        for (int i = sectionStart + 1; i < sectionEnd; ++i) {
            const int equals = lines.at(i).indexOf(QLatin1Char('='));
            if (equals < 0) continue;
            const QString key = lines.at(i).left(equals).trimmed();
            for (int v = 0; v < pending.size(); ++v) {
                if (key.compare(pending.at(v).first, Qt::CaseInsensitive) != 0) continue;
                lines[i] = pending.at(v).first + QStringLiteral(" = ") + pending.at(v).second;
                pending.removeAt(v);
                break;
            }
        }
    } else {
        pending = values;
        if (!lines.isEmpty() && !lines.last().trimmed().isEmpty()) lines.append(QString());
        lines.append(header);
        sectionEnd = lines.size();
    }
    for (const auto& entry : pending)
        lines.insert(sectionEnd++, entry.first + QStringLiteral(" = ") + entry.second);
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Text)) {
        error = QStringLiteral("Could not open the native runner settings file for writing.");
        return false;
    }
    const QByteArray contents = lines.join(QLatin1Char('\n')).toUtf8();
    if (output.write(contents) != contents.size() || !output.commit()) {
        error = QStringLiteral("Could not save the controller mappings.");
        return false;
    }
    return true;
}

bool prepareGamepadMappings(const rr::Game& game, const QString& executableDirectory, QString& error) {
    /* gbcllr reads keyboard and pad bindings from its own profile, written by
     * prepareGameboyProfile. Dropping a keybinds.ini beside it would be a file
     * nothing reads, and writing into the build tree invites the assumption
     * that it does. */
    if (game.console == "GB") return true;
    if (game.console == "NES") {
        const QString path = executableDirectory + "/keybinds.ini";
        QSaveFile output(path);
        if (!output.open(QIODevice::WriteOnly | QIODevice::Text)) {
            error = "Could not open the NES controller mapping file for writing.";
            return false;
        }
        QByteArray contents = "# Retro Roulette NES gamepad bindings\n[gamepad1]\n";
        for (const QString action : {"a", "b", "select", "start", "up", "down", "left", "right"})
            contents += (action + " = " + controllerMappingValue(QStringLiteral("NES"), action) + "\n").toUtf8();
        contents += "deadzone = 16000\nanalog = true\n";
        if (output.write(contents) != contents.size() || !output.commit()) {
            error = "Could not save the NES controller mappings.";
            return false;
        }
        return true;
    }
    if (game.console == "SNES") {
        // Seat 1's Controls order is the host's own command order:
        // DpadUp, DpadDown, DpadLeft, DpadRight, Back, Start, B, A, Y, X, L1, R1.
        const QStringList actions{"up", "down", "left", "right", "select", "start", "a", "b", "x", "y", "l", "r"};
        QStringList controls;
        for (const QString& action : actions)
            controls << controllerMappingValue(QStringLiteral("SNES"), action);
        QList<QPair<QString, QString>> values{
            {QStringLiteral("Controls"), controls.join(QLatin1Char(','))}};
        // Hold-to-fast-forward. The host's Turbo command runs the frame
        // unpaced (host_main.c paced_realtime) and keeps rendering the last
        // drawn frame, so a held trigger is a real speed-up, not a skip.
        const QString fastForward = gamepadFastForwardValue();
        if (fastForward.compare(QStringLiteral("none"), Qt::CaseInsensitive) != 0)
            values.append({QStringLiteral("Turbo"), fastForward});
        const QString rewindPad = gamepadRewindValue(QStringLiteral("SNES"));
        values.append({QStringLiteral("Rewind"),
                       rewindPad.compare(QStringLiteral("none"), Qt::CaseInsensitive) == 0
                           ? QString()
                           : rewindPad});
        const QString snesConfigPath = executableDirectory + "/config.ini";
        if (!writeIniMappingSection(snesConfigPath, QStringLiteral("GamepadMap"), values, error))
            return false;
        QList<QPair<QString, QString>> snesGraphicsValues;
        bool hasGraphicsSection = false;
        {
            QFile existingSnesConfig(snesConfigPath);
            if (existingSnesConfig.open(QIODevice::ReadOnly | QIODevice::Text)) {
                const QString contents = QString::fromUtf8(existingSnesConfig.readAll());
                hasGraphicsSection = contents.contains(QStringLiteral("[Graphics]"), Qt::CaseInsensitive);
            }
        }
        if (!hasGraphicsSection) {
            snesGraphicsValues.append({QStringLiteral("WindowScale"), QStringLiteral("3")});
            snesGraphicsValues.append({QStringLiteral("NewRenderer"), QStringLiteral("1")});
        }
        snesGraphicsValues.append({QStringLiteral("IgnoreAspectRatio"), QStringLiteral("1")});
        snesGraphicsValues.append({QStringLiteral("Fullscreen"), QStringLiteral("0")});
        if (!writeIniMappingSection(snesConfigPath, QStringLiteral("Graphics"), snesGraphicsValues, error))
            return false;
        // The native host logs nothing about the mapping it accepted, so state
        // what was written: a pad that ignores the trigger is then either a
        // file this line shows is correct or one it shows is not being read.
        writeDiagnosticMessage(QStringLiteral("SNES gamepad map: Controls=%1 Turbo=%2 Rewind=%3")
                                   .arg(controls.join(QLatin1Char(','))
                                            .replace(QLatin1Char(' '), QString()))
                                   .arg(fastForward)
                                   .arg(rewindPad), "input");
    } else if (game.console == "Genesis") {
        // Restore segagenesisrecomp's pre-0.23.1 input_map_init_defaults()
        // section so any settings.ini written by 0.23.1-0.23.3 gets standard
        // A/B/C/Start controls back immediately.
        const QString settingsPath = executableDirectory + "/settings.ini";
        const QList<QPair<QString, QString>> p1Values{
            {QStringLiteral("device"), QStringLiteral("3")},
            {QStringLiteral("pad_type"), QStringLiteral("0")},
            {QStringLiteral("deadzone"), QStringLiteral("25")},
            {QStringLiteral("key.Up"), QStringLiteral("82")},
            {QStringLiteral("key.Down"), QStringLiteral("81")},
            {QStringLiteral("key.Left"), QStringLiteral("80")},
            {QStringLiteral("key.Right"), QStringLiteral("79")},
            {QStringLiteral("key.A"), QStringLiteral("29")},
            {QStringLiteral("key.B"), QStringLiteral("27")},
            {QStringLiteral("key.C"), QStringLiteral("6")},
            {QStringLiteral("key.Start"), QStringLiteral("40")},
            {QStringLiteral("key.X"), QStringLiteral("4")},
            {QStringLiteral("key.Y"), QStringLiteral("22")},
            {QStringLiteral("key.Z"), QStringLiteral("7")},
            {QStringLiteral("key.Mode"), QStringLiteral("42")},
            {QStringLiteral("pad.Up"), QStringLiteral("button:11")},
            {QStringLiteral("pad.Down"), QStringLiteral("button:12")},
            {QStringLiteral("pad.Left"), QStringLiteral("button:13")},
            {QStringLiteral("pad.Right"), QStringLiteral("button:14")},
            {QStringLiteral("pad.A"), QStringLiteral("button:1")},
            {QStringLiteral("pad.B"), QStringLiteral("button:0")},
            {QStringLiteral("pad.C"), QStringLiteral("button:2")},
            {QStringLiteral("pad.Start"), QStringLiteral("button:6")},
            {QStringLiteral("pad.X"), QStringLiteral("button:3")},
            {QStringLiteral("pad.Y"), QStringLiteral("button:9")},
            {QStringLiteral("pad.Z"), QStringLiteral("button:10")},
            {QStringLiteral("pad.Mode"), QStringLiteral("button:4")},
        };
        if (!writeIniMappingSection(settingsPath, QStringLiteral("input.p1"), p1Values, error))
            return false;
    }
    return true;
}

int configuredCueVolumePercent() {
    QSettings settings;
    if (!settings.contains(QStringLiteral("audio/globalVolume"))) {
        const int legacy = settings.value(QStringLiteral("audio/cueVolume"), 100).toInt();
        const int migrated = (settings.contains(QStringLiteral("audio/cueVolume")) && legacy != 100)
            ? std::clamp(legacy, 0, 100)
            : 70;
        settings.setValue(QStringLiteral("audio/globalVolume"), migrated);
        settings.setValue(QStringLiteral("audio/cueVolume"), migrated);
        settings.sync();
    }
    return std::clamp(settings.value(QStringLiteral("audio/globalVolume"), 70).toInt(), 0, 100);
}

bool configuredAudioNormalize() {
    return QSettings().value(QStringLiteral("audio/autoNormalize"), true).toBool();
}

bool configuredMasterMuted() {
    return QSettings().value(QStringLiteral("audio/masterMuted"), false).toBool();
}

QString perGameVolumeSettingKey(const QString& gameId) {
    return QStringLiteral("audio/gameVolume/") + gameId;
}

int configuredGameVolumePercent(const QString& gameId) {
    if (gameId.isEmpty()) return 100;
    return std::clamp(QSettings().value(perGameVolumeSettingKey(gameId), 100).toInt(), 0, 300);
}

void setConfiguredGameVolumePercent(const QString& gameId, int percent) {
    if (gameId.isEmpty()) return;
    QSettings settings;
    const int clamped = std::clamp(percent, 0, 300);
    if (clamped == 100) {
        settings.remove(perGameVolumeSettingKey(gameId));
    } else {
        settings.setValue(perGameVolumeSettingKey(gameId), clamped);
    }
    settings.sync();
}

qreal perceptualLinearVolume(int percent, bool muted = false) {
    if (muted || percent <= 0) return 0.0;
    const int clamped = std::clamp(percent, 0, 100);
    return clamped >= 100 ? 1.0 : std::pow(static_cast<double>(clamped) / 100.0, 1.8);
}

QString audioControlFilePath() {
    const QString root = appDataRoot();
    QDir().mkpath(root);
    return root + QStringLiteral("/audio-live.cfg");
}

bool writeLiveAudioControlFile(int masterPercent, int gamePercent, bool normalize, bool muted, const QString& gameId) {
    static std::atomic<qint64> nextSeq{QDateTime::currentMSecsSinceEpoch()};
    const qint64 seq = nextSeq.fetch_add(1, std::memory_order_relaxed);
    const QString path = audioControlFilePath();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    const QByteArray payload = QStringLiteral(
        "seq=%1\nmaster=%2\ngame=%3\nnormalize=%4\nmuted=%5\ngame_id=%6\n")
        .arg(seq)
        .arg(std::clamp(masterPercent, 0, 100))
        .arg(std::clamp(gamePercent, 0, 300))
        .arg(normalize ? 1 : 0)
        .arg(muted ? 1 : 0)
        .arg(gameId)
        .toUtf8();
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QString invincibilityControlFilePath() {
    const QString root = appDataRoot();
    QDir().mkpath(root);
    return root + QStringLiteral("/invincibility-live.cfg");
}

QString formatRuntimeInvincibilityHolds(const rr::Game& game, bool enabled, const QSet<QString>& titles) {
    if (!enabled) return {};
    /* A Game Boy invincibility spec is Game Genie *codes*, not addresses: the
     * codes carry a compare byte, and one of the five here ("invincible after
     * being hit") is meaningless without it. They travel to the engine as text,
     * through its own code list -- see writeGameboyCheatList. So this path, which
     * formats "address:value" pairs for the NES and SNES runners, must not try to
     * express them: doing so would send a masked address to a runner that is not
     * listening. */
    if (game.console == "GB") return {};
    const QString title = qs(game.title);
    if (!titles.contains(title)) return {};
    const auto* spec = rr::findInvincibilitySpec(game.title);
    if (!spec || spec->console != game.console) return {};
    const auto cheats = rr::invincibilityCheatsForStage(game.title);
    QStringList parts;
    for (const auto& cheat : cheats) {
        const uint32_t addr = (game.console == "Genesis")
            ? (static_cast<uint32_t>(cheat.address) & 0xFFFFu)
            : (static_cast<uint32_t>(cheat.address) & 0x1FFFFu);
        parts.push_back(QString("%1:%2")
            .arg(addr, 4, 16, QLatin1Char('0'))
            .arg(static_cast<unsigned>(cheat.value), 2, 16, QLatin1Char('0')));
    }
    return parts.join(QLatin1Char(','));
}

bool writeLiveInvincibilityControlFile(const QString& holds) {
    static std::atomic<qint64> nextSeq{QDateTime::currentMSecsSinceEpoch()};
    const qint64 seq = nextSeq.fetch_add(1, std::memory_order_relaxed);
    const QString path = invincibilityControlFilePath();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    const QByteArray payload = QStringLiteral("seq=%1\nholds=%2\n").arg(seq).arg(holds).toUtf8();
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QString effectsControlFilePath() {
    const QString root = appDataRoot();
    QDir().mkpath(root);
    return root + QStringLiteral("/effects-live.cfg");
}

/* One live effect at a time, deliberately.
 *
 * The file the runner reads describes the whole screen state, not a delta, so
 * writing it always means "this and nothing else". That makes expiry trivial --
 * the runner clears on its own deadline, and the next write cannot leave a
 * stale effect behind because it never carried one forward.
 *
 * `ttlMs` is a duration, not a timestamp: the launcher's clock and the runner's
 * SDL performance clock share no epoch.
 */
struct LiveEffect {
    int pixelate = 0;
    bool ink = false;
    int zoom = 100;
    int shake = 0;
    bool invert = false;
    bool swap = false;
    int lag = 0;
    int slowmo = 100;
    QString control;
};

bool writeLiveEffectsControlFile(const LiveEffect& effect, int ttlMs) {
    static std::atomic<qint64> nextSeq{QDateTime::currentMSecsSinceEpoch()};
    const qint64 seq = nextSeq.fetch_add(1, std::memory_order_relaxed);
    const QString path = effectsControlFilePath();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    const QByteArray payload = QStringLiteral(
        "seq=%1\ncontrol=%2\npixelate=%3\nink=%4\nzoom=%5\nshake=%6\ninvert=%7\nswap=%8\nlag=%9\nslowmo=%10\nttl_ms=%11\n")
        .arg(seq)
        .arg(effect.control)
        .arg(std::clamp(effect.pixelate, 0, 24))
        .arg(effect.ink ? 1 : 0)
        .arg(std::clamp(effect.zoom, 100, 300))
        .arg(std::clamp(effect.shake, 0, 24))
        .arg(effect.invert ? 1 : 0)
        .arg(effect.swap ? 1 : 0)
        .arg(std::clamp(effect.lag, 0, 20))
        .arg(std::clamp(effect.slowmo, 100, 400))
        .arg(std::max(0, ttlMs))
        .toUtf8();
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

/* Translate a catalogue action plus a duration into the runner's fields. */
LiveEffect liveEffectFor(const QString& action) {
    LiveEffect effect;
    effect.control = action;
    if (action == QStringLiteral("pixelate")) {
        effect.pixelate = 10;
    } else if (action == QStringLiteral("ink")) {
        effect.ink = true;
    } else if (action == QStringLiteral("zoom")) {
        effect.zoom = 220;
        effect.shake = 6;
    } else if (action == QStringLiteral("slowmo")) {
        effect.slowmo = 250;
    } else if (action == QStringLiteral("chaos")) {
        effect.invert = true;
        effect.swap = true;
        effect.lag = 4;
    }
    return effect;
}

QString rewindControlFilePath() {
    const QString root = appDataRoot();
    QDir().mkpath(root);
    return root + QStringLiteral("/rewind-live.cfg");
}

bool writeLiveRewindControlFile(bool enabled, int depth, int interval, qint64 triggerSeq, int triggerSeconds) {
    static std::atomic<qint64> nextSeq{QDateTime::currentMSecsSinceEpoch()};
    const qint64 seq = nextSeq.fetch_add(1, std::memory_order_relaxed);
    const QString path = rewindControlFilePath();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    const QByteArray payload = QStringLiteral(
        "seq=%1\nenabled=%2\ndepth=%3\ninterval=%4\ntrigger=%5\ntrigger_seconds=%6\n")
        .arg(seq)
        .arg(enabled ? 1 : 0)
        .arg(std::clamp(depth, 4, 240))
        .arg(std::clamp(interval, 1, 60))
        .arg(triggerSeq)
        .arg(std::clamp(triggerSeconds, 0, 60))
        .toUtf8();
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool prepareRunnerConfig(const rr::Game& game, const QString& executableDirectory,
                         bool rewindEnabled, int rewindSeconds, QString& configPath, QString& error) {
    const QString directory = appDataRoot() + "/runner-config/" + qs(game.id);
    if (!QDir().mkpath(directory)) {
        error = "Could not create the per-game native runner settings directory.";
        return false;
    }
    configPath = directory + "/config.ini";
    if (!QFileInfo::exists(configPath)) {
        const QString previousConfig = executableDirectory + "/config.ini";
        if (QFileInfo::exists(previousConfig) && !QFile::copy(previousConfig, configPath)) {
            error = "Could not preserve the game's existing native runner settings.";
            return false;
        }
    }
    // NESRecomp's cyc_settings_save writes `select = \` (SDL's literal name for
    // SDL_SCANCODE_BACKSLASH). QSettings::IniFormat treats a trailing backslash
    // as a line continuation, merging `start = Return` into `select = "start = Return"`.
    // Repair any corrupted `select = "start = ..."` line in place and update INI
    // sections textually without QSettings::IniFormat.
    auto repairBackslashContinuation = [](const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return;
        const QString raw = QString::fromUtf8(file.readAll());
        file.close();
        if (!raw.contains(QStringLiteral("select = \""))) return;
        QStringList lines = raw.split(QLatin1Char('\n'));
        QStringList fixed;
        fixed.reserve(lines.size() + 2);
        bool changed = false;
        bool inKeyboardPlayer = false;
        for (const QString& line : lines) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QLatin1Char('['))) {
                inKeyboardPlayer = trimmed.startsWith(QStringLiteral("[Keyboard.Player"), Qt::CaseInsensitive);
                fixed.append(line);
                continue;
            }
            if (inKeyboardPlayer && trimmed.startsWith(QStringLiteral("select = \""), Qt::CaseInsensitive)) {
                QString startBinding = QStringLiteral("Return");
                const int startIdx = trimmed.indexOf(QStringLiteral("start ="), 0, Qt::CaseInsensitive);
                if (startIdx >= 0) {
                    QString tail = trimmed.mid(startIdx + 7).trimmed();
                    if (tail.endsWith(QLatin1Char('"'))) tail.chop(1);
                    tail = tail.trimmed();
                    if (!tail.isEmpty()) startBinding = tail;
                }
                fixed.append(QStringLiteral("select = \\"));
                fixed.append(QStringLiteral("start = ") + startBinding);
                changed = true;
                continue;
            }
            fixed.append(line);
        }
        if (!changed) return;
        QSaveFile output(path);
        if (!output.open(QIODevice::WriteOnly | QIODevice::Text)) return;
        const QByteArray bytes = fixed.join(QLatin1Char('\n')).toUtf8();
        if (output.write(bytes) == bytes.size()) output.commit();
    };
    repairBackslashContinuation(configPath);
    const QList<QPair<QString, QString>> rewindValues{
        {QStringLiteral("Enabled"), QString::number(rewindEnabled ? 1 : 0)},
        {QStringLiteral("Depth"), QString::number(rr::rewindDepthForSeconds(rewindSeconds))},
        {QStringLiteral("Interval"), QString::number(rr::kRewindCaptureIntervalFrames)}, // Four snapshots per second at 60 Hz.
    };
    QList<QPair<QString, QString>> nesPadValues;
    QList<QPair<QString, QString>> nesShortcutPadValues;
    QList<QPair<QString, QString>> nesDisplayValues;
    QList<QPair<QString, QString>> nesAudioValues;
    const int globalVolume = configuredCueVolumePercent();
    if (game.console == "NES") {
        for (const QString action : {"a", "b", "select", "start", "up", "down", "left", "right"})
            nesPadValues.append({action, controllerMappingValue(QStringLiteral("NES"), action)});
        nesShortcutPadValues.append({QStringLiteral("rewind"), gamepadRewindValue(QStringLiteral("NES"))});
        nesDisplayValues.append({QStringLiteral("IntegerScale"), QStringLiteral("0")});
        nesDisplayValues.append({QStringLiteral("Fullscreen"), QStringLiteral("0")});
        nesAudioValues.append({QStringLiteral("Volume"), QString::number(globalVolume)});
    }
    auto applyConfigUpdates = [&]() {
        QString writeErr;
        if (!writeIniMappingSection(configPath, QStringLiteral("Rewind"), rewindValues, writeErr))
            return false;
        if (!nesPadValues.isEmpty() &&
            !writeIniMappingSection(configPath, QStringLiteral("Gamepad.Player1"), nesPadValues, writeErr))
            return false;
        if (!nesShortcutPadValues.isEmpty() &&
            !writeIniMappingSection(configPath, QStringLiteral("Gamepad.Shortcuts"), nesShortcutPadValues, writeErr))
            return false;
        if (!nesDisplayValues.isEmpty() &&
            !writeIniMappingSection(configPath, QStringLiteral("Display"), nesDisplayValues, writeErr))
            return false;
        if (!nesAudioValues.isEmpty() &&
            !writeIniMappingSection(configPath, QStringLiteral("Audio"), nesAudioValues, writeErr))
            return false;
        return true;
    };
    if (applyConfigUpdates()) return true;
    // A settings file the launcher cannot rewrite is not a reason to refuse a
    // stage -- 0.14.85 did exactly that, after a stage clear, and the run
    // stopped with "Could not update the native runner rewind settings". Make
    // sure the file is writable, try once more, and if it still will not take,
    // play the stage with the file as it stands and say so.
    QFile::setPermissions(configPath, QFile::permissions(configPath) | QFileDevice::WriteOwner |
                                           QFileDevice::WriteUser);
    repairBackslashContinuation(configPath);
    if (applyConfigUpdates()) return true;
    writeDiagnosticMessage(QString("runner settings %1 could not be updated; "
                                   "the stage starts with them unchanged")
                               .arg(configPath),
                           "launcher", true);
    return true;
}

/* ── Game Boy ─────────────────────────────────────────────────────────────
 * gbcllr is a windowed host as well as a recompiler, and everything it needs
 * to know about a session lives in a profile directory: `desktop.cfg` holds
 * the key and pad bindings, the volume and the shortcut switch, and the same
 * directory holds the battery save and the state slots.
 *
 * Retro Roulette gives each cartridge its own profile under application data,
 * keyed by game id, so two Game Boy games never share a save. The profile is
 * written here rather than left to the engine's own launcher because the
 * roulette autostarts a stage: the player never sees that launcher.
 *
 * Only the keys this launcher actually has an opinion about are written --
 * volume, the shortcut switch, `skip_launcher`, and the presentation pass that
 * turns a monochrome cartridge into colour. Everything else (the key and pad
 * bindings, the scale, the shader effects) is left to the engine's own
 * defaults, which its DesktopConfig constructor already holds; writing a
 * scancode table here would duplicate numbers this launcher cannot check
 * against the engine's SDL build and would silently win over the engine's
 * better answer.
 *
 * A fresh profile is only written when none exists; gbcllr rewrites this file
 * when the player changes something in its in-game menu, and a launch must not
 * stamp over that. An existing profile is edited line by line, so a setting the
 * player chose that this launcher does not manage survives untouched.
 *
 * Two limits worth stating plainly:
 *   * gbcllr's rewind is a fixed 300-frame ring inside the engine -- five
 *     seconds at 60 Hz -- not rr::rewindDepthForSeconds; the roulette's depth
 *     setting cannot lengthen it.
 *   * Its shortcuts are Escape (close), Backspace (hold to rewind), F5 (save
 *     state) and F8 (load state); `shortcuts 0` disables all four.
 */
/* Whether *any* window this app owns may sit above the game.
 *
 * Two settings, because they answer different questions. "Keep the run panel
 * above the game" says what the player wants for the panel; "never keep any
 * window above the game" says they do not want the behaviour at all. The second
 * wins, which is the point of asking: a player who turns it on should not have
 * to also remember the first checkbox, and should not be surprised later by a
 * window that stayed on top because it was on in another tab.
 *
 * The game windows themselves never ask to be on top -- they are plain SDL
 * windows -- so this really is the whole of the app's always-on-top behaviour. */
bool configuredAnyWindowOnTop() {
    const QSettings settings;
    if (settings.value("graphics/neverOnTop", false).toBool()) return false;
    return settings.value("graphics/runPanelOnTop", true).toBool();
}

/* Whether every game window carries one constant name for a capture tool.
 *
 * Read from settings rather than from the *Window's member for the same reason
 * configuredRunPanelOnTop() is: the settings dialog lives on MainWindow, but the
 * process that needs the answer is started by RunWindow's launch path. Keeping
 * one authority (the settings file) is what stops the two from disagreeing after
 * the app is restarted with a different preference. */
bool configuredUnanimousGameWindowTitle() {
    return QSettings().value("graphics/unanimousGameWindowTitle", false).toBool();
}

QString gameboyProfileDirectory(const rr::Game& game) {
    return appDataRoot() + "/gameboy/" + qs(game.id);
}

/* The cheat list the engine re-reads while the game runs.
 *
 * One file per cartridge, inside the profile, because the engine's live re-read
 * is what makes a timed reward work at all: the file is rewritten when
 * invincibility is granted and rewritten empty when it expires, and the engine
 * notices on its next frame. Writing it at launch only would make every reward
 * need a restart.
 *
 * Empty is a real state, not an absent one: the engine switches its cheat
 * register off for an empty file, which is exactly "the reward has ended". */
QString gameboyCheatListPath(const rr::Game& game) {
    return gameboyProfileDirectory(game) + QStringLiteral("/codes.txt");
}

bool writeGameboyCheatList(const rr::Game& game, bool invincible, QString& error) {
    const QString path = gameboyCheatListPath(game);
    const std::string codes = invincible ? rr::gameGenieCodeList(game.title) : std::string();
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Text)) {
        error = "Could not open the Game Boy cheat list for writing.";
        return false;
    }
    const QByteArray bytes = QByteArray::fromStdString(codes);
    if (output.write(bytes) != bytes.size() || !output.commit()) {
        error = "Could not save the Game Boy cheat list.";
        return false;
    }
    return true;
}

bool prepareGameboyProfile(const rr::Game& game, bool rewindEnabled, QString& error) {
    const QString profile = gameboyProfileDirectory(game);
    if (!QDir().mkpath(profile)) {
        error = "Could not create the Game Boy profile directory.";
        return false;
    }
    const QString path = profile + "/desktop.cfg";
    /* The number gbcllr plays at is the *master* slider, scaled by this game's
     * boost -- the same two settings every other console honours. Writing the
     * per-game boost alone was the bug: moving the master slider did nothing to
     * a Game Boy game, because 100% of 100% is still 100%.
     *
     * Both ends matter. The roulette allows a per-game boost up to 300% because
     * the NES and SNES runners scale digitally; gbcllr's profile is a
     * SDL_mixer-style 0..100, so the product is clamped to 100 -- but the
     * perceptual curve the other consoles use is applied first, so a Game Boy
     * game at 50% is as quiet as an NES game at 50%, and the mute switch
     * silences it. */
    const int volume = std::clamp(
        qRound(100.0 * perceptualLinearVolume(configuredCueVolumePercent(),
                                              configuredMasterMuted()) *
               (static_cast<double>(configuredGameVolumePercent(qs(game.id))) / 100.0)),
        0, 100);
    const QString shortcuts = rewindEnabled ? QStringLiteral("1") : QStringLiteral("0");
    QStringList lines;
    if (QFileInfo::exists(path)) {
        QFile existing(path);
        if (existing.open(QIODevice::ReadOnly | QIODevice::Text)) {
            lines = QString::fromUtf8(existing.readAll()).split(QLatin1Char('\n'));
            if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
        }
    }
    if (lines.isEmpty()) {
        lines = {
            QStringLiteral("gbcllr-desktop 1"),
            QStringLiteral("scale 4"),
            QStringLiteral("fullscreen 0"),
            QStringLiteral("volume ") + QString::number(volume),
            QStringLiteral("audio 1"),
            QStringLiteral("linear 0"),
            QStringLiteral("shortcuts ") + shortcuts,
            QStringLiteral("skip_launcher 1"),
            /* 3 is "keyboard and pad together" -- the engine patch. Writing it
             * explicitly matters: the engine's own default is 1 (keyboard), so
             * a controller would be ignored and the player would be told
             * nothing. A profile that already exists keeps whatever it says,
             * which is why the same line is set in the edit branch below. */
            QStringLiteral("source 3"),
            /* The engine boots a DMG cartridge in monochrome unless it is asked
             * for colour, and gbcllr's own launcher is where a player would
             * normally tick that box; the roulette autostarts, so it is set
             * here. `enabled 1` switches the presentation layer on, `palette`
             * picks its colourisation option and `correction` its gamma.
             *
             * Palette 1 is gbcllr's "DMG" entry -- the four-shade green the
             * original hardware's LCD is remembered for. Palette 0 is "Native /
             * authentic", which is a pass-through and therefore looks untouched
             * on a monochrome cartridge. The player can change either in the
             * engine's in-game menu; this file is not rewritten over that. */
            QStringLiteral("presentation_enabled 1"),
            QStringLiteral("presentation_palette 1"),
            QStringLiteral("presentation_correction 0"),
            /* No `keys` or `shortcut_keys` line on purpose. gbcllr's
             * DesktopConfig already sets its own defaults (arrows, Z and X,
             * Return, Right Shift) and only overrides them when the file names
             * them, so leaving them out is both correct and immune to this
             * launcher hardcoding a scancode that does not match the engine's
             * build of SDL. */
        };
    } else {
        auto setLine = [&lines](const QString& key, const QString& value) {
            const QString prefix = key + QLatin1Char(' ');
            for (QString& line : lines) {
                if (line.startsWith(prefix)) { line = prefix + value; return; }
            }
            lines << prefix + value;
        };
        setLine(QStringLiteral("volume"), QString::number(volume));
        setLine(QStringLiteral("shortcuts"), shortcuts);
        setLine(QStringLiteral("skip_launcher"), QStringLiteral("1"));
        /* Unconditionally, because the reason a controller did not work is a
         * profile that says 1. A player who deliberately chose keyboard-only in
         * the engine's own menu would be overruled -- which is the trade this
         * fix makes, and the alternative is a controller that silently does
         * nothing. */
        setLine(QStringLiteral("source"), QStringLiteral("3"));
    }
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Text)) {
        error = "Could not open the Game Boy profile for writing.";
        return false;
    }
    const QByteArray bytes = (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    if (output.write(bytes) != bytes.size() || !output.commit()) {
        error = "Could not save the Game Boy profile.";
        return false;
    }
    return true;
}

void prepareConsoleAudioAndRewindConfig(const rr::Game& game, const QString& executableDirectory,
                                        bool rewindEnabled, int rewindSeconds) {
    const int globalVolume = configuredCueVolumePercent();
    const int depth = rr::rewindDepthForSeconds(rewindSeconds);
    const int interval = rr::kRewindCaptureIntervalFrames;
    QString writeErr;
    if (game.console == "SNES") {
        const QString snesConfigPath = executableDirectory + "/config.ini";
        const QList<QPair<QString, QString>> soundValues{
            {QStringLiteral("Volume"), QString::number(globalVolume)},
        };
        const QList<QPair<QString, QString>> rewindValues{
            {QStringLiteral("Enabled"), QString::number(rewindEnabled ? 1 : 0)},
            {QStringLiteral("Depth"), QString::number(depth)},
            {QStringLiteral("Interval"), QString::number(interval)},
        };
        const QList<QPair<QString, QString>> keyMapValues{
            {QStringLiteral("SaveStateMenu"), QStringLiteral("F7")},
            {QStringLiteral("Rewind"), QStringLiteral("F8")},
            {QStringLiteral("Load"), QStringLiteral("F1,F2,F3,F4,F5,F6,F11,F12,F9,F10")},
        };
        if (!writeIniMappingSection(snesConfigPath, QStringLiteral("Sound"), soundValues, writeErr) ||
            !writeIniMappingSection(snesConfigPath, QStringLiteral("Rewind"), rewindValues, writeErr) ||
            !writeIniMappingSection(snesConfigPath, QStringLiteral("KeyMap"), keyMapValues, writeErr)) {
            writeDiagnosticMessage(QStringLiteral("SNES settings %1 could not be updated: %2")
                                       .arg(snesConfigPath, writeErr),
                                   "launcher", true);
        }
    } else if (game.console == "Genesis") {
        const QString genesisConfigPath = executableDirectory + "/settings.ini";
        const QList<QPair<QString, QString>> audioValues{
            {QStringLiteral("volume"), QString::number(globalVolume)},
        };
        const QList<QPair<QString, QString>> rewindValues{
            {QStringLiteral("enabled"), QString::number(rewindEnabled ? 1 : 0)},
            {QStringLiteral("depth"), QString::number(depth)},
            {QStringLiteral("interval"), QString::number(interval)},
        };
        if (!writeIniMappingSection(genesisConfigPath, QStringLiteral("audio"), audioValues, writeErr) ||
            !writeIniMappingSection(genesisConfigPath, QStringLiteral("rewind"), rewindValues, writeErr)) {
            writeDiagnosticMessage(QStringLiteral("Genesis settings %1 could not be updated: %2")
                                       .arg(genesisConfigPath, writeErr),
                                   "launcher", true);
        }
    }
}

QString gameCardStyle() {
    return QStringLiteral("QFrame#card{background:#1d2b3d;border:0;border-left:3px solid #c5f36b;border-radius:0;}");
}
QString runWindowStyleSheet(const QString& bg) {
    return QStringLiteral(
        "QDialog{background:%1;color:#f4f1e9;} QLabel{color:#f4f1e9;}"
        "QPushButton{background:#344960;border:0;color:#deddd7;border-radius:0;padding:12px 14px;font-size:12px;font-weight:700;letter-spacing:.5px;min-height:34px;}"
        "QPushButton:hover{background:#405c73;color:#c5f36b;}"
        "QPushButton#primary{background:#c5f36b;color:#171a14;border:0;} QPushButton#primary:hover{background:#d7ff7c;color:#171a14;}"
        "QPushButton#loseLife{background:#4a2531;color:#f3a8b8;border:0;} QPushButton#loseLife:hover{background:#663041;color:#ffd0da;}"
        "QPushButton#rewind{background:#2d4a46;color:#c5f36b;border:0;} QPushButton#rewind:hover{background:#3a605b;color:#e4ff9e;}"
        "QPushButton#reopen{background:#344960;border:0;color:#c5f36b;border-radius:0;padding:6px 9px;font-size:10px;font-weight:700;}"
        "QPushButton#reopen:hover{background:#c5f36b;color:#171a14;}").arg(bg);
}
void styleInput(QWidget* widget) {
    widget->setStyleSheet("QSpinBox,QLineEdit,QComboBox{background:#162234;border:1px solid #3b526c;border-radius:0;color:#c5f36b;padding:8px;font:12px sans-serif;min-height:30px;} QSpinBox::up-button,QSpinBox::down-button{width:20px;border:0;} QComboBox::drop-down{border:0;width:22px;} QComboBox QAbstractItemView{background:#1d2b3d;color:#c5f36b;selection-background-color:#33594e;border:1px solid #3b526c;}");
}
void styleCompactNumber(QSpinBox* spin, int width, int fontSize) {
    styleInput(spin);
    spin->setAlignment(Qt::AlignCenter);
    spin->setFixedWidth(width);
    spin->setStyleSheet(spin->styleSheet() + QString(" QSpinBox{padding:3px;font-size:%1px;font-weight:700;} QSpinBox::up-button,QSpinBox::down-button{width:14px;}").arg(fontSize));
}

/* A number field that only accepts the wheel once it has keyboard focus.
 *
 * A plain QSpinBox changes its value when the pointer happens to scroll over
 * it, even while another control is being used. The settings pages are long
 * and scrollable, so merely moving through them could silently change a run
 * rule. Requiring focus keeps wheel scrolling as navigation and leaves the
 * arrows, keyboard and click-to-edit paths untouched. */
class WheelSafeSpinBox final : public QSpinBox {
public:
    explicit WheelSafeSpinBox(QWidget* parent = nullptr) : QSpinBox(parent) {
        /* StrongFocus means click and Tab, never the wheel. */
        setFocusPolicy(Qt::StrongFocus);
    }

protected:
    void wheelEvent(QWheelEvent* event) override {
        if (!hasFocus()) {
            event->ignore();
            return;
        }
        QSpinBox::wheelEvent(event);
    }
};
enum class RunMode { ClassicHearts = 0, SoftcoreMedals = 1 };

/* A heart at unit scale: two lobes and a point, drawn in a 1x1 box so the row
 * can scale it to whatever size fits. */
QPainterPath heartUnitPath() {
    QPainterPath path;
    path.moveTo(0.5, 0.98);
    path.cubicTo(0.12, 0.66, 0.0, 0.42, 0.06, 0.24);
    path.cubicTo(0.12, 0.04, 0.36, 0.02, 0.5, 0.20);
    path.cubicTo(0.64, 0.02, 0.88, 0.04, 0.94, 0.24);
    path.cubicTo(1.0, 0.42, 0.88, 0.66, 0.5, 0.98);
    path.closeSubpath();
    return path;
}

/* The live-run hearts. Drawn rather than set as text so the row can carry the
 * whole range: a run can hold up to twenty, and a fixed glyph size either
 * overflows the panel at twenty or looks lost at one. Each heart is as tall as
 * the row allows, and once the count no longer fits the width they shrink
 * together -- at twenty the row is full edge to edge, with fewer they stay
 * large and left-aligned. Hearts already spent are drawn as outlines. */
class HeartsWidget final : public QWidget {
public:
    static constexpr int kMaxHearts = 20;

    explicit HeartsWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMinimumHeight(30);
    }

    /* `total` is the run's starting hearts and `filled` how many remain; the
     * pair is capped at kMaxHearts so a larger setting cannot grow the row
     * without bound. */
    void setHearts(int filled, int total) {
        const int shown = std::clamp(total, 0, kMaxHearts);
        const int alive = std::clamp(filled, 0, shown);
        if (shown == shown_ && alive == alive_) return;
        shown_ = shown;
        alive_ = alive;
        setToolTip(shown > 0 ? QStringLiteral("%1 of %2 hearts remaining").arg(alive).arg(shown) : QString());
        update();
    }

    QSize sizeHint() const override { return QSize(240, 46); }

protected:
    void paintEvent(QPaintEvent*) override {
        if (shown_ <= 0) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        /* A third of a heart between hearts, so twenty of them land on the full
         * width and anything fewer keeps a readable gap. */
        const qreal row = std::min<qreal>(height(), 46.0);
        const qreal fit = width() / (shown_ + (shown_ - 1) / 3.0);
        const qreal size = std::max<qreal>(6.0, std::min<qreal>(row, std::min<qreal>(40.0, fit)));
        const qreal gap = std::max<qreal>(2.0, size / 3.0);
        const qreal top = (height() - size) / 2.0;
        static const QPainterPath heart = heartUnitPath();
        const QColor full(0xff, 0x78, 0x86);
        const QColor spent(0xff, 0x78, 0x86, 0x50);
        for (int i = 0; i < shown_; ++i) {
            painter.save();
            painter.translate(i * (size + gap), top);
            painter.scale(size, size);
            if (i < alive_) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(full);
            } else {
                QPen pen(spent, 1.4);
                pen.setCosmetic(true);
                painter.setPen(pen);
                painter.setBrush(Qt::NoBrush);
            }
            painter.drawPath(heart);
            painter.restore();
        }
    }

private:
    int shown_ = 0;
    int alive_ = 0;
};

QString medalTierName(int tier) {
    switch (tier) {
    case 1: return QStringLiteral("BRONZE");
    case 2: return QStringLiteral("SILVER");
    case 3: return QStringLiteral("GOLD");
    default: return QStringLiteral("—");
    }
}
int bestSoftcoreMedal(const QString& gameId) {
    QSettings settings;
    return std::clamp(settings.value("softcore/medals/" + gameId, 0).toInt(), 0, 3);
}

QString checkpointMetadataPath() { return appDataRoot() + "/run-checkpoint.json"; }
void clearRunCheckpoint() {
    QString statePath;
    QFile file(checkpointMetadataPath());
    if (file.open(QIODevice::ReadOnly)) {
        statePath = QJsonDocument::fromJson(file.readAll()).object().value("statePath").toString();
        file.close();
    }
    QFile::remove(checkpointMetadataPath());
    const QFileInfo info(statePath);
    if (!statePath.isEmpty() && info.absolutePath() == QDir(appDataRoot()).absolutePath() &&
        info.fileName().startsWith("run-checkpoint-") && info.fileName().endsWith(".state")) {
        QFile::remove(statePath);
    }
}
QString runHistoryPath() { return appDataRoot() + "/run-history.tsv"; }
std::vector<rr::RunHistoryEntry> loadRunHistory() {
    QFile file(runHistoryPath());
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray bytes = file.readAll();
    return rr::parseRunHistory(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}
bool saveRunHistory(const std::vector<rr::RunHistoryEntry>& entries) {
    if (!QDir().mkpath(appDataRoot())) return false;
    QSaveFile file(runHistoryPath());
    const std::string encoded = rr::serializeRunHistory(entries);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const QByteArray bytes(encoded.data(), static_cast<qsizetype>(encoded.size()));
    return file.write(bytes) == bytes.size() && file.commit();
}
void appendRunHistoryEntry(rr::RunHistoryEntry entry) {
    auto entries = loadRunHistory();
    entries.push_back(std::move(entry));
    saveRunHistory(entries);
}
bool writeRunCheckpoint(const std::vector<rr::Game>& games, int goal, int startingLives, int lives,
                        const QString& seed, rr::RunSettings settings, std::size_t stage, int levelsCleared,
                        bool blindMode, qint64 elapsedMs, const QString& statePath, QString& error) {
    QJsonArray entries;
    for (const auto& game : games)
        entries.append(QJsonObject{{"id", qs(game.id)}, {"weight", game.selectionWeight}});
    const QJsonObject root{{"version", 2}, {"games", entries}, {"goal", goal},
        {"startingLives", startingLives}, {"lives", lives}, {"levelsCleared", levelsCleared}, {"seed", seed},
        {"rampStyle", static_cast<int>(settings.rampStyle)}, {"stage", static_cast<qint64>(stage)},
        {"blind", blindMode}, {"elapsedMs", elapsedMs}, {"statePath", statePath}};
    QString previousStatePath;
    QFile oldMetadata(checkpointMetadataPath());
    if (oldMetadata.open(QIODevice::ReadOnly)) {
        previousStatePath = QJsonDocument::fromJson(oldMetadata.readAll()).object().value("statePath").toString();
        oldMetadata.close();
    }
    QSaveFile file(checkpointMetadataPath());
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        error = "Could not save the run checkpoint metadata.";
        return false;
    }
    const QFileInfo previousInfo(previousStatePath);
    if (previousStatePath != statePath && previousInfo.absolutePath() == QDir(appDataRoot()).absolutePath() &&
        previousInfo.fileName().startsWith("run-checkpoint-") && previousInfo.fileName().endsWith(".state"))
        QFile::remove(previousStatePath);
    return true;
}

class RunWindow final : public QDialog {
public:
    RunWindow(const std::vector<rr::Game>& games, const std::vector<std::size_t>& selected,
              int goal, int startingLives, const QString& seed, const rr::RunSettings& runSettings,
              QWidget* parent = nullptr, bool blindMode = false, std::size_t resumeStage = 0,
              int resumeLives = -1, QString resumeStatePath = {}, qint64 elapsedMs = 0,
              RunMode mode = RunMode::ClassicHearts, int survivalTargetSeconds = 300,
              int resumeLevelsCleared = -1, bool practiceMode = false)
        : QDialog(nullptr, Qt::Window), stage_(resumeStage),
          levelsCleared_(resumeLevelsCleared < 0 ? std::min(static_cast<int>(resumeStage), goal) : resumeLevelsCleared),
          goal_(goal), startingLives_(startingLives), lives_(resumeLives < 0 ? startingLives : resumeLives),
          seed_(seed), blindMode_(blindMode), practiceMode_(practiceMode), runSettings_(runSettings), mode_(mode),
          survivalTargetSeconds_(survivalTargetSeconds),
          tetrisTimeLimitSeconds_(std::clamp(QSettings().value("tetris/timeLimitSeconds", 180).toInt(), 30, 600)),
          tetrisGoalLines_(std::clamp(QSettings().value("tetris/goalLines", 10).toInt(), 1, 100)),
          resumeStatePath_(std::move(resumeStatePath)), elapsedMs_(elapsedMs),
          experimentalAutoAdvance_(configuredAutoAdvanceEnabled()) {
        Q_UNUSED(parent);
        for (auto index : selected) games_.push_back(games.at(index));
        const int retryStages = mode_ == RunMode::ClassicHearts ? std::max(0, startingLives_ - 1) : 0;
        stages_ = rr::makeRun(games_, allIndexes(), goal_, ss(seed_), runSettings, retryStages);
        setWindowTitle(practiceMode_ ? QStringLiteral("Retro Roulette · Solo practice")
                                     : QStringLiteral("Retro Roulette · Live run"));
        setOnTop(configuredAnyWindowOnTop());
        QSettings soundSettings;
        levelClearedSoundPath_ = soundSettings.value("soundboard/level-cleared").toString();
        lifeLostSoundPath_ = soundSettings.value("soundboard/life-lost").toString();
        runWonSoundPath_ = soundSettings.value("soundboard/run-won").toString();
        const qreal cueVolume = perceptualLinearVolume(configuredCueVolumePercent(), configuredMasterMuted());
        clearSoundOutput_.setVolume(cueVolume);
        lostLifeSoundOutput_.setVolume(cueVolume);
        runWonSoundOutput_.setVolume(cueVolume);
        clearSoundPlayer_.setAudioOutput(&clearSoundOutput_);
        lostLifeSoundPlayer_.setAudioOutput(&lostLifeSoundOutput_);
        runWonSoundPlayer_.setAudioOutput(&runWonSoundOutput_);
        invincibilityEnabled_ = false;
        invincibilityTitles_.clear();
        /* The explicit "always start compact" preference wins; without it,
         * keep remembering the last manual compact toggle. */
        compactMode_ = soundSettings.value(
            "ui/startCompactRun",
            soundSettings.value("ui/runCompactMode", false)).toBool();
        audioDrawerOpen_ = soundSettings.value("ui/runAudioDrawerOpen", false).toBool();
        setMinimumWidth(compactMode_ ? 440 : 680);
        setWindowOpacity(std::clamp(soundSettings.value("ui/runPanelOpacity", 100).toInt(), 60, 100) / 100.0);
        setStyleSheet(runWindowStyleSheet(QStringLiteral("#141e2d")));
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(23, 20, 23, 20);
        root->setSpacing(13);

        auto* top = new QHBoxLayout;
        auto* logo = new QLabel(practiceMode_ ? "RETRO ROULETTE · PRACTICE" : "RETRO ROULETTE");
        logo->setStyleSheet("color:#c5f36b;font-weight:800;letter-spacing:2px;font-size:11px;");
        top->addWidget(logo);
        top->addStretch();
        const QString pillBtnStyle = QStringLiteral(
            "QPushButton{background:#1b293b;border:1px solid #2b3f57;color:#b9c4d1;padding:2px 8px;font-size:10px;font-weight:700;min-height:20px;}"
            "QPushButton:hover{color:#c5f36b;border-color:#c5f36b;}"
            "QPushButton:checked{background:#23364c;color:#c5f36b;border-color:#c5f36b;}");
        muteCuesButton_ = new QPushButton("🔊 CUES");
        muteCuesButton_->setToolTip("Mute or unmute Retro Roulette soundboard cues during this run (F10).");
        muteCuesButton_->setStyleSheet(pillBtnStyle);
        connect(muteCuesButton_, &QPushButton::clicked, this, [this] { toggleCueMute(); });
        audioToggleButton_ = new QPushButton("🔊 100% ▾");
        audioToggleButton_->setCheckable(true);
        audioToggleButton_->setChecked(audioDrawerOpen_);
        audioToggleButton_->setToolTip("Show or hide live Master Volume, Auto-Level, and Game Boost controls (Alt+A).");
        audioToggleButton_->setStyleSheet(pillBtnStyle);
        connect(audioToggleButton_, &QPushButton::toggled, this, [this](bool open) {
            setAudioDrawerOpen(open);
        });
        compactToggleButton_ = new QPushButton(compactMode_ ? "⊞ FULL" : "⊟ COMPACT");
        compactToggleButton_->setCheckable(true);
        compactToggleButton_->setChecked(compactMode_);
        compactToggleButton_->setToolTip("Toggle compact HUD mode for comfortable side-by-side play (F11).");
        compactToggleButton_->setStyleSheet(pillBtnStyle);
        connect(compactToggleButton_, &QPushButton::toggled, this, [this](bool compact) {
            applyCompactLayout(compact);
        });
        seedLabel_ = new QLabel;
        seedLabel_->setStyleSheet("color:#878b94;font-family:monospace;font-size:10px;");
        copySeedButton_ = new QPushButton("COPY");
        copySeedButton_->setToolTip("Copy this run's seed to your clipboard.");
        copySeedButton_->setStyleSheet("QPushButton{background:#1b293b;border:1px solid #2b3f57;color:#c5f36b;padding:2px 7px;font-size:9px;font-weight:800;min-height:18px;} QPushButton:hover{background:#2a3c52;}");
        copySeedButton_->setVisible(!blindMode_);
        connect(copySeedButton_, &QPushButton::clicked, this, [this] {
            QApplication::clipboard()->setText(seed_);
            if (copySeedButton_) {
                copySeedButton_->setText("COPIED!");
                QTimer::singleShot(1400, this, [this] {
                    if (copySeedButton_) copySeedButton_->setText("COPY");
                });
            }
            if (statusLabel_) statusLabel_->setText("Seed copied to clipboard: " + seed_);
        });
        top->addWidget(muteCuesButton_);
        top->addSpacing(4);
        top->addWidget(audioToggleButton_);
        top->addSpacing(4);
        top->addWidget(compactToggleButton_);
        top->addSpacing(6);
        top->addWidget(seedLabel_);
        top->addWidget(copySeedButton_);
        root->addLayout(top);

        /* The level and the game on the left, the run clock on the right. */
        auto* header = new QHBoxLayout;
        header->setSpacing(18);
        auto* heading = new QVBoxLayout;
        heading->setSpacing(3);
        levelLabel_ = new QLabel;
        levelLabel_->setStyleSheet("color:#c5f36b;font-size:13px;font-weight:800;letter-spacing:2px;");
        titleLabel_ = new QLabel;
        titleLabel_->setTextFormat(Qt::PlainText);
        titleLabel_->setStyleSheet("font-size:32px;font-weight:800;letter-spacing:-1px;");
        titleLabel_->setWordWrap(true);
        targetStageLabel_ = new QLabel;
        targetStageLabel_->setTextFormat(Qt::PlainText);
        targetStageLabel_->setWordWrap(true);
        targetStageLabel_->setStyleSheet(
            "background:#1b2d27;border-left:3px solid #c5f36b;color:#ebf8cc;"
            "padding:6px 10px;font-size:13px;font-weight:800;letter-spacing:.3px;");
        subtitleLabel_ = new QLabel;
        subtitleLabel_->setStyleSheet("color:#9da1a8;font-size:12px;");
        subtitleLabel_->setWordWrap(true);
        nextStageLabel_ = new QLabel;
        nextStageLabel_->setTextFormat(Qt::PlainText);
        nextStageLabel_->setWordWrap(true);
        nextStageLabel_->setStyleSheet(
            "background:#182436;border-left:2px solid #486484;color:#9eb8d4;"
            "padding:4px 8px;font-size:11px;font-weight:700;");
        heading->addWidget(levelLabel_);
        heading->addWidget(titleLabel_);
        heading->addWidget(targetStageLabel_);
        heading->addWidget(subtitleLabel_);
        heading->addWidget(nextStageLabel_);
        header->addLayout(heading, 1);
        auto* clockColumn = new QVBoxLayout;
        clockColumn->setSpacing(1);
        timeLabel_ = new QLabel("00:00");
        timeLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        timeLabel_->setStyleSheet("color:#c5f36b;font-family:monospace;font-size:36px;font-weight:800;letter-spacing:-1px;");
        timerCaption_ = new QLabel;
        timerCaption_->setAlignment(Qt::AlignRight);
        timerCaption_->setStyleSheet("color:#6f7683;font-family:monospace;font-size:10px;letter-spacing:1px;");
        stageClockLabel_ = new QLabel("STAGE 00:00");
        stageClockLabel_->setAlignment(Qt::AlignRight);
        stageClockLabel_->setStyleSheet("color:#9eb0c4;font-family:monospace;font-size:10px;font-weight:700;letter-spacing:.6px;");
        medalLabel_ = new QLabel;
        medalLabel_->setStyleSheet("color:#e5c15b;font-size:10px;font-weight:800;letter-spacing:1px;");
        medalLabel_->setAlignment(Qt::AlignRight);
        clockColumn->addWidget(timeLabel_);
        clockColumn->addWidget(timerCaption_);
        clockColumn->addWidget(stageClockLabel_);
        clockColumn->addWidget(medalLabel_);
        clockColumn->addStretch();
        header->addLayout(clockColumn);
        root->addLayout(header);

        progress_ = new QProgressBar;
        progress_->setTextVisible(false);
        progress_->setFixedHeight(5);
        progress_->setStyleSheet("QProgressBar{background:#26384d;border:0;border-radius:0;} QProgressBar::chunk{background:#c5f36b;border-radius:0;}");
        root->addWidget(progress_);
        heartsWidget_ = new HeartsWidget;
        heartsWidget_->setHearts(lives_, startingLives_);
        root->addWidget(heartsWidget_);
        twitchAlertLabel_ = new QLabel;
        twitchAlertLabel_->setAlignment(Qt::AlignCenter);
        twitchAlertLabel_->setStyleSheet("background:#c5f36b;color:#141a12;padding:9px;font-weight:800;letter-spacing:1px;");
        twitchAlertLabel_->hide();
        root->addWidget(twitchAlertLabel_);
        twitchAlertTimer_.setSingleShot(true);
        connect(&twitchAlertTimer_, &QTimer::timeout, this, [this] { twitchAlertLabel_->hide(); });

        reopenButton_ = new QPushButton("↻  REOPEN GAME");
        reopenButton_->setObjectName("reopen");
        reopenButton_->setToolTip("Reopen the current game if its window was closed.");
        reopenButton_->hide();
        /* The status line sits on its own row, hard right, above the actions. */
        statusLabel_ = new QLabel("Game ready");
        statusLabel_->setStyleSheet("color:#92969e;font-size:10px;");
        statusLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        statusLabel_->setWordWrap(true);
        auto* statusRow = new QHBoxLayout;
        statusRow->addWidget(statusLabel_, 1);
        root->addLayout(statusRow);

        auto* audioCard = new QFrame;
        audioCard_ = audioCard;
        audioCard->setStyleSheet(
            "QFrame{background:#182436;border:1px solid #263950;border-left:3px solid #c5f36b;border-radius:0;}"
            "QLabel{border:0;color:#b9c4d1;font-size:10px;}"
            "QSlider::groove:horizontal{height:4px;background:#26384d;}"
            "QSlider::sub-page:horizontal{background:#c5f36b;}"
            "QSlider::handle:horizontal{background:#ebf8cc;border:1px solid #141e2d;width:11px;margin:-4px 0;}");
        auto* audioLayout = new QHBoxLayout(audioCard);
        audioLayout->setContentsMargins(10, 7, 10, 7);
        audioLayout->setSpacing(8);

        masterMuteBtn_ = new QPushButton;
        masterMuteBtn_->setCheckable(true);
        masterMuteBtn_->setToolTip("Mute or unmute all game audio and cues.");
        masterMuteBtn_->setFixedWidth(48);
        audioLayout->addWidget(masterMuteBtn_);

        auto* masterCaption = new QLabel("MASTER");
        masterCaption->setStyleSheet("border:0;color:#8fa5be;font-size:9px;font-weight:800;letter-spacing:.8px;");
        audioLayout->addWidget(masterCaption);
        masterVolSlider_ = new QSlider(Qt::Horizontal);
        masterVolSlider_->setRange(0, 100);
        masterVolSlider_->setMinimumWidth(88);
        masterVolSlider_->setToolTip("Master output volume across NES, SNES, Genesis, and cues.");
        audioLayout->addWidget(masterVolSlider_, 2);
        masterVolValue_ = new QLabel;
        masterVolValue_->setMinimumWidth(34);
        masterVolValue_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        masterVolValue_->setStyleSheet("border:0;color:#c5f36b;font-weight:800;font-size:10px;");
        audioLayout->addWidget(masterVolValue_);

        autoLevelBtn_ = new QPushButton("AUTO-LEVEL");
        autoLevelBtn_->setCheckable(true);
        autoLevelBtn_->setToolTip("Automatically normalize all games to the same perceived volume level.");
        audioLayout->addWidget(autoLevelBtn_);

        auto* gameCaption = new QLabel("GAME BOOST");
        gameCaption->setStyleSheet("border:0;color:#8fa5be;font-size:9px;font-weight:800;letter-spacing:.8px;");
        audioLayout->addWidget(gameCaption);
        gameVolSlider_ = new QSlider(Qt::Horizontal);
        gameVolSlider_->setRange(0, 300);
        gameVolSlider_->setMinimumWidth(96);
        gameVolSlider_->setToolTip("Per-game volume multiplier (0% to 300%). Saved per game and applied live.");
        audioLayout->addWidget(gameVolSlider_, 2);
        gameVolValue_ = new QLabel;
        gameVolValue_->setMinimumWidth(38);
        gameVolValue_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        gameVolValue_->setStyleSheet("border:0;color:#f4f1e9;font-weight:800;font-size:10px;");
        audioLayout->addWidget(gameVolValue_);

        gameVolResetBtn_ = new QPushButton("100%");
        gameVolResetBtn_->setToolTip("Reset this game's volume boost back to 100%.");
        gameVolResetBtn_->setFixedWidth(44);
        audioLayout->addWidget(gameVolResetBtn_);
        root->addWidget(audioCard);

        auto applyAudioFromUi = [this](bool persist) {
            if (!masterVolSlider_ || !gameVolSlider_ || !autoLevelBtn_ || !masterMuteBtn_) return;
            applyLiveAudioControls(masterVolSlider_->value(), gameVolSlider_->value(),
                                   autoLevelBtn_->isChecked(), masterMuteBtn_->isChecked(), persist);
        };
        connect(masterMuteBtn_, &QPushButton::toggled, this, [this, applyAudioFromUi](bool) {
            updateAudioPanelLabels();
            applyAudioFromUi(true);
        });
        connect(autoLevelBtn_, &QPushButton::toggled, this, [this, applyAudioFromUi](bool) {
            updateAudioPanelLabels();
            applyAudioFromUi(true);
        });
        connect(masterVolSlider_, &QSlider::valueChanged, this, [this, applyAudioFromUi](int) {
            updateAudioPanelLabels();
            applyAudioFromUi(true);
        });
        connect(gameVolSlider_, &QSlider::valueChanged, this, [this, applyAudioFromUi](int) {
            updateAudioPanelLabels();
            applyAudioFromUi(true);
        });
        connect(gameVolResetBtn_, &QPushButton::clicked, this, [this] {
            if (gameVolSlider_) gameVolSlider_->setValue(100);
        });
        syncAudioControllerFromSettings();
        audioCard_->setVisible(audioDrawerOpen_);

        auto* actions = new QHBoxLayout;
        clearButton_ = new QPushButton("✳   NEXT GAME · LEVEL CLEARED   ↗");
        clearButton_->setObjectName("primary");
        loseLifeButton_ = new QPushButton("💔  LOSE A LIFE");
        loseLifeButton_->setObjectName("loseLife");
        loseLifeButton_->setToolTip("Spend one heart and advance to the next seeded game.");
        restartButton_ = new QPushButton("↻  RESTART");
        restartButton_->setToolTip("Restart the current stage from the beginning (Ctrl+Shift+R).");
        restartButton_->setVisible(practiceMode_ || mode_ == RunMode::SoftcoreMedals);
        rewindButton_ = new QPushButton("⟲  REWIND");
        rewindButton_->setObjectName("rewind");
        rewindButton_->setToolTip("Rewind the active game (F8 / L2). Unlocked via 1337 menu.");
        rewindButton_->setVisible(false);
        rewindButton_->setEnabled(false);
        pauseButton_ = new QPushButton("Ⅱ  PAUSE");
        pauseButton_->setToolTip("Freeze emulation and audio until resumed.");
        quitButton_ = new QPushButton("QUIT");
        actions->addWidget(clearButton_, 2);
        actions->addWidget(loseLifeButton_);
        actions->addWidget(restartButton_);
        actions->addWidget(rewindButton_);
        actions->addWidget(reopenButton_);
        actions->addWidget(pauseButton_);
        actions->addWidget(quitButton_);
        root->addLayout(actions);

        postRunCard_ = new QFrame;
        postRunCard_->setStyleSheet("QFrame{background:#182436;border:1px solid #2e435b;border-left:3px solid #c5f36b;border-radius:0;}");
        auto* postRunLayout = new QVBoxLayout(postRunCard_);
        postRunLayout->setContentsMargins(12, 10, 12, 10);
        postRunLayout->setSpacing(8);
        auto* postRunHeader = new QHBoxLayout;
        postRunSummaryLabel_ = new QLabel("RUN SPLITS");
        postRunSummaryLabel_->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:800;letter-spacing:.8px;border:0;");
        copyRunSummaryBtn_ = new QPushButton("COPY SUMMARY");
        copyRunSummaryBtn_->setObjectName("secondary");
        copyRunSummaryBtn_->setMinimumHeight(28);
        copyRunSummaryBtn_->setStyleSheet("QPushButton{background:#2a3c52;border:1px solid #3c526b;color:#c5f36b;padding:4px 10px;font-size:10px;font-weight:700;min-height:26px;} QPushButton:hover{background:#374d67;}");
        connect(copyRunSummaryBtn_, &QPushButton::clicked, this, [this] {
            QApplication::clipboard()->setText(qs(rr::formatRunSummaryText(lastRecordedEntry_)));
            statusLabel_->setText("Run summary and stage splits copied to clipboard.");
        });
        playAgainBtn_ = new QPushButton("PLAY AGAIN (NEW SEED)");
        playAgainBtn_->setObjectName("primary");
        playAgainBtn_->setMinimumHeight(28);
        playAgainBtn_->setStyleSheet("QPushButton{background:#c5f36b;border:0;color:#141a12;padding:4px 10px;font-size:10px;font-weight:800;min-height:26px;} QPushButton:hover{background:#d7ff7c;}");
        playAgainBtn_->hide();
        connect(playAgainBtn_, &QPushButton::clicked, this, [this] {
            auto callback = onPlayAgain;
            skipQuitConfirmation_ = true;
            close();
            if (callback) callback();
        });
        postRunHeader->addWidget(postRunSummaryLabel_, 1);
        postRunHeader->addWidget(copyRunSummaryBtn_);
        postRunHeader->addWidget(playAgainBtn_);
        postRunLayout->addLayout(postRunHeader);
        postRunSplitsTable_ = new QTableWidget(0, 5);
        postRunSplitsTable_->setHorizontalHeaderLabels({"#", "GAME", "TARGET", "SPLIT", "RESULT"});
        postRunSplitsTable_->verticalHeader()->setVisible(false);
        postRunSplitsTable_->setSelectionMode(QAbstractItemView::NoSelection);
        postRunSplitsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        postRunSplitsTable_->setShowGrid(false);
        postRunSplitsTable_->setMaximumHeight(190);
        postRunSplitsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
        postRunSplitsTable_->setColumnWidth(0, 36);
        postRunSplitsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        postRunSplitsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        postRunSplitsTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
        postRunSplitsTable_->setColumnWidth(3, 72);
        postRunSplitsTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
        postRunSplitsTable_->setColumnWidth(4, 90);
        postRunSplitsTable_->setStyleSheet(
            "QTableWidget{background:#121b28;border:1px solid #263950;color:#e5e3dc;font-size:11px;}"
            "QHeaderView::section{background:#223346;color:#cdd7e3;border:0;border-bottom:1px solid #354b63;padding:5px 6px;font:9px sans-serif;font-weight:800;}");
        postRunLayout->addWidget(postRunSplitsTable_);
        postRunCard_->hide();
        root->addWidget(postRunCard_);

        helpLabel_ = new QLabel;
        helpLabel_->setWordWrap(true);
        helpLabel_->setStyleSheet("color:#757a83;font-size:10px;");
        root->addWidget(helpLabel_);
        if (mode_ == RunMode::SoftcoreMedals) {
            clearButton_->hide();
            loseLifeButton_->hide();
            medalLabel_->setText("NO MEDAL");
        } else {
            medalLabel_->hide();
        }

        syncRunThemeAndRewindUi();

        connect(clearButton_, &QPushButton::clicked, this, [this] { clearStage(); });
        connect(loseLifeButton_, &QPushButton::clicked, this, [this] { loseLifeAndAdvance(); });
        connect(restartButton_, &QPushButton::clicked, this, [this] { restartCurrentStage(); });
        connect(rewindButton_, &QPushButton::clicked, this, [this] { requestRewindFromUi(); });
        connect(pauseButton_, &QPushButton::clicked, this, [this] { requestPause(!paused_); });
        connect(quitButton_, &QPushButton::clicked, this, [this] { close(); });
        connect(reopenButton_, &QPushButton::clicked, this, [this] { launchCurrent(); });
        auto* runCheatShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), this);
        connect(runCheatShortcut, &QShortcut::activated, this, [this] {
            if (onOpenCheatMenu) onOpenCheatMenu();
        });
        auto* rewindShortcut = new QShortcut(QKeySequence(Qt::Key_F8), this);
        connect(rewindShortcut, &QShortcut::activated, this, [this] {
            if (rewindButton_ && rewindButton_->isVisible() && rewindButton_->isEnabled()) {
                requestRewindFromUi();
            }
        });
        auto* pauseShortcut = new QShortcut(QKeySequence(Qt::Key_F9), this);
        connect(pauseShortcut, &QShortcut::activated, this, [this] {
            if (pauseButton_ && pauseButton_->isEnabled()) requestPause(!paused_);
        });
        auto* muteShortcut = new QShortcut(QKeySequence(Qt::Key_F10), this);
        connect(muteShortcut, &QShortcut::activated, this, [this] {
            toggleCueMute();
        });
        auto* compactShortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
        connect(compactShortcut, &QShortcut::activated, this, [this] {
            if (compactToggleButton_) compactToggleButton_->toggle();
        });
        auto* audioShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_A), this);
        connect(audioShortcut, &QShortcut::activated, this, [this] {
            if (audioToggleButton_) audioToggleButton_->toggle();
        });
        auto* restartShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R), this);
        connect(restartShortcut, &QShortcut::activated, this, [this] {
            if (restartButton_ && restartButton_->isVisible() && restartButton_->isEnabled()) restartCurrentStage();
        });
        auto* clearShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
        connect(clearShortcut, &QShortcut::activated, this, [this] {
            if (clearButton_ && clearButton_->isVisible() && clearButton_->isEnabled()) clearStage();
        });
        auto* loseLifeShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backspace), this);
        connect(loseLifeShortcut, &QShortcut::activated, this, [this] {
            if (loseLifeButton_ && loseLifeButton_->isVisible() && loseLifeButton_->isEnabled()) loseLifeAndAdvance();
        });
        auto* reopenShortcut = new QShortcut(QKeySequence(Qt::Key_F5), this);
        connect(reopenShortcut, &QShortcut::activated, this, [this] {
            if (reopenButton_ && reopenButton_->isVisible() && reopenButton_->isEnabled()) launchCurrent();
        });
        connect(&clearSoundPlayer_, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString& text) { statusLabel_->setText("Custom level-clear sound failed: " + text); });
        connect(&lostLifeSoundPlayer_, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString& text) { statusLabel_->setText("Custom lost-life sound failed: " + text); });
        connect(&runWonSoundPlayer_, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString& text) { statusLabel_->setText("Custom run-won sound failed: " + text); });
        runDisplayTimer_.setInterval(250);
        connect(&runDisplayTimer_, &QTimer::timeout, this, [this] {
            updateRunTimerDisplay();
            expireGameboyInvincibility();
            if (mode_ != RunMode::SoftcoreMedals || softcoreRunFinished_) return;
            const int survivedSeconds = static_cast<int>(currentElapsedMs() / 1000);
            updateSoftcoreMedals(survivedSeconds);
            if (survivedSeconds >= survivalTargetSeconds_) finishSoftcoreRun();
        });
        updateRunTimerDisplay();
        runDisplayTimer_.start();
        startupConnectTimer_.setInterval(100);
        connect(&startupConnectTimer_, &QTimer::timeout, this, [this] {
            if (process_.state() == QProcess::NotRunning) {
                startupConnectTimer_.stop();
                return;
            }
            if (++startupConnectAttempts_ > 40) {
                startupConnectTimer_.stop();
                startupSocket_.abort();
                runnerConnected_ = false;
                debugConnectionEnabled_ = false;
                if (!resumeStatePath_.isEmpty()) {
                    stopGame();
                    statusLabel_->setText("Could not connect to restore the saved state; rebuild this native game.");
                    reopenButton_->setEnabled(true);
                    reopenButton_->show();
                    return;
                }
                const auto& stage = stages_.at(stage_);
                if (games_.at(stage.gameIndex).title == "Tetris") {
                    clearButton_->setVisible(true);
                    clearButton_->setEnabled(true);
                    clearButton_->setText("ADVANCE · TETRIS BRIDGE UNAVAILABLE");
                    statusLabel_->setText("Tetris challenge bridge unavailable · rebuild this native game; manual advance is enabled");
                } else if (games_.at(stage.gameIndex).title == "Ghosts’n Goblins (USA)" && stage.gameLevel >= 0) {
                    statusLabel_->setText(QString("Ghosts ’n Goblins · stage %1 selected automatically")
                        .arg(ghostsStageName(stage.gameLevel)));
                } else if (games_.at(stage.gameIndex).title == "Metroid" && stage.gameLevel >= 0) {
                    static const char* const areas[] = {"Brinstar", "Norfair", "Kraid", "Tourian", "Ridley"};
                    statusLabel_->setText(QString("Metroid · %1 start room selected; cross the room to an exit to clear the level")
                        .arg(QString::fromLatin1(areas[std::clamp(stage.gameLevel, 0, 4)])));
                } else if (games_.at(stage.gameIndex).title == "Ninja Gaiden" && stage.gameLevel >= 0) {
                    statusLabel_->setText(QString("Ninja Gaiden · %1 (%2/22) selected; traverse to the stage exit")
                        .arg(ninjaGaidenStageName(stage.gameLevel)).arg(stage.gameLevel + 1));
                } else if (games_.at(stage.gameIndex).title == "Mike Tyson’s Punch-Out!!" && stage.gameLevel >= 0) {
                    statusLabel_->setText(QString("Punch-Out!! · Bout %1/14 · %2")
                        .arg(stage.gameLevel + 1).arg(punchOutOpponentName(stage.gameLevel)));
                } else if (games_.at(stage.gameIndex).title == "Donkey Kong Classics" && stage.gameLevel >= 0) {
                    const QString mode = stage.gameLevel >= 2 ? QStringLiteral("Donkey Kong Jr") : QStringLiteral("Donkey Kong");
                    const QString difficulty = (stage.gameLevel % 2) == 0 ? QStringLiteral("Game A · easier") : QStringLiteral("Game B · harder");
                    statusLabel_->setText(QString("Donkey Kong Classics · %1, %2 selected automatically").arg(mode, difficulty));
                } else if (games_.at(stage.gameIndex).title == "Yoshi’s Cookie" && stage.gameLevel >= 0)
                    statusLabel_->setText("Yoshi’s Cookie · state helper unavailable; randomized round/stage could not be applied");
                else if (games_.at(stage.gameIndex).title == "Wario’s Woods" && stage.gameLevel >= 0)
                    statusLabel_->setText("Wario’s Woods · state helper unavailable; selected round could not be applied");
                else if (games_.at(stage.gameIndex).title == "Dr. Mario" && stage.gameLevel >= 0)
                    statusLabel_->setText(QString("Dr. Mario · level %1 ready; gamepad and keyboard controls are active").arg(stage.gameLevel));
                else if (games_.at(stage.gameIndex).title == "Super Mario Bros." && stage.gameLevel >= 0)
                    statusLabel_->setText(QString("Super Mario Bros. · World %1-%2 selected; gamepad and keyboard controls are active")
                        .arg(stage.gameLevel / 4 + 1).arg(stage.gameLevel % 4 + 1));
                else if (const auto* spec = games_.at(stage.gameIndex).title == "Zelda II: The Adventure of Link"
                             ? zelda2StageFor(stage.gameLevel) : nullptr)
                    statusLabel_->setText(QString("Zelda II · %1 · %2")
                        .arg(QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
                else if (const auto* spec = games_.at(stage.gameIndex).title == "Kirby’s Adventure"
                             ? kirbyStageFor(stage.gameLevel) : nullptr)
                    statusLabel_->setText(QString("Kirby’s Adventure · %1 · %2")
                        .arg(QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
                else if (const auto* spec = megaManStageFor(qs(games_.at(stage.gameIndex).title), stage.gameLevel))
                    statusLabel_->setText(QString("%1 · %2 · %3")
                        .arg(qs(games_.at(stage.gameIndex).title),
                             QString::fromLatin1(spec->name),
                             QString::fromLatin1(spec->objective)));
                else
                    statusLabel_->setText("Game running · debug connection unavailable; controls are unaffected");
                if (experimentalAutoAdvance_ && games_.at(stage.gameIndex).title != "Tetris") {
                    const QString title = qs(games_.at(stage.gameIndex).title);
                    const bool hasRamDetector =
                        (stage.gameLevel >= 0 && (title == "Pac-Man" || title == "Super Mario Bros." ||
                         title == "Wario’s Woods" || title == "Yoshi’s Cookie" || title == "Contra" ||
                         title == "Dr. Mario" || title == "Zelda II: The Adventure of Link" ||
                         title == "Kirby’s Adventure" || isMegaManTitle(title))) ||
                        title == "Castlevania";
                    statusLabel_->setText(statusLabel_->text() + (hasRamDetector
                        ? " · RAM clear detector unavailable; clear manually"
                        : " · screenshot detector unavailable; clear manually"));
                }
                return;
            }
            if (startupSocket_.state() == QAbstractSocket::UnconnectedState)
                startupSocket_.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(startupPort_));
        });
        levelPollTimer_.setInterval(200);
        levelPollTimer_.setTimerType(Qt::PreciseTimer);
        sceneAutoAdvanceTimer_.setInterval(2500);
        connect(&sceneAutoAdvanceTimer_, &QTimer::timeout, this, [this] { requestSceneAutoAdvanceScreenshot(); });
        connect(&levelPollTimer_, &QTimer::timeout, this, [this] {
            pollResearchRamCompletion();
            pollPacManCompletion();
            pollSuperMarioBrosCompletion();
            pollDrMarioCompletion();
            pollZelda2Completion();
            pollKirbyCompletion();
            pollNinjaGaidenCompletion();
            pollMegaManCompletion();
            pollSonicCompletion();
            pollYoshiMode();
            pollWarioMode();
            pollTetrisChallenge();
        });
#ifdef Q_OS_WIN
        connect(&gameWindowTrackTimer_, &QTimer::timeout, this, [this] { trackGameWindow(); });
#endif
        tetrisCountdownTimer_.setInterval(1000);
        connect(&tetrisCountdownTimer_, &QTimer::timeout, this, [this] {
            if (!tetrisChallengeMonitoring_ || !tetrisTimerStarted_ || paused_ || tetrisGameOverPending_) return;
            if (tetrisSecondsRemaining_ > 0) --tetrisSecondsRemaining_;
            updateRunTimerDisplay();
            sendTetrisOverlay(true);
            if (tetrisSecondsRemaining_ <= 0) handleTetrisTimeout();
        });
        tetrisGameOverTimer_.setSingleShot(true);
        connect(&tetrisGameOverTimer_, &QTimer::timeout, this, [this] {
            if (!tetrisGameOverPending_) return;
            tetrisGameOverPending_ = false;
            sendTetrisOverlay(false);
            tetrisChallengeMonitoring_ = false;
            loseTetrisLifeAndAdvance();
        });
        warioStartDelayTimer_.setSingleShot(true);
        connect(&warioStartDelayTimer_, &QTimer::timeout, this, [this] {
            if (!warioHoldActive_ || warioStartPhase_ != 2 || warioTopState_ >= 2 ||
                startupSocket_.state() != QAbstractSocket::ConnectedState) return;
            sendVerifiedCheat("POKE 7B50 00", QStringLiteral("Wario’s Woods round %1").arg(warioExpectedRound_ + 1));
            sendVerifiedCheat("POKE 6292 17", QStringLiteral("Wario’s Woods round %1").arg(warioExpectedRound_ + 1));
            warioStartPhase_ = 3;
            writeDiagnosticMessage("Wario’s Woods: round-select delay elapsed; poked $7B50=00 and $6292=17");
        });
        yoshiStartupDelayTimer_.setSingleShot(true);
        connect(&yoshiStartupDelayTimer_, &QTimer::timeout, this, [this] {
            if (!yoshiHoldsActive_ ||
                startupSocket_.state() != QAbstractSocket::ConnectedState) return;
            yoshiStartupReady_ = true;
            pollYoshiMode();
        });
        yoshiVisualReleaseTimer_.setSingleShot(true);
        connect(&yoshiVisualReleaseTimer_, &QTimer::timeout, this, [this] {
            if (!yoshiVisualHoldActive_ || process_.state() == QProcess::NotRunning ||
                startupSocket_.state() != QAbstractSocket::ConnectedState) return;
            sendDebugRequest(QJsonObject{{"cmd", "visual_hold"}, {"hold", false}});
            yoshiVisualHoldActive_ = false;
            const auto& stage = stages_.at(stage_);
            statusLabel_->setText(yoshiCompletionMonitoring_
                ? QString("Yoshi’s Cookie · Round %1 / Stage %2 ready · watching for stage-clear RAM")
                    .arg(stage.gameLevel / 10 + 1).arg(stage.gameLevel % 10 + 1)
                : QString("Yoshi’s Cookie · Round %1 / Stage %2 ready")
                    .arg(stage.gameLevel / 10 + 1).arg(stage.gameLevel % 10 + 1));
        });
        connect(&startupSocket_, &QTcpSocket::connected, this, [this] {
            startupConnectTimer_.stop();
            runnerConnected_ = true;
            pushLiveAudioToConnectedRunner();
            /* Ask one question we know the answer to, before any stage depends
             * on the channel. A socket that connects and then never answers is
             * indistinguishable from a game that ignores its effects and its
             * round select, and that is exactly the state these reports
             * describe: "it starts and is playable, and nothing happens".
             * Naming the result in the log turns that into one line. */
            if (stage_ < stages_.size()) {
                const auto& probeStage = stages_.at(stage_);
                const QString probeTitle = qs(games_.at(probeStage.gameIndex).title);
                const int probeId = sendDebugRequest(QJsonObject{{"cmd", "ping"}});
                cheatRequestCallbacks_.insert(probeId, [probeTitle](const QJsonObject& response) {
                    if (!response.value("ok").toBool(true)) {
                        writeDiagnosticMessage(QString("%1: the runner answered the launch probe with an error: %2")
                            .arg(probeTitle, response.value("err").toString("none")), "launcher", true);
                        return;
                    }
                    writeDiagnosticMessage(QString("%1: runner channel is live (ping ok, frame %2)")
                        .arg(probeTitle).arg(response.value("frame").toVariant().toString()));
                });
                QTimer::singleShot(4000, this, [this, probeId, probeTitle] {
                    if (!cheatRequestCallbacks_.contains(probeId)) return;
                    cheatRequestCallbacks_.remove(probeId);
                    writeDiagnosticMessage(QString("%1: the runner connection opened but never answered a ping; "
                                                   "stage control cannot work on this build").arg(probeTitle),
                        "launcher", true);
                });
            }
            if (!resumeStatePath_.isEmpty()) {
                resumeLoadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "load_state"}, {"path", resumeStatePath_}});
                statusLabel_->setText("Restoring saved level state…");
                return;
            }
            const auto& stage = stages_.at(stage_);
            const auto& game = games_.at(stage.gameIndex);
            if (game.console == "Genesis") {
                // GENESIS_OWNER_REVIEW=1 starts the runner paused before frame 0 so
                // pause/resume stays active; release it immediately once connected.
                sendDebugRequest(QJsonObject{{"cmd", "owner_review"}, {"action", "play"}});
            }
            if (mode_ == RunMode::ClassicHearts && game.title == "Tetris") {
                tetrisChallengeMonitoring_ = true;
                tetrisTimerStarted_ = false;
                tetrisGameOverPending_ = false;
                tetrisGoalReached_ = false;
                tetrisReadPending_ = false;
                tetrisLines_ = 0;
                tetrisSecondsRemaining_ = tetrisTimeLimitSeconds_;
                tetrisCountdownTimer_.stop();
                tetrisGameOverTimer_.stop();
                levelPollTimer_.setInterval(200);
                levelPollTimer_.start();
                pollTetrisChallenge();
                statusLabel_->setText(QString("Tetris ready · clear %1 lines before the %2-second timer expires")
                    .arg(tetrisGoalLines_).arg(tetrisTimeLimitSeconds_));
                updateRunTimerDisplay();
            }
            researchRamIsContra_ = game.title == "Contra" && stage.gameLevel >= 0;
            researchRamIsCastlevania_ = game.title == "Castlevania";
            researchRamMonitoring_ = experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals &&
                (researchRamIsContra_ || researchRamIsCastlevania_);
            researchRamReadPending_ = false;
            if (researchRamMonitoring_) {
                if (researchRamIsContra_) contraClearDetector_.reset(stage.gameLevel);
                else castlevaniaClearDetector_.reset();
                levelPollTimer_.setInterval(researchRamIsContra_ ? 100 : 17);
                levelPollTimer_.start();
            }
            if (game.title == "Ghosts’n Goblins (USA)" && stage.gameLevel >= 0) {
                statusLabel_->setText(QString("Ghosts ’n Goblins · stage %1 selected automatically")
                    .arg(ghostsStageName(stage.gameLevel)));
            } else if (game.title == "Metroid" && stage.gameLevel >= 0) {
                static const char* const areas[] = {"Brinstar", "Norfair", "Kraid", "Tourian", "Ridley"};
                statusLabel_->setText(QString("Metroid · %1 start room selected; cross the room to an exit to clear the level")
                    .arg(QString::fromLatin1(areas[std::clamp(stage.gameLevel, 0, 4)])));
            } else if (game.title == "Contra" && stage.gameLevel >= 0) {
                statusLabel_->setText(QString("Contra · stage %1 / 8 selected")
                    .arg(stage.gameLevel + 1));
            } else if (game.title == "Tetris" && stage.gameLevel >= 0) {
                statusLabel_->setText(QString("Tetris · starting speed level %1 selected")
                    .arg(stage.gameLevel));
            } else if (game.title == "Ninja Gaiden" && stage.gameLevel >= 0) {
                ninjaGaidenClearDetector_.reset(stage.gameLevel);
                ninjaGaidenUnholdSent_ = false;
                ninjaGaidenCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                statusLabel_->setText(QString("Ninja Gaiden · %1 (%2/22) selected; traverse to the stage exit")
                    .arg(ninjaGaidenStageName(stage.gameLevel)).arg(stage.gameLevel + 1));
                if (ninjaGaidenCompletionMonitoring_) {
                    levelPollTimer_.setInterval(100);
                    levelPollTimer_.start();
                    pollNinjaGaidenCompletion();
                }
            } else if (game.title == "Mike Tyson’s Punch-Out!!" && stage.gameLevel >= 0) {
                statusLabel_->setText(QString("Punch-Out!! · Bout %1/14 · %2")
                    .arg(stage.gameLevel + 1).arg(punchOutOpponentName(stage.gameLevel)));
            } else if (game.title == "Donkey Kong Classics" && stage.gameLevel >= 0) {
                const QString mode = stage.gameLevel >= 2 ? QStringLiteral("Donkey Kong Jr") : QStringLiteral("Donkey Kong");
                const QString difficulty = (stage.gameLevel % 2) == 0 ? QStringLiteral("Game A · easier") : QStringLiteral("Game B · harder");
                statusLabel_->setText(QString("Donkey Kong Classics · %1, %2 selected automatically").arg(mode, difficulty));
            } else if (game.title == "Pac-Man" && stage.gameLevel >= 0) {
                const QString level = QString::number(stage.gameLevel, 16).rightJustified(2, QChar('0')).toUpper();
                sendCheat(QString("HOLD 0068 %1").arg(level));
                pacmanClearDetector_.reset(stage.gameLevel);
                pacmanCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                statusLabel_->setText(QString("Pac-Man level %1 · original startup path enabled · no buttons injected").arg(stage.gameLevel + 1));
                if (pacmanCompletionMonitoring_) {
                    levelPollTimer_.setInterval(100);
                    levelPollTimer_.start();
                    pollPacManCompletion();
                }
            } else if (game.title == "Yoshi’s Cookie" && stage.gameLevel >= 0) {
                const int round = stage.gameLevel / 10 + 1;
                const int gameStage = stage.gameLevel % 10 + 1;
                sendCheat(QString("HOLD 040B %1").arg(round, 2, 16, QChar('0')).toUpper());
                sendCheat(QString("HOLD 040C %1").arg(gameStage, 2, 16, QChar('0')).toUpper());
                yoshiHoldsActive_ = true;
                yoshiCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                yoshiClearDetector_.reset(round, gameStage);
                yoshiStartPhase_ = 0;
                yoshiStartupReady_ = false;
                yoshiTitleStableReads_ = 0;
                statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 held; waiting for title initialization")
                    .arg(round).arg(gameStage));
                // Poll at about one NES frame per tick so each paired RAM
                // transition spends as little time as possible on screen.
                levelPollTimer_.setInterval(17);
                yoshiStartupDelayTimer_.start(2000);
                levelPollTimer_.start();
                pollYoshiMode();
            } else if (game.title == "Wario’s Woods" && stage.gameLevel >= 0) {
                const int level = stage.gameLevel + 1;
                const QString value = QString::number(stage.gameLevel, 16).rightJustified(2, QChar('0')).toUpper();
                sendVerifiedCheat(QString("HOLD 6291 %1").arg(value),
                    QStringLiteral("Wario’s Woods round %1").arg(level));
                sendVerifiedCheat("POKE 7B50 00",
                    QStringLiteral("Wario’s Woods round %1").arg(level));
                warioHoldActive_ = true;
                warioCompletionArmed_ = false;
                warioTopStatePending_ = false;
                warioTopStateRequestId_ = 0;
                warioTopState_ = -1;
                warioReadPending_ = false;
                warioExpectedRound_ = stage.gameLevel;
                warioClearDetector_.reset(stage.gameLevel);
                warioStartPhase_ = 0;
                warioPollStoppedReason_.clear();
                writeDiagnosticMessage(QString("Wario’s Woods Round %1 ($%2): holding $6291 and watching $0054/$6291/$6292")
                    .arg(level).arg(value));
                statusLabel_->setText(QString("Wario’s Woods · Round %1 selected; entering by RAM state")
                    .arg(level));
                // Poll RAM-driven scene transitions at roughly the game's
                // frame rate to avoid lingering on intermediate menus.
                levelPollTimer_.setInterval(17);
                levelPollTimer_.start();
                pollWarioMode();
            } else if (game.title == "Dr. Mario" && stage.gameLevel >= 0) {
                drMarioClearDetector_.reset();
                drMarioCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                drMarioMode_ = -1;
                drMarioCountdownRunning_ = false;
                drMarioCountdownElapsed_ = false;
                drMarioClearConfirmed_ = false;
                drMarioSawViruses_ = false;
                statusLabel_->setText(QString("Dr. Mario · level %1 ready; gamepad and keyboard controls are active")
                    .arg(stage.gameLevel));
                if (drMarioCompletionMonitoring_) {
                    // Count the viruses in the bottle a few times a second; the
                    // three-second hold after the last one is what advances.
                    statusLabel_->setText(QString("Dr. Mario · level %1 · counting the viruses left; 0 + 3 s advances")
                        .arg(stage.gameLevel));
                    writeDiagnosticMessage(QString("Dr. Mario level %1: watching $0324 for the viruses left and $46 for the frame state")
                        .arg(stage.gameLevel));
                    levelPollTimer_.setInterval(100);
                    levelPollTimer_.start();
                    pollDrMarioCompletion();
                    // If the board never reads as viruses the counter cannot
                    // work, and the log should say so instead of the stage just
                    // never advancing.
                    QTimer::singleShot(15000, this, [this] {
                        if (drMarioCompletionMonitoring_ && !drMarioSawViruses_)
                            writeDiagnosticMessage("Dr. Mario: $0324 never read a virus count in play mode; "
                                "auto advance cannot fire for this stage", "launcher", true);
                    });
                }
            } else if (game.title == "Super Mario Bros." && stage.gameLevel >= 0) {
                smbClearDetector_.reset(stage.gameLevel / 4, stage.gameLevel % 4);
                smbCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                statusLabel_->setText(QString("Super Mario Bros. · World %1-%2 ready; gamepad and keyboard controls are active")
                    .arg(stage.gameLevel / 4 + 1).arg(stage.gameLevel % 4 + 1));
                if (smbCompletionMonitoring_) {
                    levelPollTimer_.setInterval(17);
                    levelPollTimer_.start();
                    pollSuperMarioBrosCompletion();
                }
            } else if (game.title == "Zelda II: The Adventure of Link" && stage.gameLevel >= 0) {
                if (const auto* spec = zelda2StageFor(stage.gameLevel)) {
                    zelda2ClearDetector_.reset(spec->clearObjective, spec->itemIndex);
                    zelda2CompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                    zelda2Enemy0State_ = 0;
                    zelda2Enemy0Hp_ = 0;
                    zelda2Enemy5State_ = 0;
                    sendStageOverlay(true, QString("ZELDA II · %1").arg(QString::fromLatin1(spec->name).toUpper()),
                                     QString::fromLatin1(spec->objective));
                    statusLabel_->setText(QString("Zelda II · %1 · %2")
                        .arg(QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
                    if (zelda2CompletionMonitoring_) {
                        levelPollTimer_.setInterval(100);
                        levelPollTimer_.start();
                        pollZelda2Completion();
                    }
                }
            } else if (game.title == "Kirby’s Adventure" && stage.gameLevel >= 0) {
                if (const auto* spec = kirbyStageFor(stage.gameLevel)) {
                    kirbyClearDetector_.reset(spec->world, spec->stageInWorld);
                    kirbyCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                    sendStageOverlay(true, QString("KIRBY’S ADVENTURE · %1").arg(QString::fromLatin1(spec->name).toUpper()),
                                     QString::fromLatin1(spec->objective));
                    statusLabel_->setText(QString("Kirby’s Adventure · %1 · %2")
                        .arg(QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
                    if (kirbyCompletionMonitoring_) {
                        levelPollTimer_.setInterval(100);
                        levelPollTimer_.start();
                        pollKirbyCompletion();
                    }
                }
            } else if (isMegaManTitle(qs(game.title)) && stage.gameLevel >= 0) {
                const QString title = qs(game.title);
                if (const auto* spec = megaManStageFor(title, stage.gameLevel)) {
                    megaManActiveTitle_ = title;
                    megaMan1ClearDetector_.reset(stage.gameLevel);
                    megaMan2ClearDetector_.reset(stage.gameLevel);
                    megaMan3ClearDetector_.reset(stage.gameLevel);
                    megaMan4ClearDetector_.reset(stage.gameLevel);
                    megaMan5ClearDetector_.reset(stage.gameLevel);
                    megaMan6ClearDetector_.reset(stage.gameLevel);
                    megaManCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
                    sendStageOverlay(true, QString("%1 · %2").arg(title.toUpper(), QString::fromLatin1(spec->name).toUpper()),
                                     QString::fromLatin1(spec->objective));
                    statusLabel_->setText(QString("%1 · %2 · %3")
                        .arg(title, QString::fromLatin1(spec->name), QString::fromLatin1(spec->objective)));
                    if (megaManCompletionMonitoring_) {
                        levelPollTimer_.setInterval(100);
                        levelPollTimer_.start();
                        pollMegaManCompletion();
                    }
                }
            } else if (rr::isSonicTitle(game.title) && stage.gameLevel >= 0) {
                armSonicCompletionMonitoring(game, stage, true);
            } else if (game.title == "Teenage Mutant Ninja Turtles IV: Turtles in Time" && stage.gameLevel >= 0) {
                // The stage is the game's own index ($7E:1782); it is drawn and
                // applied, but this title has no verified completion signal, so
                // the clear is the player's to acknowledge.
                statusLabel_->setText(QString("TMNT IV · Scene %1/10 · %2 · choose your turtle · manual clear available")
                    .arg(stage.gameLevel + 1).arg(tmnt4StageName(stage.gameLevel)));
            } else if (game.title == "Wario’s Woods") {
                statusLabel_->setText("Wario’s Woods · original level selection is manual; use the game’s own controls");
            } else {
                statusLabel_->setText("Game running · all controls remain manual");
            }
            applyInvincibilityCheatsIfEnabled(game, stage);
            if (experimentalAutoAdvance_ && game.title != "Tetris") {
                resetSceneAutoAdvance();
                if (game.console == "SNES") {
                    const bool hosted = game.title == "Super Mario World" ||
                        game.title == "Donkey Kong Country" ||
                        game.title == "Super Mario World 2: Yoshi’s Island" ||
                        game.title == "Teenage Mutant Ninja Turtles IV: Turtles in Time" ||
                        rr::isSuperBombermanTitle(game.title) ||
                        game.title == "Arkanoid: Doh It Again" ||
                        game.title == "Bust-A-Move" ||
                        game.title == "Contra III: The Alien Wars" ||
                        rr::isSnesHostedStageTitle(game.title);
                    statusLabel_->setText(statusLabel_->text() +
                        (hosted ? " · Experimental RAM level-clear detection"
                                : " · no SNES completion signal is verified; clear manually"));
                } else if (game.console == "GB") {
                    /* gbcllr has no debug socket -- it is a recompiled console,
                     * not a hosted runner -- so both detectors above are out of
                     * reach. Starting the scene timer here would poll a socket
                     * that is never connected and then claim the detector was
                     * "unavailable", which is a worse answer than saying so now.
                     *
                     * This is the one Game Boy feature still missing. Detection
                     * needs a signal the engine can produce: a read of a frame
                     * counter or a level id, in the shape of the RAM code hooks
                     * above, rather than a screenshot. */
                    statusLabel_->setText(statusLabel_->text() +
                        " · no Game Boy completion signal is verified; clear manually");
                } else if (gameSpecificAutoAdvanceActive(stage, game)) {
                    statusLabel_->setText(statusLabel_->text() + " · Experimental game-specific RAM clear detection");
                } else {
                    sceneAutoAdvanceTimer_.start();
                    statusLabel_->setText(statusLabel_->text() + " · Experimental scene auto-advance monitoring");
                }
            }
        });
        connect(&startupSocket_, &QTcpSocket::readyRead, this, [this] { handleDebugResponses(); });
        connect(&process_, &QProcess::readyReadStandardOutput, this, [this] {
            const QByteArray output = process_.readAllStandardOutput();
            writeDiagnosticOutput(output, "native game stdout");
            // Hosted SNES modules emit title-specific completion lines.
            // QProcess may split any marker across stdout chunks.
            completionCarry_ += output;
            const int lastNewline = completionCarry_.lastIndexOf('\n');
            const QByteArray completeLines = lastNewline >= 0
                ? completionCarry_.left(lastNewline + 1) : QByteArray();
            if (lastNewline >= 0) completionCarry_.remove(0, lastNewline + 1);
            // Retain split markers, but do not grow without bound on malformed output.
            if (completionCarry_.size() > 4096) completionCarry_ = completionCarry_.right(4096);
            const bool smwCleared = completeLines.contains("[rr_smw] level_complete");
            const bool dkcCleared = completeLines.contains("[rr_dkc] level_complete");
            const bool tmntCleared = completeLines.contains("[rr_tmnt4] level_complete");
            const bool yiCleared = completeLines.contains("[rr_yi] level_complete");
            const bool sb1Cleared = completeLines.contains("[rr_sb1] level_complete");
            const bool sb2Cleared = completeLines.contains("[rr_sb2] level_complete");
            const bool sb3Cleared = completeLines.contains("[rr_sb3] level_complete");
            const bool sb4Cleared = completeLines.contains("[rr_sb4] level_complete");
            const bool sb5Cleared = completeLines.contains("[rr_sb5] level_complete");
            const bool arkCleared = completeLines.contains("[rr_ark] level_complete");
            const bool bamCleared = completeLines.contains("[rr_bam] level_complete");
            const bool c3Cleared = completeLines.contains("[rr_c3] level_complete");
            const bool dkc2Cleared = completeLines.contains("[rr_dkc2] level_complete");
            const bool dkc3Cleared = completeLines.contains("[rr_dkc3] level_complete");
            const bool mm7Cleared = completeLines.contains("[rr_mm7] level_complete");
            const bool mmxCleared = completeLines.contains("[rr_mmx] level_complete");
            const bool mmx2Cleared = completeLines.contains("[rr_mmx2] level_complete");
            const bool mmx3Cleared = completeLines.contains("[rr_mmx3] level_complete");
            const bool jbCleared = completeLines.contains("[rr_jb] level_complete");
            const bool tlkCleared = completeLines.contains("[rr_tlk] level_complete");
            const bool kssCleared = completeLines.contains("[rr_kss] level_complete");
            const bool kdcCleared = completeLines.contains("[rr_kdc] level_complete");
            const bool scivCleared = completeLines.contains("[rr_sciv] level_complete");
            const bool sgngCleared = completeLines.contains("[rr_sgng] level_complete");
            const bool smasCleared = completeLines.contains("[rr_smas] level_complete");
            if ((smwCleared || dkcCleared || tmntCleared || yiCleared ||
                 sb1Cleared || sb2Cleared || sb3Cleared || sb4Cleared || sb5Cleared ||
                 arkCleared || bamCleared || c3Cleared ||
                 dkc2Cleared || dkc3Cleared || mm7Cleared ||
                 mmxCleared || mmx2Cleared || mmx3Cleared ||
                 jbCleared || tlkCleared || kssCleared || kdcCleared ||
                 scivCleared || sgngCleared || smasCleared) &&
                experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals &&
                !gameSignalTriggered_ && stage_ < stages_.size()) {
                const auto& st = stages_.at(stage_);
                // Game::title is a std::string, so this stays one and the label
                // converts once. Mixing the two in one ?: is what the 0.14.66
                // build failed on.
                const std::string clearedTitle = st.gameIndex < games_.size()
                    ? games_.at(st.gameIndex).title : std::string();
                const std::string expectedTitle = tmntCleared
                    ? "Teenage Mutant Ninja Turtles IV: Turtles in Time"
                    : yiCleared ? "Super Mario World 2: Yoshi’s Island"
                    : dkcCleared ? "Donkey Kong Country"
                    : sb1Cleared ? "Super Bomberman"
                    : sb2Cleared ? "Super Bomberman 2"
                    : sb3Cleared ? "Super Bomberman 3"
                    : sb4Cleared ? "Super Bomberman 4"
                    : sb5Cleared ? "Super Bomberman 5"
                    : arkCleared ? "Arkanoid: Doh It Again"
                    : bamCleared ? "Bust-A-Move"
                    : c3Cleared ? "Contra III: The Alien Wars"
                    : dkc2Cleared ? "Donkey Kong Country 2: Diddy’s Kong Quest"
                    : dkc3Cleared ? "Donkey Kong Country 3: Dixie Kong’s Double Trouble!"
                    : mm7Cleared ? "Mega Man 7"
                    : mmxCleared ? "Mega Man X"
                    : mmx2Cleared ? "Mega Man X2"
                    : mmx3Cleared ? "Mega Man X3"
                    : jbCleared ? "The Jungle Book"
                    : tlkCleared ? "The Lion King"
                    : kssCleared ? "Kirby Super Star"
                    : kdcCleared ? "Kirby’s Dream Course"
                    : scivCleared ? "Super Castlevania IV"
                    : sgngCleared ? "Super Ghouls ’N Ghosts"
                    : smasCleared ? "Super Mario All-Stars"
                    : "Super Mario World";
                if (clearedTitle == expectedTitle) {
                    // The stage is cleared, so the game has done its job: it is
                    // ended here and the run moves on to the next drawn stage,
                    // which the launcher shows and starts. A level is never
                    // handed over inside the running game.
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    statusLabel_->setText(QString::fromStdString(clearedTitle) +
                                          " · level cleared · advancing");
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(1000, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
            }
        });
        connect(&process_, &QProcess::readyReadStandardError, this, [this] {
            const QByteArray output = process_.readAllStandardError();
            writeDiagnosticOutput(output, "native game stderr", true);
            // One chunk can end in the middle of a line, so whole lines only.
            if (activeConsoleName() == QStringLiteral("SNES")) {
                triageCarry_ += output;
                int newline = triageCarry_.indexOf('\n');
                while (newline >= 0) {
                    triage_.feed(QString::fromUtf8(triageCarry_.left(newline)));
                    triageCarry_.remove(0, newline + 1);
                    newline = triageCarry_.indexOf('\n');
                }
            }
        });
        connect(&process_, &QProcess::started, this, [this] {
            const QString command = process_.program() + QLatin1Char(' ') + process_.arguments().join(QLatin1Char(' '));
            writeDiagnosticMessage(QStringLiteral("Started native game: %1").arg(command));
            runnerConnected_ = false;
            if (!paused_) setRunClockActive(true);
            pauseButton_->setEnabled(true);
            reopenButton_->hide();
            reopenButton_->setEnabled(true);
            if (debugConnectionEnabled_) {
                startupConnectAttempts_ = 0;
                statusLabel_->setText("Game running · connecting state helper");
                startupSocket_.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(startupPort_));
                startupConnectTimer_.start();
            } else {
                const auto& stage = stages_.at(stage_);
                if (games_.at(stage.gameIndex).title == "Tetris") {
                    clearButton_->setVisible(true);
                    clearButton_->setText("ADVANCE · TETRIS BRIDGE UNAVAILABLE");
                    statusLabel_->setText("Tetris challenge bridge unavailable · manual advance is enabled");
                } else if (games_.at(stage.gameIndex).title == "Dr. Mario" && stage.gameLevel >= 0)
                    statusLabel_->setText(QString("Dr. Mario · level %1 selected; gamepad and keyboard controls remain available").arg(stage.gameLevel));
                else if (games_.at(stage.gameIndex).title == "Super Mario Bros." && stage.gameLevel >= 0)
                    statusLabel_->setText(QString("Super Mario Bros. · World %1-%2 selected; gamepad and keyboard controls remain available")
                        .arg(stage.gameLevel / 4 + 1).arg(stage.gameLevel % 4 + 1));
                else if (games_.at(stage.gameIndex).title == "Teenage Mutant Ninja Turtles IV: Turtles in Time" && stage.gameLevel >= 1)
                    statusLabel_->setText(QString("TMNT IV · stage %1/10 selected; automatic menus · choose your turtle · manual clear available").arg(stage.gameLevel + 1));
                else if (games_.at(stage.gameIndex).console == "SNES") {
                    const auto& snesGame = games_.at(stage.gameIndex);
                    const bool hosted = snesGame.title == "Super Mario World" ||
                        snesGame.title == "Donkey Kong Country" ||
                        snesGame.title == "Super Mario World 2: Yoshi’s Island" ||
                        rr::isSuperBombermanTitle(snesGame.title) ||
                        snesGame.title == "Arkanoid: Doh It Again" ||
                        snesGame.title == "Bust-A-Move" ||
                        snesGame.title == "Contra III: The Alien Wars" ||
                        rr::isSnesHostedStageTitle(snesGame.title);
                    statusLabel_->setText(hosted
                        ? QString("%1 · hosted level; the launcher advances when the game reports the clear")
                              .arg(QString::fromStdString(snesGame.title))
                        : QStringLiteral("SNES game running · use its own controls and pause menu; acknowledge level clears manually"));
                }
                else
                    statusLabel_->setText("Native game running");
            }
        });
        connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            writeDiagnosticMessage(QStringLiteral("Native game process error: %1").arg(process_.errorString()),
                                   "launcher", true);
            if (process_.error() == QProcess::FailedToStart) {
                statusLabel_->setText("Could not start this native build. Check its path and permissions.");
                reopenButton_->setEnabled(true);
                reopenButton_->show();
            }
        });
        connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int exitCode, QProcess::ExitStatus exitStatus) {
                    const QString result = exitStatus == QProcess::NormalExit
                        ? QStringLiteral("normal exit, code %1").arg(exitCode)
                        : QStringLiteral("crashed, exit code %1").arg(exitCode);
                    writeDiagnosticMessage(QStringLiteral("Native game finished: %1").arg(result));
                    if (activeConsoleName() == QStringLiteral("SNES")) {
                        if (!triageCarry_.isEmpty()) {
                            triage_.feed(QString::fromUtf8(triageCarry_));
                            triageCarry_.clear();
                        }
                        for (const QString& line : triage_.summary().split(QLatin1Char('\n')))
                            writeDiagnosticMessage(line, "triage");
                    } else {
                        triageCarry_.clear();
                    }
                    completionCarry_.clear();
                    startupConnectTimer_.stop();
                    runnerConnected_ = false;
                    tetrisCountdownTimer_.stop();
                    tetrisGameOverTimer_.stop();
                    tetrisChallengeMonitoring_ = false;
                    tetrisTimerStarted_ = false;
                    tetrisGameOverPending_ = false;
                    tetrisGoalReached_ = false;
                    tetrisReadPending_ = false;
                    setRunClockActive(false);
                    if (mode_ == RunMode::SoftcoreMedals && !softcoreRunFinished_)
                        updateSoftcoreMedals(static_cast<int>(currentElapsedMs() / 1000));
                    paused_ = false;
                    hostPaused_ = false;
                    pauseButton_->setText("Ⅱ  PAUSE");
                    pauseButton_->setEnabled(false);
                    cheatRequestCallbacks_.clear();
                    if (saveCheckpointRequestId_ > 0) {
                        saveCheckpointRequestId_ = 0;
                        clearButton_->setEnabled(true);
                        quitButton_->setEnabled(true);
                    }
                    levelPollTimer_.stop();
                    levelPollTimer_.setInterval(200);
                    warioStartDelayTimer_.stop();
                    yoshiStartupDelayTimer_.stop();
                    yoshiVisualReleaseTimer_.stop();
                    yoshiReadPending_ = false;
                    yoshiHoldsActive_ = false;
                    yoshiStartupReady_ = false;
                    yoshiTitleStableReads_ = 0;
                    yoshiStartPhase_ = 0;
                    yoshiVisualHoldActive_ = false;
                    pacmanReadPending_ = false;
                    pacmanCompletionMonitoring_ = false;
                    researchRamReadPending_ = false;
                    researchRamMonitoring_ = false;
                    researchRamIsContra_ = false;
                    researchRamIsCastlevania_ = false;
                    warioTopStatePending_ = false;
                    warioTopState_ = -1;
                    warioReadPending_ = false;
                    warioHoldActive_ = false;
                    warioCompletionArmed_ = false;
                    warioExpectedRound_ = -1;
                    warioStartPhase_ = 0;
                    kirbyReadPending_ = false;
                    kirbyCompletionMonitoring_ = false;
                    megaManReadPending_ = false;
                    megaManCompletionMonitoring_ = false;
                    megaManActiveTitle_.clear();
#ifdef Q_OS_WIN
                    gameWindowTrackTimer_.stop();
                    gameWindowHwnd_ = nullptr;
#endif
                    gameSignalTriggered_ = false;
                    startupSocket_.abort();
                    if (!expectedExit_) {
                        statusLabel_->setText("Game closed · reopen this level or clear it to continue.");
                        reopenButton_->setEnabled(true);
                        reopenButton_->show();
                    }
                    syncRunThemeAndRewindUi();
                });
        updateDisplay();
        applyCompactLayout(compactMode_);
        if (const auto remembered = loadRememberedWindowPos("runPos", windowPlacementStore().runPos)) {
            adjustSize();
            move(clampWindowPosition(*remembered, sizeHint().expandedTo(minimumSize())));
        }
    }

    void begin() { launchCurrent(); }
    void setAudioDrawerOpen(bool open) {
        audioDrawerOpen_ = open;
        QSettings().setValue("ui/runAudioDrawerOpen", open);
        if (audioCard_) audioCard_->setVisible(open);
        if (audioToggleButton_) {
            const QSignalBlocker blocker(audioToggleButton_);
            audioToggleButton_->setChecked(open);
        }
        updateAudioPanelLabels();
        adjustSize();
    }
    void applyCompactLayout(bool compact) {
        compactMode_ = compact;
        QSettings().setValue("ui/runCompactMode", compact);
        if (compactToggleButton_) {
            const QSignalBlocker blocker(compactToggleButton_);
            compactToggleButton_->setChecked(compact);
            compactToggleButton_->setText(compact ? QStringLiteral("⊞ FULL") : QStringLiteral("⊟ COMPACT"));
        }
        setMinimumWidth(compact ? 440 : 680);
        if (titleLabel_) {
            titleLabel_->setStyleSheet(compact
                ? QStringLiteral("font-size:21px;font-weight:800;letter-spacing:-.5px;")
                : QStringLiteral("font-size:32px;font-weight:800;letter-spacing:-1px;"));
        }
        if (timeLabel_) {
            timeLabel_->setStyleSheet(compact
                ? QStringLiteral("color:#c5f36b;font-family:monospace;font-size:24px;font-weight:800;letter-spacing:-.5px;")
                : QStringLiteral("color:#c5f36b;font-family:monospace;font-size:36px;font-weight:800;letter-spacing:-1px;"));
        }
        if (seedLabel_) seedLabel_->setVisible(!compact || historyRecorded_);
        if (copySeedButton_) copySeedButton_->setVisible((!compact && !blindMode_) || historyRecorded_);
        if (subtitleLabel_) subtitleLabel_->setVisible(!compact || historyRecorded_);
        if (statusLabel_) statusLabel_->setVisible(!compact || historyRecorded_);
        if (helpLabel_) helpLabel_->setVisible(!compact && !historyRecorded_);
        if (nextStageLabel_) {
            nextStageLabel_->setVisible(!compact && !historyRecorded_ &&
                                        mode_ != RunMode::SoftcoreMedals &&
                                        !nextStageLabel_->text().isEmpty());
        }
        adjustSize();
    }
    void restartCurrentStage() {
        if ((!practiceMode_ && mode_ != RunMode::SoftcoreMedals) || historyRecorded_ || stage_ >= stages_.size()) {
            return;
        }
        stopGame();
        resumeStatePath_.clear();
        reopenButton_->hide();
        updateDisplay();
        launchCurrent();
        if (statusLabel_) statusLabel_->setText("Restarted current stage from the beginning.");
    }
    void showTwitchAlert(const QString& viewer, const QString& reward, const QString& action) {
        /* The action is shown as-is. The old two-way ternary labelled anything
         * that was not a rewind as "GAME RESET", which was true when there were
         * two rewards and is a lie now that there are nine. */
        const QString shown = action.isEmpty() ? reward : action.toUpper();
        twitchAlertLabel_->setText(QString("TWITCH REDEEM · %1 · %2 · %3")
            .arg(viewer, reward, shown));
        twitchAlertLabel_->show();
        twitchAlertTimer_.start(7000);
    }

    /* Skip: end the current game early and move on.
     *
     * This is deliberately the same path as losing a life -- the run treats a
     * skip as a forfeited level, not a free pass. Reusing loseLifeAndAdvance
     * means the split is recorded, the heart is spent, the seed advances, and a
     * skip that exhausts the last heart ends the run properly. Anything else
     * would let a viewer buy a stage with no cost to the run's accounting.
     *
     * Returns false when there is nothing to skip, so the caller can refund.
     */
    bool skipCurrentGameFromTwitch() {
        if (stage_ >= stages_.size() || historyRecorded_) return false;
        if (mode_ == RunMode::SoftcoreMedals) return false;
        if (saveCheckpointRequestId_ > 0) return false;
        loseLifeAndAdvance();
        return true;
    }
    bool restartCurrentGameFromTwitch() {
        if (stage_ >= stages_.size()) return false;
        stopGame();
        resumeStatePath_.clear();
        launchCurrent();
        return process_.waitForStarted(1500);
    }
    /* Invincibility: apply it live if the running game has a spec. Returns
     * whether it took effect now; false means the caller queues it for the next
     * supported game. */
    bool grantInvincibilityFromTwitch(int seconds) {
        if (stage_ >= stages_.size() || historyRecorded_) return false;
        if (!invincibilityEnabled_) return false;
        const auto& game = games_.at(stages_.at(stage_).gameIndex);
        /* rr::Game holds std::string for both, so no conversion is needed --
         * an extra toStdString() here does not compile. */
        const auto* spec = rr::findInvincibilitySpec(game.title);
        if (!spec) return false;
        if (spec->isGameBoy()) {
            /* A Game Boy reward is a cheat list the engine re-reads, not a hold
             * file. The engine cannot be told to stop either, so the deadline
             * below is what expires it: invincibilityUntil_ fires a rewrite of
             * the same file with no codes in it, and the engine switches its
             * cheat register off on the next frame it polls. */
            QString writeError;
            if (!writeGameboyCheatList(game, true, writeError)) return false;
            invincibilityUntil_ = QDateTime::currentDateTime().addSecs(std::max(1, seconds));
            if (statusLabel_) statusLabel_->setText(QString("Twitch reward · invincible for %1s").arg(seconds));
            return true;
        }
        /* The console must match too: the same title can exist on two systems
         * with different addresses, and the hold file is address-based. */
        if (spec->console != game.console) return false;
        const QString holds = formatRuntimeInvincibilityHolds(game, true, invincibilityTitles_);
        if (holds.isEmpty()) return false;
        writeLiveInvincibilityControlFile(holds);
        invincibilityUntil_ = QDateTime::currentDateTime().addSecs(std::max(1, seconds));
        if (statusLabel_) statusLabel_->setText(QString("Twitch reward · invincible for %1s").arg(seconds));
        return true;
    }
    /* End a Game Boy invincibility reward.
     *
     * The other consoles are told to stop by the reward that started it -- a
     * hold file with a deadline, or a TCP message. gbcllr has neither: it reads
     * a code list and nothing else. So the expiry is here, on the run's own
     * 250 ms timer: rewriting the list with no codes in it switches the engine's
     * cheat register off on the next frame it polls for a change.
     *
     * Idempotent, and silent on failure: an unexpired reward is worse than a log
     * line, and the next tick tries again. */
    void expireGameboyInvincibility() {
        if (!invincibilityUntil_.isValid() || QDateTime::currentDateTime() < invincibilityUntil_) return;
        invincibilityUntil_ = QDateTime();
        if (stage_ >= stages_.size()) return;
        const auto& game = games_.at(stages_.at(stage_).gameIndex);
        if (game.console != "GB") return;
        QString error;
        if (!writeGameboyCheatList(game, false, error))
            writeDiagnosticMessage(QString("Game Boy invincibility expired but the code list "
                                           "could not be cleared: %1").arg(error), "twitch", true);
        else
            writeDiagnosticMessage(QString("Game Boy invincibility expired for %1").arg(qs(game.title)),
                                   "twitch");
        if (statusLabel_) statusLabel_->setText("Twitch reward · invincibility ended");
    }
    void syncRewindControlFile(bool trigger, int triggerSeconds) {
        const int rewindSeconds = configuredRewindSeconds();
        const int depth = rr::rewindDepthForSeconds(rewindSeconds);
        const int interval = rr::kRewindCaptureIntervalFrames;
        if (trigger) ++rewindTriggerSeq_;
        writeLiveRewindControlFile(rewindUnlocked_, depth, interval, rewindTriggerSeq_,
                                   trigger ? triggerSeconds : 0);
    }
    void triggerCheatRewindSeconds(int seconds, std::function<void(bool, const QString&)> callback) {
        const int clamped = rr::clampRewindSeconds(seconds);
        if (stage_ >= stages_.size() || process_.state() != QProcess::Running) {
            if (callback) callback(false, QStringLiteral("No active game is running."));
            return;
        }
        if (!rewindUnlocked_) {
            if (callback) callback(false, QStringLiteral("Rewind is disabled (enable in 1337 menu)."));
            return;
        }
        if (activeConsoleName() == QStringLiteral("SNES")) {
            syncRewindControlFile(true, clamped);
            if (statusLabel_) statusLabel_->setText(QString("Rewind · jumped back up to %1s").arg(clamped));
            if (callback) callback(true, QString("Requested SNES rewind by up to %1s.").arg(clamped));
            return;
        }
        if (activeConsoleName() == QStringLiteral("Genesis")) {
            syncRewindControlFile(true, 0);
            if (statusLabel_) statusLabel_->setText(QStringLiteral("Opened Genesis rewind overlay."));
            if (callback) callback(true, QStringLiteral("Opened Genesis rewind overlay."));
            return;
        }
        if (activeConsoleName() == QStringLiteral("GB")) {
            /* gbcllr rewinds in place while Backspace (or its pad shortcut) is
             * held, from a fixed 300-frame ring -- five seconds at 60 Hz. There
             * is no depth to pass and no overlay to open, and claiming either
             * would be a promise the engine does not keep.
             *
             * No lock check here: `rewindUnlocked_` is already tested at the top
             * of this function, before any console is dispatched on. */
            if (statusLabel_) statusLabel_->setText(QStringLiteral("Rewind · hold Backspace in the game window (5s)"));
            if (callback) callback(true, QStringLiteral("Game Boy rewind is in the game window: hold Backspace for up to five seconds."));
            return;
        }
        if (!isNesRunnerConnected()) {
            syncRewindControlFile(true, clamped);
            if (statusLabel_) statusLabel_->setText(QString("Rewind · jumped back up to %1s").arg(clamped));
            if (callback) callback(true, QString("Requested NES rewind by up to %1s.").arg(clamped));
            return;
        }
        if (paused_) {
            paused_ = false;
            pendingPauseDesired_ = false;
            pauseButton_->setText("Ⅱ  PAUSE");
            pauseButton_->setEnabled(true);
            setRunClockActive(true);
            sendDebugRequest(QJsonObject{{"cmd", "full_pause"}, {"paused", false}});
        }
        const int id = sendDebugRequest(QJsonObject{{"cmd", "rewind"}, {"seconds", clamped}});
        cheatRequestCallbacks_.insert(id, [this, clamped, callback](const QJsonObject& response) {
            const bool ok = response.value("ok").toBool();
            const QString msg = ok
                ? QString("Rewound up to %1s cleanly.").arg(clamped)
                : QString("Rewind failed: %1").arg(response.value("err").toString("unavailable"));
            if (ok && statusLabel_) statusLabel_->setText(QString("Cheat menu · rewound up to %1s").arg(clamped));
            if (callback) callback(ok, msg);
        });
        QTimer::singleShot(4000, this, [this, id, callback] {
            if (!cheatRequestCallbacks_.contains(id)) return;
            cheatRequestCallbacks_.remove(id);
            if (callback) callback(false, QStringLiteral("Rewind request timed out."));
        });
    }
    bool rewindCurrentGameFromTwitch(int seconds, std::function<void(bool)> completion) {
        /* One dispatcher for the button and the reward.
         *
         * Reaching the runner depends on the console, and the three answers
         * already existed in triggerCheatRewindSeconds: NES over its debug
         * socket, SNES and Genesis through the `trigger=` counter in
         * RR_REWIND_CONTROL_FILE that they poll once a frame, GB only from a key
         * held in the game window. A Twitch reward could reach exactly one of
         * them, because this function refused every console except NES -- so a
         * viewer on a SNES stage was refunded while the panel's own REWIND
         * button worked fine. Going through the one dispatcher means a reward
         * and the button can never disagree again.
         *
         * `completion` is called exactly once either way. */
        if (seconds < 1 || seconds > 60 || stage_ >= stages_.size()) return false;
        if (!rewindUnlocked_ || process_.state() != QProcess::Running) return false;
        const QString console = qs(games_.at(stages_.at(stage_).gameIndex).console);
        /* GB: gbcllr owns its rewind ring inside its process and exposes no
         * channel to ask it for one, so there is nothing honest to grant. Refuse
         * before touching the callback, so the reward is refunded. */
        if (console == "GB") return false;
        /* NES with no connected runner cannot be reached from here at all:
         * the socket is the only channel, and triggerCheatRewindSeconds falls
         * back to the rewind control file only for SNES and Genesis. Refusing
         * is the honest answer, and it refunds the viewer. */
        if (console == "NES" && !isNesRunnerConnected()) return false;
        triggerCheatRewindSeconds(seconds, [completion](bool ok, const QString&) {
            if (completion) completion(ok);
        });
        return true;
    }
    void syncRunThemeAndRewindUi() {
        const bool cheatsActive = rewindUnlocked_ || savestatesUnlocked_ || invincibilityEnabled_;
        const QString bg = cheatsActive ? QStringLiteral("#2d1e14") : QStringLiteral("#141e2d");
        setStyleSheet(runWindowStyleSheet(bg));
        const bool runningNow = !historyRecorded_ && stage_ < stages_.size() && process_.state() == QProcess::Running;
        if (rewindButton_) {
            rewindButton_->setVisible(rewindUnlocked_ && !historyRecorded_);
            rewindButton_->setEnabled(rewindUnlocked_ && runningNow);
        }
        if (helpLabel_) {
            const int secs = configuredRewindSeconds();
            if (mode_ == RunMode::SoftcoreMedals) {
                helpLabel_->setText(rewindUnlocked_
                    ? QStringLiteral("Stay alive in this game to earn Bronze, Silver, and Gold medals over time. Your clock pauses with the game; hearts remain your retries. Rewind captures the last %1s (click REWIND or hold L2 / F8). Shortcuts: F9 Pause · F10 Mute Cues · F11 Compact · Alt+A Audio · Ctrl+Shift+R Restart.").arg(secs)
                    : QStringLiteral("Stay alive in this game to earn Bronze, Silver, and Gold medals over time. Your clock pauses with the game; hearts remain your retries. Shortcuts: F9 Pause · F10 Mute Cues · F11 Compact · Alt+A Audio · Ctrl+Shift+R Restart."));
            } else {
                helpLabel_->setText(rewindUnlocked_
                    ? QStringLiteral("Your selected level starts automatically when supported. Game controls are yours once play begins. Hold Tab or R2 to fast-forward · Click REWIND or press L2 / F8 to rewind up to %1s. Shortcuts (when panel focused): Ctrl+Enter Clear · Ctrl+Backspace Lose Life · F9 Pause · F10 Mute Cues · F11 Compact · Alt+A Audio.").arg(secs)
                    : QStringLiteral("Your selected level starts automatically when supported. Game controls are yours once play begins. Hold Tab or R2 to fast-forward. Shortcuts (when panel focused): Ctrl+Enter Clear · Ctrl+Backspace Lose Life · F9 Pause · F10 Mute Cues · F11 Compact · Alt+A Audio."));
            }
        }
    }
    void requestRewindFromUi() {
        if (!rewindUnlocked_ || stage_ >= stages_.size() || process_.state() != QProcess::Running) {
            return;
        }
        if (activeConsoleName() == QStringLiteral("NES")) {
            triggerCheatRewindSeconds(5, [this](bool ok, const QString& msg) {
                if (statusLabel_) statusLabel_->setText(ok ? msg : QStringLiteral("Rewind: ") + msg);
            });
            return;
        }
        if (activeConsoleName() == QStringLiteral("GB")) {
            /* See triggerCheatRewindSeconds: the engine owns rewind and there is
             * no channel to ask it for one, so the button explains rather than
             * opening an overlay that does not exist. */
            triggerCheatRewindSeconds(5, [this](bool ok, const QString& msg) {
                if (statusLabel_) statusLabel_->setText(ok ? msg : QStringLiteral("Rewind: ") + msg);
            });
            return;
        }
        if (paused_) {
            paused_ = false;
            pendingPauseDesired_ = false;
            pauseButton_->setText("Ⅱ  PAUSE");
            pauseButton_->setEnabled(true);
            setRunClockActive(true);
        }
        syncRewindControlFile(true, 0);
        if (statusLabel_) {
            statusLabel_->setText(QString("Opened %1 rewind overlay (Left/Right scrub, A/Enter confirm).")
                .arg(activeConsoleName()));
        }
    }
    void setRewindUnlocked(bool unlocked) {
        rewindUnlocked_ = unlocked;
        syncRunThemeAndRewindUi();
        if (stage_ < stages_.size() && process_.state() == QProcess::Running) {
            syncRewindControlFile(false, 0);
            if (isNesRunnerConnected()) {
                const int secs = configuredRewindSeconds();
                sendDebugRequest(QJsonObject{
                    {"cmd", "rewind_config"},
                    {"enabled", rewindUnlocked_},
                    {"depth", rr::rewindDepthForSeconds(secs)},
                    {"interval", rr::kRewindCaptureIntervalFrames},
                });
            }
        }
    }
    void setSavestatesUnlocked(bool unlocked) {
        savestatesUnlocked_ = unlocked;
        syncRunThemeAndRewindUi();
    }
    void setCueVolumePercent(int percent) {
        const qreal vol = cuesMuted_ ? 0.0 : perceptualLinearVolume(percent, configuredMasterMuted());
        clearSoundOutput_.setVolume(vol);
        lostLifeSoundOutput_.setVolume(vol);
        runWonSoundOutput_.setVolume(vol);
    }
    void updateAudioPanelLabels() {
        if (!masterVolSlider_ || !gameVolSlider_ || !masterVolValue_ || !gameVolValue_ ||
            !masterMuteBtn_ || !autoLevelBtn_) {
            return;
        }
        const bool muted = masterMuteBtn_->isChecked();
        const bool norm = autoLevelBtn_->isChecked();
        const int masterPct = masterVolSlider_->value();
        const int gamePct = gameVolSlider_->value();
        masterVolValue_->setText(QString("%1%").arg(masterPct));
        gameVolValue_->setText(QString("%1%").arg(gamePct));
        gameVolValue_->setStyleSheet(gamePct > 100
            ? QStringLiteral("border:0;color:#c5f36b;font-weight:800;font-size:10px;")
            : gamePct < 100
                ? QStringLiteral("border:0;color:#9eb8d4;font-weight:800;font-size:10px;")
                : QStringLiteral("border:0;color:#f4f1e9;font-weight:800;font-size:10px;"));
        if (gameVolResetBtn_) gameVolResetBtn_->setEnabled(gamePct != 100);
        masterMuteBtn_->setText(muted ? QStringLiteral("🔇") : QStringLiteral("🔊"));
        masterMuteBtn_->setStyleSheet(muted
            ? QStringLiteral("QPushButton{background:#4a2531;border:1px solid #7d3e52;color:#ffd0da;padding:3px 6px;font-size:11px;font-weight:800;min-height:22px;}")
            : QStringLiteral("QPushButton{background:#223346;border:1px solid #354b63;color:#c5f36b;padding:3px 6px;font-size:11px;font-weight:800;min-height:22px;}"));
        autoLevelBtn_->setStyleSheet(norm
            ? QStringLiteral("QPushButton{background:#233d33;border:1px solid #7fb347;color:#c5f36b;padding:3px 8px;font-size:9px;font-weight:800;letter-spacing:.6px;min-height:22px;}")
            : QStringLiteral("QPushButton{background:#223346;border:1px solid #354b63;color:#929ea9;padding:3px 8px;font-size:9px;font-weight:800;letter-spacing:.6px;min-height:22px;}"));
        if (audioToggleButton_) {
            const QString arrow = audioDrawerOpen_ ? QStringLiteral("▴") : QStringLiteral("▾");
            if (muted) {
                audioToggleButton_->setText(QStringLiteral("🔇 MUTED %1").arg(arrow));
            } else if (gamePct != 100) {
                audioToggleButton_->setText(QStringLiteral("🔊 %1% · %2% %3").arg(masterPct).arg(gamePct).arg(arrow));
            } else {
                audioToggleButton_->setText(QStringLiteral("🔊 %1% %2").arg(masterPct).arg(arrow));
            }
        }
    }
    QString currentAudioGameId() const {
        if (stage_ >= stages_.size()) return {};
        return qs(games_.at(stages_.at(stage_).gameIndex).id);
    }
    void pushLiveAudioToConnectedRunner() {
        if (stage_ >= stages_.size() || !runnerConnected_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState ||
            process_.state() != QProcess::Running) {
            return;
        }
        const auto& game = games_.at(stages_.at(stage_).gameIndex);
        if (game.console != "NES" && game.console != "Genesis") return;
        const QString gameId = qs(game.id);
        sendDebugRequest(QJsonObject{
            {"cmd", "audio"},
            {"master", configuredCueVolumePercent()},
            {"game", configuredGameVolumePercent(gameId)},
            {"normalize", configuredAudioNormalize() ? 1 : 0},
            {"muted", configuredMasterMuted() ? 1 : 0},
        });
    }
    void applyLiveAudioControls(int masterPct, int gamePct, bool normalize, bool muted, bool persistSettings) {
        masterPct = std::clamp(masterPct, 0, 100);
        gamePct = std::clamp(gamePct, 0, 300);
        const QString gameId = currentAudioGameId();
        if (persistSettings) {
            QSettings settings;
            settings.setValue(QStringLiteral("audio/globalVolume"), masterPct);
            settings.setValue(QStringLiteral("audio/cueVolume"), masterPct);
            settings.setValue(QStringLiteral("audio/autoNormalize"), normalize);
            settings.setValue(QStringLiteral("audio/masterMuted"), muted);
            settings.sync();
            setConfiguredGameVolumePercent(gameId, gamePct);
        }
        const qreal cueVol = cuesMuted_ ? 0.0 : perceptualLinearVolume(masterPct, muted);
        clearSoundOutput_.setVolume(cueVol);
        lostLifeSoundOutput_.setVolume(cueVol);
        runWonSoundOutput_.setVolume(cueVol);
        writeLiveAudioControlFile(masterPct, gamePct, normalize, muted, gameId);
        if (stage_ < stages_.size() && runnerConnected_ &&
            startupSocket_.state() == QAbstractSocket::ConnectedState &&
            process_.state() == QProcess::Running) {
            const auto& game = games_.at(stages_.at(stage_).gameIndex);
            if (game.console == "NES" || game.console == "Genesis") {
                sendDebugRequest(QJsonObject{
                    {"cmd", "audio"},
                    {"master", masterPct},
                    {"game", gamePct},
                    {"normalize", normalize ? 1 : 0},
                    {"muted", muted ? 1 : 0},
                });
            }
        }
        if (onAudioSettingsChanged) onAudioSettingsChanged();
    }
    void refreshAudioPanelForCurrentStage() {
        syncAudioControllerFromSettings();
    }
    /* Re-apply the always-on-top choice, including while the panel is showing.
     *
     * setWindowFlags() hides the window on every platform Qt supports, so it is
     * shown again immediately; a settings change should not make the panel
     * vanish. Re-showing also re-asserts the flag, which is what makes turning
     * the option *off* take effect -- clearing a flag on a visible window is not
     * acted on by some window managers until the window is recreated.
     *
     * Public because the launcher calls it whether or not this panel is the
     * active run's; the class is already public at this point, and adding an
     * access specifier here would quietly make every method below private. */
    void setOnTop(bool onTop) {
        const bool wasVisible = isVisible();
        const auto flags = windowFlags();
        const auto wanted = onTop ? (flags | Qt::WindowStaysOnTopHint)
                                  : (flags & ~Qt::WindowStaysOnTopHint);
        if (wanted == flags) return;
        setWindowFlags(wanted);
        if (wasVisible) show();
    }
    void syncAudioControllerFromSettings() {
        const int masterPct = configuredCueVolumePercent();
        const int gamePct = configuredGameVolumePercent(currentAudioGameId());
        const bool normalize = configuredAudioNormalize();
        const bool muted = configuredMasterMuted();
        if (masterVolSlider_ && gameVolSlider_ && masterMuteBtn_ && autoLevelBtn_) {
            const QSignalBlocker b1(masterVolSlider_);
            const QSignalBlocker b2(gameVolSlider_);
            const QSignalBlocker b3(masterMuteBtn_);
            const QSignalBlocker b4(autoLevelBtn_);
            masterVolSlider_->setValue(masterPct);
            gameVolSlider_->setValue(gamePct);
            masterMuteBtn_->setChecked(muted);
            autoLevelBtn_->setChecked(normalize);
            updateAudioPanelLabels();
        }
        setCueVolumePercent(masterPct);
        writeLiveAudioControlFile(masterPct, gamePct, normalize, muted, currentAudioGameId());
        pushLiveAudioToConnectedRunner();
    }
    void setInvincibilityOverride(bool enabled, const QSet<QString>& titles) {
        invincibilityEnabled_ = enabled;
        invincibilityTitles_ = titles;
        syncRunThemeAndRewindUi();
        if (stage_ >= stages_.size() || process_.state() != QProcess::Running) {
            return;
        }
        const auto& stage = stages_.at(stage_);
        const auto& game = games_.at(stage.gameIndex);
        if (game.console == "SNES" || game.console == "Genesis") {
            const QString holds = formatRuntimeInvincibilityHolds(game, invincibilityEnabled_, invincibilityTitles_);
            writeLiveInvincibilityControlFile(holds);
            if (!holds.isEmpty()) {
                writeDiagnosticMessage(QStringLiteral("Invincibility override active for %1 (%2)")
                    .arg(qs(game.title), holds));
                if (statusLabel_ && !statusLabel_->text().contains(QStringLiteral("INVINCIBLE"))) {
                    statusLabel_->setText(statusLabel_->text() + QStringLiteral(" · INVINCIBLE"));
                }
            } else {
                if (statusLabel_) {
                    statusLabel_->setText(statusLabel_->text().replace(QStringLiteral(" · INVINCIBLE"), QString()));
                }
                writeDiagnosticMessage(QStringLiteral("Invincibility override disabled for %1").arg(qs(game.title)));
            }
            return;
        }
        if (game.console != "NES" || !runnerConnected_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) {
            return;
        }
        const bool shouldHold = invincibilityEnabled_ && invincibilityTitles_.contains(qs(game.title));
        if (shouldHold) {
            clearActiveInvincibilityHolds();
            applyInvincibilityCheatsIfEnabled(game, stage);
        } else {
            const bool hadHolds = !activeInvincibilityHolds_.empty();
            clearActiveInvincibilityHolds();
            if (statusLabel_) {
                statusLabel_->setText(statusLabel_->text().replace(QStringLiteral(" · INVINCIBLE"), QString()));
            }
            if (hadHolds) {
                writeDiagnosticMessage(QStringLiteral("Invincibility override disabled for %1").arg(qs(game.title)));
            }
        }
    }
    void setAutoAdvanceEnabled(bool enabled) {
        experimentalAutoAdvance_ = enabled;
    }
    bool isNesRunnerConnected() const {
        return stage_ < stages_.size() &&
               games_.at(stages_.at(stage_).gameIndex).console == "NES" &&
               runnerConnected_ &&
               startupSocket_.state() == QAbstractSocket::ConnectedState &&
               process_.state() == QProcess::Running;
    }
    QString activeConsoleName() const {
        if (stage_ >= stages_.size()) return {};
        return qs(games_.at(stages_.at(stage_).gameIndex).console);
    }
    QString activeGameTitle() const {
        if (stage_ >= stages_.size()) return {};
        return qs(games_.at(stages_.at(stage_).gameIndex).title);
    }
    void triggerCheatRawCommand(const QString& cheatText, std::function<void(bool, const QString&)> callback) {
        if (!isNesRunnerConnected()) {
            if (callback) callback(false, QStringLiteral("Active NES runner connection required."));
            return;
        }
        const QString trimmed = cheatText.trimmed();
        const int id = sendDebugRequest(trimmed.isEmpty()
            ? QJsonObject{{"cmd", "cheat"}}
            : QJsonObject{{"cmd", "cheat"}, {"text", trimmed}});
        cheatRequestCallbacks_.insert(id, [callback](const QJsonObject& response) {
            const bool ok = response.value("ok").toBool();
            if (!ok) {
                if (callback) callback(false, response.value("err").toString("cheat command rejected"));
                return;
            }
            const QString output = QString::fromUtf8(QJsonDocument(response).toJson(QJsonDocument::Compact));
            if (callback) callback(true, output);
        });
        QTimer::singleShot(4000, this, [this, id, callback] {
            if (!cheatRequestCallbacks_.contains(id)) return;
            cheatRequestCallbacks_.remove(id);
            if (callback) callback(false, QStringLiteral("Cheat command timed out."));
        });
    }
    void triggerCheatReadRam(int addr, int len, std::function<void(bool, const QString&)> callback) {
        if (!isNesRunnerConnected()) {
            if (callback) callback(false, QStringLiteral("Active NES runner connection required."));
            return;
        }
        const int clampedAddr = std::clamp(addr, 0, 0xFFFF);
        const int clampedLen = std::clamp(len, 1, 64);
        const int id = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", clampedAddr}, {"len", clampedLen}});
        cheatRequestCallbacks_.insert(id, [clampedAddr, callback](const QJsonObject& response) {
            const bool ok = response.value("ok").toBool();
            if (!ok) {
                if (callback) callback(false, response.value("err").toString("read_ram failed"));
                return;
            }
            const QString hex = response.value("hex").toString().toUpper();
            QString spaced;
            for (int i = 0; i + 1 < hex.size(); i += 2) {
                if (!spaced.isEmpty()) spaced += QLatin1Char(' ');
                spaced += hex.mid(i, 2);
            }
            if (callback) callback(true, QString("$%1: %2").arg(clampedAddr, 4, 16, QChar('0')).toUpper().arg(spaced));
        });
        QTimer::singleShot(4000, this, [this, id, callback] {
            if (!cheatRequestCallbacks_.contains(id)) return;
            cheatRequestCallbacks_.remove(id);
            if (callback) callback(false, QStringLiteral("read_ram timed out."));
        });
    }
    void triggerCheatForceClear() {
        if (clearButton_ && clearButton_->isEnabled()) clearStage();
    }
    void forceQuitRun() {
        skipQuitConfirmation_ = true;
        close();
    }
    void toggleCueMute() {
        cuesMuted_ = !cuesMuted_;
        const qreal vol = cuesMuted_ ? 0.0 : perceptualLinearVolume(configuredCueVolumePercent(), configuredMasterMuted());
        clearSoundOutput_.setVolume(vol);
        lostLifeSoundOutput_.setVolume(vol);
        runWonSoundOutput_.setVolume(vol);
        if (muteCuesButton_) {
            muteCuesButton_->setText(cuesMuted_ ? QStringLiteral("🔇 MUTED") : QStringLiteral("🔊 CUES"));
            muteCuesButton_->setStyleSheet(cuesMuted_
                ? QStringLiteral("QPushButton{background:#33222b;border:1px solid #6b3c4b;color:#f3a8b8;padding:2px 8px;font-size:10px;font-weight:700;min-height:20px;} QPushButton:hover{color:#ffd0da;}")
                : QStringLiteral("QPushButton{background:#1b293b;border:1px solid #2b3f57;color:#b9c4d1;padding:2px 8px;font-size:10px;font-weight:700;min-height:20px;} QPushButton:hover{color:#c5f36b;border-color:#c5f36b;}"));
        }
        if (statusLabel_) {
            statusLabel_->setText(cuesMuted_ ? QStringLiteral("Soundboard cues muted (F10 to unmute).")
                                             : QStringLiteral("Soundboard cues unmuted."));
        }
    }
    std::function<void()> onOpenCheatMenu;
    std::function<void()> onAudioSettingsChanged;
    std::function<void()> onPlayAgain;

protected:
    void reject() override {
        if (historyRecorded_ || !rr::shouldConfirmQuitRun(historyRecorded_, levelsCleared_, currentElapsedMs(), stage_)) {
            QDialog::reject();
            return;
        }
        close();
    }
    void showEvent(QShowEvent* event) override {
        QDialog::showEvent(event);
        if (!positionTrackingReady_) {
            QTimer::singleShot(0, this, [this] { positionTrackingReady_ = true; });
        }
    }
    void moveEvent(QMoveEvent* event) override {
        QDialog::moveEvent(event);
        if (positionTrackingReady_ && isVisible() && !isMinimized() && !isMaximized()) {
            saveRememberedWindowPos("runPos", windowPlacementStore().runPos, pos());
        }
    }
    void closeEvent(QCloseEvent* event) override {
        if (QSettings().value("ui/confirmQuitDuringRun", true).toBool() &&
            !skipQuitConfirmation_ &&
            rr::shouldConfirmQuitRun(historyRecorded_, levelsCleared_, currentElapsedMs(), stage_)) {
            QMessageBox prompt(this);
            prompt.setWindowTitle("End Current Run?");
            prompt.setText("Your run is still active.");
            prompt.setInformativeText("Exit now and record this run as ended, or keep playing?");
            auto* keepBtn = prompt.addButton("Keep Playing", QMessageBox::RejectRole);
            auto* endBtn = prompt.addButton("End Run", QMessageBox::DestructiveRole);
            prompt.setDefaultButton(keepBtn);
            prompt.exec();
            if (prompt.clickedButton() != endBtn) {
                event->ignore();
                return;
            }
        }
        if (isVisible() && !isMinimized() && !isMaximized()) {
            saveRememberedWindowPos("runPos", windowPlacementStore().runPos, pos());
        }
        if (!historyRecorded_) {
            const bool hasActivity = !splits_.empty() || currentElapsedMs() > 1000;
            if (hasActivity) {
                if (stage_ < stages_.size()) recordStageSplit(rr::StageOutcome::Abandoned);
                persistRunHistory(mode_ == RunMode::SoftcoreMedals
                                      ? rr::RunOutcome::MedalEarned
                                      : rr::RunOutcome::Quit);
            }
        }
        stopGame();
        QDialog::closeEvent(event);
    }

private:
    int sendDebugRequest(QJsonObject request) {
        const int id = nextDebugRequestId_++;
        request.insert("id", id);
        startupSocket_.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
        startupSocket_.flush();
        return id;
    }
    void sendCheat(const QString& text) {
        sendDebugRequest(QJsonObject{{"cmd", "cheat"}, {"text", text}});
    }
    /* A control write whose reply is actually read.
     *
     * sendCheat() is fire-and-forget: the runner answers every cheat with
     * {ok:true, holds:"..."} or {ok:false, err:"..."}, and nothing looked. That
     * is how a refused command became a stage that simply did not respond --
     * the launcher logged that it had sent the write, the runner rejected it,
     * and the two facts never met. Every command a stage *depends* on goes
     * through here instead, so a refusal is a diagnostic line naming the
     * command and the runner's reason, not silence.
     *
     * Only for control writes. A periodic hold does not need this much
     * ceremony, and the caller passes what to log so the line reads like the
     * stage it belongs to.
     */
    void sendVerifiedCheat(const QString& text, const QString& what) {
        if (startupSocket_.state() != QAbstractSocket::ConnectedState) {
            writeDiagnosticMessage(QString("%1: %2 not sent; the runner connection is gone").arg(what, text),
                "launcher", true);
            return;
        }
        const int id = sendDebugRequest(QJsonObject{{"cmd", "cheat"}, {"text", text}});
        cheatRequestCallbacks_.insert(id, [text, what](const QJsonObject& response) {
            if (response.value("ok").toBool()) return;
            writeDiagnosticMessage(QString("%1: the runner refused \"%2\": %3")
                .arg(what, text, response.value("err").toString("no reason given")),
                "launcher", true);
        });
        /* Four seconds is the same ceiling the cheat console uses; a key that
         * never replays must not be reported as delivered either. */
        QTimer::singleShot(4000, this, [this, id, text, what] {
            if (!cheatRequestCallbacks_.contains(id)) return;
            cheatRequestCallbacks_.remove(id);
            writeDiagnosticMessage(QString("%1: no reply for \"%2\"").arg(what, text), "launcher", true);
        });
    }
    void clearActiveInvincibilityHolds() {
        if (startupSocket_.state() == QAbstractSocket::ConnectedState && runnerConnected_) {
            for (const auto& cheat : activeInvincibilityHolds_) {
                sendCheat(QString::fromStdString(cheat.formatUnholdCommand()));
            }
        }
        activeInvincibilityHolds_.clear();
    }
    void applyInvincibilityCheatsIfEnabled(const rr::Game& game, const rr::Stage& stage) {
        activeInvincibilityHolds_.clear();
        if (!invincibilityEnabled_ || game.console != "NES" || !runnerConnected_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) {
            return;
        }
        const QString title = qs(game.title);
        if (!invincibilityTitles_.contains(title)) return;
        int zelda2MpHp = -1;
        if (game.title == "Zelda II: The Adventure of Link" && stage.gameLevel >= 0) {
            if (const auto* spec = zelda2StageFor(stage.gameLevel)) {
                zelda2MpHp = static_cast<int>(spec->mpHp);
            }
        }
        const auto cheats = rr::invincibilityCheatsForStage(game.title, zelda2MpHp);
        if (cheats.empty()) return;
        QStringList commands;
        for (const auto& cheat : cheats) {
            const QString cmd = QString::fromStdString(cheat.formatHoldCommand());
            sendCheat(cmd);
            commands.push_back(cmd);
            activeInvincibilityHolds_.push_back(cheat);
        }
        writeDiagnosticMessage(QStringLiteral("Invincibility override active for %1 (%2)")
            .arg(title, commands.join(", ")));
        if (statusLabel_ && !statusLabel_->text().contains(QStringLiteral("INVINCIBLE"))) {
            statusLabel_->setText(statusLabel_->text() + QStringLiteral(" · INVINCIBLE"));
        }
    }
    void pollYoshiMode() {
        if (yoshiReadPending_ || (!yoshiHoldsActive_ && !yoshiCompletionMonitoring_) ||
            startupSocket_.state() != QAbstractSocket::ConnectedState || gameSignalTriggered_) return;
        yoshiReadPending_ = true;
        // One contiguous read covers mode $03D9 and the round/stage bytes at
        // $040B/$040C, so the overlay only claims success after readback.
        yoshiReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x03D9}, {"len", 0x34}});
    }
    void pollPacManCompletion() {
        if (!pacmanCompletionMonitoring_ || pacmanReadPending_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        pacmanReadPending_ = true;
        // $0068 is the selected maze and $006A counts remaining pellets.
        // Read them together so a title/transition zero cannot look like a clear.
        pacmanReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0068}, {"len", 3}});
    }
    void pollSuperMarioBrosCompletion() {
        if (!smbCompletionMonitoring_ || smbReadPending_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        smbReadPending_ = true;
        // $075F is world, $075C is the displayed stage number, and $0770 is
        // the operation mode. Read from $075C so we track stage, not area ID.
        smbReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x075C}, {"len", 0x15}});
    }
    int drMarioStageLevel() const {
        // stage_ is the index into the drawn run, not the stage itself.
        return stage_ < stages_.size() ? stages_.at(stage_).gameLevel : -1;
    }
    void pollDrMarioCompletion() {
        if (!drMarioCompletionMonitoring_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        // $0324 is the viruses left, in BCD, and $46 is the frame state: $04 is
        // play, $08 is a level being built (when the count climbs from zero).
        if (!drMarioModePending_) {
            drMarioModeRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0046}, {"len", 1}});
            drMarioModePending_ = true;
        }
        if (!drMarioCountPending_) {
            drMarioCountRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0324}, {"len", 1}});
            drMarioCountPending_ = true;
        }
    }
    void drMarioStartCountdown() {
        writeDiagnosticMessage(QString("Dr. Mario level %1: 0 viruses left in the bottle, waiting 3 s")
            .arg(drMarioStageLevel()));
        statusLabel_->setText("Dr. Mario · 0 viruses left · advancing in 3 seconds");
        clearButton_->setEnabled(false);
        pauseButton_->setEnabled(false);
        playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
        const auto completedStage = stage_;
        QTimer::singleShot(3000, this, [this, completedStage] {
            if (stage_ != completedStage || !drMarioCompletionMonitoring_) return;
            drMarioCountdownElapsed_ = true;
            if (drMarioClearConfirmed_) {
                advanceDrMarioStage();
            } else {
                // The bottle reads zero but the confirmations have not landed,
                // so the clear is not proven: hand the manual clear back and
                // finish the moment the counter reads zero twice.
                clearButton_->setEnabled(true);
                pauseButton_->setEnabled(true);
                statusLabel_->setText("Dr. Mario · bottle empty · waiting for the counter to confirm");
            }
        });
    }
    void advanceDrMarioStage() {
        if (!drMarioCompletionMonitoring_) return;
        drMarioCompletionMonitoring_ = false;
        drMarioModePending_ = false;
        drMarioCountPending_ = false;
        gameSignalTriggered_ = true;
        sceneAdvanceTriggered_ = true;
        sceneAutoAdvanceTimer_.stop();
        levelPollTimer_.stop();
        writeDiagnosticMessage(QString("Dr. Mario level %1 cleared: $0324 read zero with $46 = $%2")
            .arg(drMarioStageLevel()).arg(drMarioMode_, 2, 16, QChar('0')).toUpper());
        statusLabel_->setText("Dr. Mario · every virus cleared · back to the roulette");
        completeClearStage();
    }
    void disableDrMarioMonitoring(const QString& reason) {
        drMarioCompletionMonitoring_ = false;
        drMarioModePending_ = false;
        drMarioCountPending_ = false;
        levelPollTimer_.stop();
        clearButton_->setEnabled(true);
        pauseButton_->setEnabled(true);
        statusLabel_->setText(reason);
    }
    void pollWarioMode() {
        if (!warioHoldActive_ && !warioCompletionArmed_) return;
        if (startupSocket_.state() != QAbstractSocket::ConnectedState || gameSignalTriggered_) {
            /* This used to be a silent return, which made the two most
             * expensive cases look identical to "the game is just sitting
             * there": the round was never selected, or the round loaded and
             * the clear detector had already been stood down. Say which. */
            if (warioPollStoppedReason_ != (gameSignalTriggered_ ? "cleared" : "socket")) {
                warioPollStoppedReason_ = gameSignalTriggered_ ? "cleared" : "socket";
                writeDiagnosticMessage(gameSignalTriggered_
                        ? QStringLiteral("Wario’s Woods: round %1 already completed; no longer polling $6291")
                              .arg(warioExpectedRound_ + 1)
                        : QStringLiteral("Wario’s Woods: runner connection unavailable; the round cannot be selected"),
                    "launcher", true);
                statusLabel_->setText(gameSignalTriggered_
                    ? QStringLiteral("Wario’s Woods · round %1 complete").arg(warioExpectedRound_ + 1)
                    : QStringLiteral("Wario’s Woods · runner connection unavailable; round not applied"));
            }
            return;
        }
        warioPollStoppedReason_.clear();
        // $0054 is the top-level engine state (0 = title/menus, >= 2 = round
        // loading/gameplay), $6291 is the selected/current round, and $6292 is
        // the menu scene. Read $0054 before $6291-$6292 on the same socket.
        if (!warioTopStatePending_) {
            warioTopStatePending_ = true;
            warioTopStateRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0054}, {"len", 1}});
        }
        if (!warioReadPending_) {
            warioReadPending_ = true;
            warioReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x6291}, {"len", 2}});
        }
    }
    void disableTetrisChallengeMonitoring(const QString& reason) {
        tetrisChallengeMonitoring_ = false;
        tetrisTimerStarted_ = false;
        tetrisReadPending_ = false;
        tetrisCountdownTimer_.stop();
        levelPollTimer_.stop();
        sendTetrisOverlay(false);
        updateTetrisDisplay();
        clearButton_->setText("ADVANCE · TETRIS BRIDGE FAILED");
        clearButton_->setVisible(true);
        clearButton_->setEnabled(true);
        statusLabel_->setText(reason + " · bridge failure only; advance manually or rebuild the native game");
    }
    void pollTetrisChallenge() {
        if (!tetrisChallengeMonitoring_ || tetrisReadPending_ || tetrisGameOverPending_ || tetrisGoalReached_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState || process_.state() != QProcess::Running)
            return;
        tetrisReadPending_ = true;
        // Nintendo Tetris: $0048 is play phase; $0050-$0051 are packed-BCD
        // cumulative lines. Read through $0051 so phase and line count align.
        tetrisReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0048}, {"len", 0x0A}});
        const int requestId = tetrisReadRequestId_;
        QTimer::singleShot(1500, this, [this, requestId] {
            if (tetrisChallengeMonitoring_ && tetrisReadPending_ && tetrisReadRequestId_ == requestId)
                disableTetrisChallengeMonitoring("Tetris RAM monitor timed out");
        });
    }
    void sendTetrisOverlay(bool active) {
        if (startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        sendDebugRequest(QJsonObject{{"cmd", "tetris_overlay"}, {"active", active},
            {"seconds", tetrisSecondsRemaining_}, {"lines", tetrisLines_}, {"goal", tetrisGoalLines_}});
    }
    void sendStageOverlay(bool active, const QString& title = {}, const QString& objective = {}) {
        if (startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        sendDebugRequest(QJsonObject{{"cmd", "stage_overlay"}, {"active", active},
            {"title", title}, {"objective", objective}});
    }
    void pollZelda2Completion() {
        if (!zelda2CompletionMonitoring_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        if (!zelda2ZeroReadPending_) {
            zelda2ZeroReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x00B6}, {"len", 0x0D}});
            zelda2ZeroReadPending_ = true;
        }
        if (!zelda2StateReadPending_) {
            zelda2StateReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0700}, {"len", 0x8E}});
            zelda2StateReadPending_ = true;
        }
    }
    void pollKirbyCompletion() {
        if (!kirbyCompletionMonitoring_ || kirbyReadPending_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        kirbyReadPending_ = true;
        // One contiguous read covers $0521..$0527 (normal clears), $0529..$052F
        // (Big Switch clears), $0531..$0537 (boss clears), and $0558..$055F
        // (world, stage-in-world, and hub/level room high byte).
        kirbyReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0521}, {"len", 0x3F}});
    }
    void pollNinjaGaidenCompletion() {
        if (!ninjaGaidenCompletionMonitoring_ || ninjaGaidenReadPending_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        ninjaGaidenReadPending_ = true;
        // One contiguous read covers $0065 (HP), $006D (stage 0..21), and $00BE
        // (stage-clear / boss-defeat flag bit 7).
        ninjaGaidenReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0065}, {"len", 0x5A}});
    }
    void pollMegaManCompletion() {
        if (!megaManCompletionMonitoring_ || megaManReadPending_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        int addr = 0;
        int len = 0;
        if (megaManActiveTitle_ == "Mega Man") { addr = 0x0031; len = 0x2D; }
        else if (megaManActiveTitle_ == "Mega Man 2") { addr = 0x002A; len = 0x71; }
        else if (megaManActiveTitle_ == "Mega Man 3") { addr = 0x0022; len = 0x53; }
        else if (megaManActiveTitle_ == "Mega Man 4") { addr = 0x0022; len = 0x0F; }
        else if (megaManActiveTitle_ == "Mega Man 5") { addr = 0x0026; len = 0x0B; }
        else if (megaManActiveTitle_ == "Mega Man 6") { addr = 0x0051; len = 0xA0; }
        else return;
        megaManReadPending_ = true;
        megaManReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", addr}, {"len", len}});
    }
    void armSonicCompletionMonitoring(const rr::Game& game, const rr::Stage& stage, bool updateStatus) {
        if (!rr::isSonicTitle(game.title) || stage.gameLevel < 0) return;
        if (const auto* spec = rr::sonicStageFor(game.title, stage.gameLevel)) {
            sonicActiveTitle_ = qs(game.title);
            sonicReadPending_ = false;
            sonicActClearReadPending_ = false;
            sonic1GotThroughAct_ = false;
            sonicClearDetector_.reset(spec->zoneAct, spec->isFinalStage,
                                      spec->isSonic3Family, spec->isSonic1,
                                      spec->continuationZoneAct);
            sonicCompletionMonitoring_ = gameSpecificAutoAdvanceActive(stage, game);
            if (updateStatus) {
                statusLabel_->setText(QString("%1 · %2 ready")
                    .arg(sonicActiveTitle_, QString::fromLatin1(spec->name)));
            }
            if (sonicCompletionMonitoring_) {
                levelPollTimer_.setInterval(100);
                levelPollTimer_.start();
                pollSonicCompletion();
            }
        }
    }
    void pollSonicCompletion() {
        if (!sonicCompletionMonitoring_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        if (sonicClearDetector_.isSonic1() && !sonicActClearReadPending_) {
            sonicActClearReadPending_ = true;
            // Sonic 1 GotThroughAct (Obj3A) runs in fixed RAM slot $FFFFD5C0;
            // byte +0 is object ID 0x3A and +0x24 ($D5E4) is routine >= 4 once
            // "SONIC HAS PASSED" enters before the ~10 s bonus tally.
            sonicActClearRequestId_ = sendDebugRequest(QJsonObject{
                {"cmd", "read_ram"},
                {"addr", QStringLiteral("0xD5C0")},
                {"size", 0x26},
            });
        }
        if (sonicReadPending_) return;
        sonicReadPending_ = true;
        // One contiguous Genesis 68K RAM read from $FFF600..$FFFE13 covers
        // Game_mode ($F600) and Current_zone/act ($FE10/$FE11).
        sonicReadRequestId_ = sendDebugRequest(QJsonObject{
            {"cmd", "read_ram"},
            {"addr", QStringLiteral("0xF600")},
            {"size", 0x0814},
        });
    }
#ifdef Q_OS_WIN
    void trackGameWindow() {
        if (process_.state() != QProcess::Running) {
            gameWindowTrackTimer_.stop();
            gameWindowHwnd_ = nullptr;
            return;
        }
        const qint64 pid64 = process_.processId();
        if (pid64 <= 0) return;
        const DWORD pid = static_cast<DWORD>(pid64);
        if (!gameWindowHwnd_ || !IsWindow(gameWindowHwnd_)) {
            gameWindowHwnd_ = findProcessMainWindow(pid);
            if (!gameWindowHwnd_) return;
            gameWindowTrackTimer_.setInterval(350);
        }
        if (!gameWindowPositioned_) {
            gameWindowPositioned_ = true;
            const auto remembered = loadRememberedConsoleWindowPlacement(gameWindowConsole_);
            if (remembered.pos.has_value()) {
                RECT rc{};
                if (GetWindowRect(gameWindowHwnd_, &rc)) {
                    const QSize size(rc.right - rc.left, rc.bottom - rc.top);
                    const QPoint clamped = clampWindowPosition(*remembered.pos, size);
                    SetWindowPos(gameWindowHwnd_, nullptr, clamped.x(), clamped.y(), 0, 0,
                                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    gameWindowLastPos_ = clamped;
                }
            }
            if (remembered.maximized.has_value()) {
                const bool wantMax = *remembered.maximized;
                const bool isMax = IsZoomed(gameWindowHwnd_) != FALSE;
                if (wantMax && !isMax) {
                    ShowWindow(gameWindowHwnd_, SW_SHOWMAXIMIZED);
                } else if (!wantMax && isMax) {
                    ShowWindow(gameWindowHwnd_, SW_RESTORE);
                }
                gameWindowLastMaximized_ = wantMax;
            }
        }
        if (!gameWindowRaised_) {
            gameWindowRaised_ = true;
            const HWND fg = GetForegroundWindow();
            DWORD fgPid = 0;
            if (fg) GetWindowThreadProcessId(fg, &fgPid);
            if (!fg || fgPid == GetCurrentProcessId() || fgPid == pid) {
                if (IsIconic(gameWindowHwnd_)) ShowWindow(gameWindowHwnd_, SW_RESTORE);
                SetWindowPos(gameWindowHwnd_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
                SetForegroundWindow(gameWindowHwnd_);
            }
        }
        if (!IsIconic(gameWindowHwnd_)) {
            const bool currentMax = IsZoomed(gameWindowHwnd_) != FALSE;
            if (!gameWindowLastMaximized_.has_value()) {
                gameWindowLastMaximized_ = currentMax;
            } else if (*gameWindowLastMaximized_ != currentMax) {
                gameWindowLastMaximized_ = currentMax;
                saveRememberedConsoleWindowMaximized(gameWindowConsole_, currentMax);
            }
            if (!currentMax) {
                RECT rc{};
                if (GetWindowRect(gameWindowHwnd_, &rc)) {
                    const QPoint currentPos(rc.left, rc.top);
                    if (!gameWindowLastPos_.has_value()) {
                        gameWindowLastPos_ = currentPos;
                    } else if (*gameWindowLastPos_ != currentPos) {
                        gameWindowLastPos_ = currentPos;
                        saveRememberedConsoleWindowPos(gameWindowConsole_, currentPos);
                    }
                }
            }
        }
    }
#endif
    void updateTetrisDisplay() {
        const int minutes = std::max(0, tetrisSecondsRemaining_) / 60;
        const int seconds = std::max(0, tetrisSecondsRemaining_) % 60;
        const QString time = QString("%1:%2").arg(minutes, 2, 10, QChar('0')).arg(seconds, 2, 10, QChar('0'));
        timeLabel_->setText(tetrisTimerStarted_ ? time : QStringLiteral("READY"));
        timerCaption_->setText(QStringLiteral("LINES %1 / %2").arg(tetrisLines_).arg(tetrisGoalLines_));
    }
    void confirmTetrisGoal() {
        if (tetrisGoalReached_ || !tetrisTimerStarted_) return;
        tetrisGoalReached_ = true;
        tetrisChallengeMonitoring_ = false;
        tetrisCountdownTimer_.stop();
        levelPollTimer_.stop();
        gameSignalTriggered_ = true;
        updateTetrisDisplay();
        sendTetrisOverlay(true);
        statusLabel_->setText(QString("Tetris · line goal reached (%1/%2) · advancing shortly")
            .arg(tetrisLines_).arg(tetrisGoalLines_));
        pauseButton_->setEnabled(false);
        playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
        const auto completedStage = stage_;
        QTimer::singleShot(1200, this, [this, completedStage] {
            if (stage_ == completedStage && tetrisGoalReached_) completeClearStage();
        });
    }
    void startTetrisGameOver(bool forceGameOver) {
        if (!tetrisTimerStarted_ || tetrisGameOverPending_ || tetrisGoalReached_) return;
        tetrisGameOverPending_ = true;
        tetrisChallengeMonitoring_ = false;
        tetrisCountdownTimer_.stop();
        levelPollTimer_.stop();
        gameSignalTriggered_ = true;
        if (forceGameOver) {
            // Nintendo Tetris phase $0A runs the native Game Over curtain;
            // $0058=$F0 starts the curtain above the playfield.
            sendCheat("POKE 0048 0A");
            sendCheat("POKE 0058 F0");
            tetrisSecondsRemaining_ = 0;
        }
        sendTetrisOverlay(true);
        updateTetrisDisplay();
        statusLabel_->setText(forceGameOver
            ? "Tetris time expired · native Game Over screen · life loss in 3 seconds"
            : "Tetris Game Over · life loss and next seeded game in 3 seconds");
        pauseButton_->setEnabled(false);
        tetrisGameOverTimer_.start(3000);
    }
    void handleTetrisTimeout() { startTetrisGameOver(true); }
    void pollResearchRamCompletion() {
        if (!researchRamMonitoring_ || researchRamReadPending_ || gameSignalTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        researchRamReadPending_ = true;
        // $0018 identifies the top-level routine, $0030 the stage, and
        // $003B the boss-defeated signal; one range keeps the sample coherent.
        researchRamReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0018},
            {"len", researchRamIsContra_ ? 0x24 : 0x11}});
    }
    void confirmResearchRamClear(const QString& message) {
        researchRamMonitoring_ = false;
        researchRamReadPending_ = false;
        gameSignalTriggered_ = true;
        sceneAdvanceTriggered_ = true;
        levelPollTimer_.stop();
        sceneAutoAdvanceTimer_.stop();
        statusLabel_->setText(message + " · showing clear briefly before advancing");
        clearButton_->setEnabled(false);
        pauseButton_->setEnabled(false);
        playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
        const auto completedStage = stage_;
        QTimer::singleShot(600, this, [this, completedStage] {
            if (stage_ == completedStage) completeClearStage();
        });
    }
    bool gameSpecificAutoAdvanceActive(const rr::Stage& stage, const rr::Game& game) const {
        if (!experimentalAutoAdvance_ || mode_ == RunMode::SoftcoreMedals) return false;
        if (stage.gameLevel >= 0 &&
            (game.title == "Pac-Man" || game.title == "Wario’s Woods" || game.title == "Yoshi’s Cookie" ||
             game.title == "Super Mario Bros." || game.title == "Contra" ||
             game.title == "Dr. Mario" || game.title == "Zelda II: The Adventure of Link" ||
             game.title == "Kirby’s Adventure" || game.title == "Ninja Gaiden" ||
             isMegaManTitle(qs(game.title)) || rr::isSonicTitle(game.title))) return true;
        return game.title == "Castlevania";
    }
    void resetSceneAutoAdvance() {
        sceneAutoAdvanceTimer_.stop();
        sceneScreenshotPending_ = false;
        sceneAdvanceTriggered_ = false;
        sceneFirstTransitionIgnored_ = false;
        sceneCandidateStableSamples_ = 0;
        sceneLastFrame_ = QImage();
        sceneCandidateFrame_ = QImage();
        sceneCapturePath_ = appDataRoot() + "/scene-auto-advance-" +
            QString::number(QRandomGenerator::global()->generate64(), 16) + ".png";
    }
    void requestSceneAutoAdvanceScreenshot() {
        if (!experimentalAutoAdvance_ || sceneScreenshotPending_ || sceneAdvanceTriggered_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState || process_.state() != QProcess::Running)
            return;
        sceneScreenshotPending_ = true;
        sceneScreenshotRequestId_ = sendDebugRequest(QJsonObject{
            {"cmd", "screenshot"}, {"layer", "picture"}, {"path", sceneCapturePath_}});
    }
    static double sceneDifferenceRatio(const QImage& left, const QImage& right) {
        if (left.isNull() || right.isNull() || left.size() != right.size()) return 1.0;
        int changed = 0;
        const int total = left.width() * left.height();
        for (int y = 0; y < left.height(); ++y) {
            const auto* a = reinterpret_cast<const QRgb*>(left.constScanLine(y));
            const auto* b = reinterpret_cast<const QRgb*>(right.constScanLine(y));
            for (int x = 0; x < left.width(); ++x) {
                const int delta = std::max({std::abs(qRed(a[x]) - qRed(b[x])),
                                            std::abs(qGreen(a[x]) - qGreen(b[x])),
                                            std::abs(qBlue(a[x]) - qBlue(b[x]))});
                if (delta > 48) ++changed;
            }
        }
        return total > 0 ? static_cast<double>(changed) / total : 1.0;
    }
    void observeSceneAutoAdvanceFrame(QImage image) {
        if (image.isNull() || sceneAdvanceTriggered_) return;
        image = image.convertToFormat(QImage::Format_RGB32)
                     .scaled(64, 60, Qt::IgnoreAspectRatio, Qt::FastTransformation);
        if (sceneLastFrame_.isNull()) {
            sceneLastFrame_ = image;
            return;
        }
        if (sceneCandidateFrame_.isNull()) {
            const double change = sceneDifferenceRatio(sceneLastFrame_, image);
            sceneLastFrame_ = image;
            if (change >= 0.45) {
                sceneCandidateFrame_ = image;
                sceneCandidateStableSamples_ = 1;
            }
            return;
        }
        const double candidateChange = sceneDifferenceRatio(sceneCandidateFrame_, image);
        if (candidateChange <= 0.04) ++sceneCandidateStableSamples_;
        else {
            sceneCandidateFrame_ = image;
            sceneCandidateStableSamples_ = 1;
        }
        if (sceneCandidateStableSamples_ < 4) return;

        sceneLastFrame_ = sceneCandidateFrame_;
        sceneCandidateFrame_ = QImage();
        sceneCandidateStableSamples_ = 0;
        if (!sceneFirstTransitionIgnored_) {
            sceneFirstTransitionIgnored_ = true;
            statusLabel_->setText("Experimental detector baseline set · next stable major screen change advances");
            return;
        }
        sceneAdvanceTriggered_ = true;
        sceneAutoAdvanceTimer_.stop();
        statusLabel_->setText("Experimental detector: transition confirmed · showing it briefly before advancing");
        clearButton_->setEnabled(false);
        pauseButton_->setEnabled(false);
        playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
        const auto completedStage = stage_;
        QTimer::singleShot(500, this, [this, completedStage] {
            if (stage_ == completedStage) completeClearStage();
        });
    }
    void handleDebugResponses() {
        debugResponseBuffer_ += startupSocket_.readAll();
        int newline = -1;
        while ((newline = debugResponseBuffer_.indexOf('\n')) >= 0) {
            const QByteArray line = debugResponseBuffer_.left(newline).trimmed();
            debugResponseBuffer_.remove(0, newline + 1);
            const auto response = QJsonDocument::fromJson(line).object();
            const int responseId = response.value("id").toInt(-1);
            if (responseId > 0 && cheatRequestCallbacks_.contains(responseId)) {
                auto cb = cheatRequestCallbacks_.take(responseId);
                if (cb) cb(response);
                continue;
            }
            if (sceneScreenshotPending_ && responseId == sceneScreenshotRequestId_) {
                sceneScreenshotPending_ = false;
                if (response.value("ok").toBool()) {
                    QImage frame(sceneCapturePath_);
                    QFile::remove(sceneCapturePath_);
                    if (frame.isNull()) {
                        sceneAutoAdvanceTimer_.stop();
                        statusLabel_->setText("Could not decode the runner screenshot · clear manually");
                    } else observeSceneAutoAdvanceFrame(std::move(frame));
                } else {
                    QFile::remove(sceneCapturePath_);
                    sceneAutoAdvanceTimer_.stop();
                    statusLabel_->setText("Experimental scene detector unavailable in this runner · clear manually");
                }
                continue;
            }
            if (tetrisReadPending_ && responseId == tetrisReadRequestId_) {
                tetrisReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    disableTetrisChallengeMonitoring("Tetris RAM monitor unavailable");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 0x0A * 2) {
                    disableTetrisChallengeMonitoring("Tetris RAM response was incomplete");
                    continue;
                }
                bool phaseOk = false, lowOk = false, highOk = false;
                const int phase = memory.mid(0, 2).toInt(&phaseOk, 16);
                const int low = memory.mid(0x08 * 2, 2).toInt(&lowOk, 16);
                const int high = memory.mid(0x09 * 2, 2).toInt(&highOk, 16);
                const auto lineCount = lowOk && highOk
                    ? rr::decodeTetrisLineCount(static_cast<std::uint8_t>(low), static_cast<std::uint8_t>(high))
                    : std::optional<int>{};
                if (!phaseOk || !lineCount) continue;
                tetrisLines_ = *lineCount;
                if (!tetrisTimerStarted_ && phase == 0x01) {
                    tetrisTimerStarted_ = true;
                    tetrisSecondsRemaining_ = tetrisTimeLimitSeconds_;
                    tetrisCountdownTimer_.start();
                    statusLabel_->setText("Tetris challenge started · clear the line goal before time runs out");
                }
                if (tetrisTimerStarted_) {
                    updateTetrisDisplay();
                    sendTetrisOverlay(true);
                    if (tetrisLines_ >= tetrisGoalLines_) confirmTetrisGoal();
                    else if (phase == 0x0A) startTetrisGameOver(false);
                }
                continue;
            }
            if (responseId == pendingPauseRequestId_ && pendingPauseRequestId_ > 0) {
                pendingPauseRequestId_ = 0;
                pauseButton_->setEnabled(true);
                if (response.value("ok").toBool()) {
                    paused_ = pendingPauseDesired_;
                    setRunClockActive(!paused_ && process_.state() == QProcess::Running);
                    if (tetrisTimerStarted_ && !tetrisGameOverPending_ && !tetrisGoalReached_) {
                        if (paused_) tetrisCountdownTimer_.stop();
                        else if (tetrisSecondsRemaining_ > 0) tetrisCountdownTimer_.start();
                    }
                    pauseButton_->setText(paused_ ? "▶  RESUME" : "Ⅱ  PAUSE");
                    statusLabel_->setText(paused_ ? "Game fully paused · timer stopped" : "Game resumed");
                } else if (!applyHostPause(pendingPauseDesired_)) {
                    statusLabel_->setText("Runner pause command unavailable · rebuild this native game");
                }
                continue;
            }
            if (responseId == resumeLoadRequestId_ && resumeLoadRequestId_ > 0) {
                resumeLoadRequestId_ = 0;
                if (response.value("ok").toBool()) {
                    resumeStatePath_.clear();
                    if (activeConsoleName() == QStringLiteral("Genesis")) {
                        sendDebugRequest(QJsonObject{{"cmd", "owner_review"}, {"action", "play"}});
                    }
                    statusLabel_->setText("Saved level restored · clear it to continue the run");
                    if (stage_ < stages_.size()) {
                        const auto& stage = stages_.at(stage_);
                        const auto& game = games_.at(stage.gameIndex);
                        armSonicCompletionMonitoring(game, stage, false);
                        applyInvincibilityCheatsIfEnabled(game, stage);
                    }
                } else {
                    const QString error = response.value("err").toString();
                    stopGame();
                    statusLabel_->setText("Could not restore saved level: " + error);
                    reopenButton_->setEnabled(true);
                    reopenButton_->show();
                }
                continue;
            }
            if (responseId == saveCheckpointRequestId_ && saveCheckpointRequestId_ > 0) {
                saveCheckpointRequestId_ = 0;
                if (!response.value("ok").toBool()) {
                    clearButton_->setEnabled(true);
                    pauseButton_->setEnabled(true);
                    quitButton_->setEnabled(true);
                    statusLabel_->setText("Checkpoint save failed · " + response.value("err").toString());
                } else {
                    QString error;
                    if (writeRunCheckpoint(games_, goal_, startingLives_, lives_, seed_, runSettings_, stage_, levelsCleared_,
                                           blindMode_, currentElapsedMs(), pendingCheckpointStatePath_, error)) {
                        statusLabel_->setText("Level checkpoint saved · advancing");
                        completeClearStage();
                    } else {
                        clearButton_->setEnabled(true);
                        pauseButton_->setEnabled(true);
                        quitButton_->setEnabled(true);
                        statusLabel_->setText(error);
                    }
                }
                continue;
            }
            if (researchRamReadPending_ && responseId == researchRamReadRequestId_) {
                researchRamReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    researchRamMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Experimental RAM completion signal unavailable · clear manually");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (researchRamIsContra_) {
                    if (memory.size() < 0x24 * 2) continue;
                    bool routineOk = false, currentOk = false, bossOk = false;
                    const int routine = memory.mid(0, 2).toInt(&routineOk, 16);
                    const int current = memory.mid((0x30 - 0x18) * 2, 2).toInt(&currentOk, 16);
                    const int bossDefeated = memory.mid((0x3B - 0x18) * 2, 2).toInt(&bossOk, 16);
                    if (routineOk && currentOk && bossOk &&
                        contraClearDetector_.observe(current, bossDefeated, routine == 0x05))
                        confirmResearchRamClear("Contra · stage boss-clear RAM signal confirmed");
                } else {
                    bool stateOk = false, stageOk = false;
                    const int systemState = memory.mid(0, 2).toInt(&stateOk, 16);
                    const int currentStage = memory.mid((0x28 - 0x18) * 2, 2).toInt(&stageOk, 16);
                    if (stateOk && stageOk && castlevaniaClearDetector_.observe(systemState, currentStage))
                        confirmResearchRamClear("Castlevania · stable stage-advance score/map state confirmed");
                }
                continue;
            }
            if (pacmanReadPending_ && responseId == pacmanReadRequestId_) {
                pacmanReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    pacmanCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Pac-Man · RAM completion signal unavailable; clear manually");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 6) {
                    pacmanCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Pac-Man · RAM completion signal unavailable; clear manually");
                    continue;
                }
                bool levelOk = false, pelletsOk = false;
                const int actualLevel = memory.mid(0, 2).toInt(&levelOk, 16);
                const int remainingPellets = memory.mid(4, 2).toInt(&pelletsOk, 16);
                if (!levelOk || !pelletsOk) continue;
                if (saveCheckpointRequestId_ == 0 &&
                    pacmanClearDetector_.observe(actualLevel, remainingPellets)) {
                    pacmanCompletionMonitoring_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    statusLabel_->setText("Pac-Man · maze cleared · showing the clear for 1 second");
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(1000, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
                continue;
            }
            if (smbReadPending_ && responseId == smbReadRequestId_) {
                smbReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    smbCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Super Mario Bros. · RAM completion signal unavailable; clear manually");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 0x15 * 2) {
                    smbCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Super Mario Bros. · RAM completion signal unavailable; clear manually");
                    continue;
                }
                bool worldOk = false, levelOk = false, modeOk = false;
                const int level = memory.mid(0, 2).toInt(&levelOk, 16);
                const int world = memory.mid(3 * 2, 2).toInt(&worldOk, 16);
                const int gameMode = memory.mid(0x14 * 2, 2).toInt(&modeOk, 16);
                if (!worldOk || !levelOk || !modeOk) continue;
                if (smbCompletionMonitoring_ && saveCheckpointRequestId_ == 0 &&
                    smbClearDetector_.observe(world, level, gameMode)) {
                    smbCompletionMonitoring_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    levelPollTimer_.stop();
                    statusLabel_->setText("Super Mario Bros. · level-clear RAM transition confirmed · showing it briefly");
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(500, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
                continue;
            }
            if (zelda2ZeroReadPending_ && responseId == zelda2ZeroReadRequestId_) {
                zelda2ZeroReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    zelda2CompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Zelda II · RAM completion signal unavailable; clear manually");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 0x0D * 2) continue;
                bool e0Ok = false, e5Ok = false, hp0Ok = false;
                const int e0 = memory.mid(0, 2).toInt(&e0Ok, 16);
                const int e5 = memory.mid(5 * 2, 2).toInt(&e5Ok, 16);
                const int hp0 = memory.mid(0x0C * 2, 2).toInt(&hp0Ok, 16);
                if (e0Ok && e5Ok && hp0Ok) {
                    zelda2Enemy0State_ = e0;
                    zelda2Enemy5State_ = e5;
                    zelda2Enemy0Hp_ = hp0;
                }
                continue;
            }
            if (zelda2StateReadPending_ && responseId == zelda2StateReadRequestId_) {
                zelda2StateReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    zelda2CompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Zelda II · RAM completion signal unavailable; clear manually");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 0x8E * 2) {
                    zelda2CompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Zelda II · RAM completion signal unavailable; clear manually");
                    continue;
                }
                bool livesOk = false, lockOk = false, modeOk = false;
                const int lives = memory.mid(0, 2).toInt(&livesOk, 16);
                const int bossLock = memory.mid(0x28 * 2, 2).toInt(&lockOk, 16);
                const int gameMode = memory.mid(0x36 * 2, 2).toInt(&modeOk, 16);
                const auto* spec = stage_ < stages_.size() ? zelda2StageFor(stages_.at(stage_).gameLevel) : nullptr;
                int itemByte = 0;
                bool itemOk = true;
                if (spec && spec->itemIndex >= 0 && spec->itemIndex < 8)
                    itemByte = memory.mid((0x85 + spec->itemIndex) * 2, 2).toInt(&itemOk, 16);
                if (!livesOk || !lockOk || !modeOk || !itemOk) continue;
                if (zelda2CompletionMonitoring_ && saveCheckpointRequestId_ == 0 &&
                    zelda2ClearDetector_.observe(gameMode, lives, bossLock, zelda2Enemy0State_,
                                                 zelda2Enemy0Hp_, zelda2Enemy5State_, itemByte)) {
                    zelda2CompletionMonitoring_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    levelPollTimer_.stop();
                    sendStageOverlay(false);
                    statusLabel_->setText("Zelda II · stage objective cleared · advancing");
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(1000, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
                continue;
            }
            if (kirbyReadPending_ && responseId == kirbyReadRequestId_) {
                kirbyReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    kirbyCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Kirby’s Adventure · RAM completion signal unavailable; clear manually");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 0x3F * 2) {
                    kirbyCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Kirby’s Adventure · RAM completion signal unavailable; clear manually");
                    continue;
                }
                bool worldOk = false, stageOk = false, roomHiOk = false;
                const int world = memory.mid(0x37 * 2, 2).toInt(&worldOk, 16);
                const int stageInWorld = memory.mid(0x38 * 2, 2).toInt(&stageOk, 16);
                const int roomHi = memory.mid(0x3E * 2, 2).toInt(&roomHiOk, 16);
                const auto* spec = stage_ < stages_.size() ? kirbyStageFor(stages_.at(stage_).gameLevel) : nullptr;
                if (!worldOk || !stageOk || !roomHiOk || !spec) continue;
                bool stageBitsOk = false, switchBitsOk = false, bossBitsOk = false;
                const int stageBits = memory.mid(spec->world * 2, 2).toInt(&stageBitsOk, 16);
                const int switchBits = memory.mid((8 + spec->world) * 2, 2).toInt(&switchBitsOk, 16);
                const int bossBits = memory.mid((16 + spec->world) * 2, 2).toInt(&bossBitsOk, 16);
                if (!stageBitsOk || !switchBitsOk || !bossBitsOk) continue;
                if (kirbyCompletionMonitoring_ && saveCheckpointRequestId_ == 0 &&
                    kirbyClearDetector_.observe(world, stageInWorld, roomHi, stageBits, switchBits, bossBits)) {
                    kirbyCompletionMonitoring_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    levelPollTimer_.stop();
                    sendStageOverlay(false);
                    statusLabel_->setText("Kirby’s Adventure · stage cleared · advancing");
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(1000, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
                continue;
            }
            if (ninjaGaidenReadPending_ && responseId == ninjaGaidenReadRequestId_) {
                ninjaGaidenReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    ninjaGaidenCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Ninja Gaiden · RAM completion signal unavailable; clear manually");
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 0x5A * 2) continue;
                bool hpOk = false, stageOk = false, flagOk = false;
                const int hp = memory.mid(0, 2).toInt(&hpOk, 16);
                const int currentStage = memory.mid((0x006D - 0x0065) * 2, 2).toInt(&stageOk, 16);
                const int clearFlag = memory.mid((0x00BE - 0x0065) * 2, 2).toInt(&flagOk, 16);
                if (!hpOk || !stageOk || !flagOk) continue;
                const bool cleared = ninjaGaidenClearDetector_.observe(currentStage, hp, clearFlag);
                if (!ninjaGaidenUnholdSent_ && ninjaGaidenClearDetector_.isArmed()) {
                    sendCheat("UNHOLD 006D");
                    ninjaGaidenUnholdSent_ = true;
                }
                if (ninjaGaidenCompletionMonitoring_ && saveCheckpointRequestId_ == 0 && cleared) {
                    ninjaGaidenCompletionMonitoring_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    levelPollTimer_.stop();
                    statusLabel_->setText("Ninja Gaiden · stage cleared · advancing");
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(1000, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
                continue;
            }
            if (megaManReadPending_ && responseId == megaManReadRequestId_) {
                megaManReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    megaManCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText(QString("%1 · RAM completion signal unavailable; clear manually").arg(megaManActiveTitle_));
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                int expectedHexLen = 0;
                if (megaManActiveTitle_ == "Mega Man") expectedHexLen = 0x2D * 2;
                else if (megaManActiveTitle_ == "Mega Man 2") expectedHexLen = 0x71 * 2;
                else if (megaManActiveTitle_ == "Mega Man 3") expectedHexLen = 0x53 * 2;
                else if (megaManActiveTitle_ == "Mega Man 4") expectedHexLen = 0x0F * 2;
                else if (megaManActiveTitle_ == "Mega Man 5") expectedHexLen = 0x0B * 2;
                else if (megaManActiveTitle_ == "Mega Man 6") expectedHexLen = 0xA0 * 2;
                if (expectedHexLen == 0 || memory.size() < expectedHexLen) {
                    megaManCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText(QString("%1 · RAM completion signal unavailable; clear manually").arg(megaManActiveTitle_));
                    continue;
                }
                const auto readByte = [&](int byteOffset, bool& ok) -> int {
                    return memory.mid(byteOffset * 2, 2).toInt(&ok, 16);
                };
                bool cleared = false;
                if (megaManActiveTitle_ == "Mega Man") {
                    bool sOk = false, bOk = false;
                    const int st = readByte(0x00, sOk);
                    const int boss = readByte(0x2C, bOk);
                    if (sOk && bOk) cleared = megaMan1ClearDetector_.observe(st, boss);
                } else if (megaManActiveTitle_ == "Mega Man 2") {
                    bool sOk = false, bOk = false;
                    const int st = readByte(0x00, sOk);
                    const int boss = readByte(0x70, bOk);
                    if (sOk && bOk) cleared = megaMan2ClearDetector_.observe(st, boss);
                } else if (megaManActiveTitle_ == "Mega Man 3") {
                    bool sOk = false, c1Ok = false, c2Ok = false;
                    const int st = readByte(0x00, sOk);
                    const int c1 = readByte(0x37, c1Ok);
                    const int c2 = readByte(0x52, c2Ok);
                    if (sOk && c1Ok && c2Ok) cleared = megaMan3ClearDetector_.observe(st, c1, c2);
                } else if (megaManActiveTitle_ == "Mega Man 4") {
                    bool sOk = false, mOk = false;
                    const int st = readByte(0x00, sOk);
                    const int mode = readByte(0x0E, mOk);
                    if (sOk && mOk) cleared = megaMan4ClearDetector_.observe(st, mode);
                } else if (megaManActiveTitle_ == "Mega Man 5") {
                    bool sOk = false, mOk = false;
                    const int st = readByte(0x00, sOk);
                    const int mode = readByte(0x0A, mOk);
                    if (sOk && mOk) cleared = megaMan5ClearDetector_.observe(st, mode);
                } else if (megaManActiveTitle_ == "Mega Man 6") {
                    bool sOk = false, cOk = false;
                    const int st = readByte(0x00, sOk);
                    const int cf = readByte(0x9F, cOk);
                    if (sOk && cOk) cleared = megaMan6ClearDetector_.observe(st, cf);
                }
                if (megaManCompletionMonitoring_ && saveCheckpointRequestId_ == 0 && cleared) {
                    megaManCompletionMonitoring_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    levelPollTimer_.stop();
                    sendStageOverlay(false);
                    statusLabel_->setText(QString("%1 · stage cleared · advancing").arg(megaManActiveTitle_));
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(1000, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
                continue;
            }
            if (sonicActClearReadPending_ && responseId == sonicActClearRequestId_) {
                sonicActClearReadPending_ = false;
                if (response.value("ok").toBool()) {
                    const QString memory = response.value("hex").toString().toUpper();
                    if (memory.size() >= 0x25 * 2) {
                        bool objOk = false, routineOk = false;
                        const int objId = memory.mid(0x00 * 2, 2).toInt(&objOk, 16);
                        const int routine = memory.mid(0x24 * 2, 2).toInt(&routineOk, 16);
                        sonic1GotThroughAct_ = objOk && routineOk && objId == 0x3A && routine >= 4;
                    } else {
                        sonic1GotThroughAct_ = false;
                    }
                }
                continue;
            }
            if (sonicReadPending_ && responseId == sonicReadRequestId_) {
                sonicReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    sonicCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText(QString("%1 · RAM completion signal unavailable; clear manually").arg(sonicActiveTitle_));
                    continue;
                }
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 0x0812 * 2) {
                    sonicCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText(QString("%1 · RAM completion signal unavailable; clear manually").arg(sonicActiveTitle_));
                    continue;
                }
                bool modeOk = false, zoneOk = false, actOk = false;
                const int gameMode = memory.mid(0x0000 * 2, 2).toInt(&modeOk, 16);
                const int zone = memory.mid(0x0810 * 2, 2).toInt(&zoneOk, 16);
                const int act = memory.mid(0x0811 * 2, 2).toInt(&actOk, 16);
                if (!modeOk || !zoneOk || !actOk) continue;
                if (sonicCompletionMonitoring_ && saveCheckpointRequestId_ == 0 &&
                    sonicClearDetector_.observe(static_cast<std::uint8_t>(gameMode),
                                                static_cast<std::uint8_t>(zone),
                                                static_cast<std::uint8_t>(act),
                                                sonic1GotThroughAct_)) {
                    sonicCompletionMonitoring_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    levelPollTimer_.stop();
                    statusLabel_->setText(QString("%1 · stage cleared · advancing").arg(sonicActiveTitle_));
                    clearButton_->setEnabled(false);
                    pauseButton_->setEnabled(false);
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    const auto completedStage = stage_;
                    QTimer::singleShot(1000, this, [this, completedStage] {
                        if (stage_ == completedStage) completeClearStage();
                    });
                }
                continue;
            }
            if (drMarioModePending_ && responseId == drMarioModeRequestId_) {
                drMarioModePending_ = false;
                if (!response.value("ok").toBool()) {
                    if (drMarioCompletionMonitoring_)
                        disableDrMarioMonitoring("Dr. Mario · virus counter unavailable; clear manually");
                    continue;
                }
                bool modeOk = false;
                const int mode = response.value("hex").toString().left(2).toInt(&modeOk, 16);
                if (modeOk) drMarioMode_ = mode;
                continue;
            }
            if (drMarioCountPending_ && responseId == drMarioCountRequestId_) {
                drMarioCountPending_ = false;
                if (!response.value("ok").toBool()) {
                    if (drMarioCompletionMonitoring_)
                        disableDrMarioMonitoring("Dr. Mario · virus counter unavailable; clear manually");
                    continue;
                }
                const QString hex = response.value("hex").toString().toUpper();
                if (hex.size() < 2) {
                    if (drMarioCompletionMonitoring_)
                        disableDrMarioMonitoring("Dr. Mario · virus counter response was incomplete; clear manually");
                    continue;
                }
                bool countOk = false;
                const int raw = hex.left(2).toInt(&countOk, 16);
                // Without a frame state the count means nothing on its own.
                if (!countOk || drMarioMode_ < 0 || !drMarioCompletionMonitoring_) continue;
                // $0324 is BCD: $84 is 84 viruses, $04 is 4.
                const int viruses = (raw >> 4) * 10 + (raw & 0x0F);
                if (viruses > 0 && !drMarioSawViruses_ && drMarioMode_ == 0x04) {
                    drMarioSawViruses_ = true;
                    writeDiagnosticMessage(QString("Dr. Mario: %1 viruses left on the board (level %2, $46 = $%3)")
                        .arg(viruses).arg(drMarioStageLevel())
                        .arg(drMarioMode_, 2, 16, QChar('0')).toUpper());
                }
                if (saveCheckpointRequestId_ != 0) continue;
                drMarioClearDetector_.observe(viruses, drMarioMode_);
                if (!drMarioCountdownRunning_ && drMarioClearDetector_.bottleEmpty()) {
                    // The count reached zero during play: hold the three seconds
                    // the run was asked to give the player before the launcher
                    // takes the screen back.
                    drMarioCountdownRunning_ = true;
                    drMarioStartCountdown();
                }
                if (drMarioClearDetector_.cleared()) {
                    drMarioClearConfirmed_ = true;
                    // The zero has now been read twice with the bottle empty, so
                    // the three seconds are all that is left.
                    if (drMarioCountdownElapsed_) advanceDrMarioStage();
                }
                continue;
            }
            if (warioTopStatePending_ && responseId == warioTopStateRequestId_) {
                warioTopStatePending_ = false;
                if (!response.value("ok").toBool()) {
                    if (warioCompletionArmed_) {
                        warioCompletionArmed_ = false;
                        levelPollTimer_.stop();
                        writeDiagnosticMessage("Wario’s Woods: read_ram $0054 failed; RAM completion signal unavailable",
                            "launcher", true);
                        statusLabel_->setText("Wario’s Woods · RAM completion signal unavailable; clear manually");
                    }
                    continue;
                }
                bool topOk = false;
                const int topState = response.value("hex").toString().left(2).toInt(&topOk, 16);
                if (topOk) warioTopState_ = topState;
                continue;
            }
            if (warioReadPending_ && responseId == warioReadRequestId_) {
                warioReadPending_ = false;
                if (!response.value("ok").toBool()) {
                    if (warioCompletionArmed_) {
                        warioCompletionArmed_ = false;
                        levelPollTimer_.stop();
                        writeDiagnosticMessage("Wario’s Woods: read_ram $6291 failed; RAM completion signal unavailable",
                            "launcher", true);
                        statusLabel_->setText("Wario’s Woods · RAM completion signal unavailable; clear manually");
                    }
                    continue;
                }
                const auto& stage = stages_.at(stage_);
                const int level = stage.gameLevel + 1;
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 4) continue;
                bool roundOk = false, sceneOk = false;
                const int actualRound = memory.mid(0, 2).toInt(&roundOk, 16);
                const int sceneByte = memory.mid(2, 2).toInt(&sceneOk, 16);
                if (!roundOk || !sceneOk) continue;
                const QString scene = memory.mid(2, 2);
                if (warioStartPhase_ < 4) {
                    const auto action = rr::advanceWarioStartup(
                        warioStartPhase_, stage.gameLevel, actualRound, sceneByte, warioTopState_);
                    if (action == rr::WarioStartAction::PokeFileSelect) {
                        sendVerifiedCheat("POKE 7B50 00", QStringLiteral("Wario’s Woods round %1").arg(level));
                        sendVerifiedCheat("POKE 6292 04", QStringLiteral("Wario’s Woods round %1").arg(level));
                        writeDiagnosticMessage(QString("Wario’s Woods Round %1: menu scene $%2 -> poked $6292=04 (phase 1)")
                            .arg(level).arg(scene));
                        statusLabel_->setText(QString("Wario’s Woods · Round %1 queued through game RAM")
                            .arg(level));
                    } else if (action == rr::WarioStartAction::PokeRoundSelect) {
                        sendVerifiedCheat("POKE 7B50 00", QStringLiteral("Wario’s Woods round %1").arg(level));
                        sendVerifiedCheat("POKE 6292 07", QStringLiteral("Wario’s Woods round %1").arg(level));
                        warioStartDelayTimer_.start(1800);
                        writeDiagnosticMessage(QString("Wario’s Woods Round %1: file select ($%2) -> poked $6292=07 (phase 2, 1.8s)")
                            .arg(level).arg(scene));
                        statusLabel_->setText(QString("Wario’s Woods · Round %1 set; preparing game start")
                            .arg(level));
                    } else if (action == rr::WarioStartAction::WaitRoundSelect) {
                        warioStartDelayTimer_.start(1800);
                        writeDiagnosticMessage(QString("Wario’s Woods Round %1: round select ($07) reached directly (phase 2, 1.8s)")
                            .arg(level));
                        statusLabel_->setText(QString("Wario’s Woods · Round %1 set; preparing game start")
                            .arg(level));
                    } else if (action == rr::WarioStartAction::ReleaseHoldAndArm) {
                        warioStartDelayTimer_.stop();
                        sendVerifiedCheat("UNHOLD 6291", QStringLiteral("Wario’s Woods round %1").arg(level));
                        warioHoldActive_ = false;
                        warioExpectedRound_ = actualRound;
                        warioClearDetector_.reset(warioExpectedRound_);
                        const bool monitorClear = gameSpecificAutoAdvanceActive(stage, games_.at(stage.gameIndex));
                        warioCompletionArmed_ = monitorClear;
                        levelPollTimer_.stop();
                        levelPollTimer_.setInterval(17);
                        writeDiagnosticMessage(QString("Wario’s Woods Round %1 loaded ($0054=$%2, $6291=$%3, $6292=%4): UNHOLD 6291 sent%5")
                            .arg(level)
                            .arg(warioTopState_, 2, 16, QChar('0')).toUpper()
                            .arg(actualRound, 2, 16, QChar('0')).toUpper()
                            .arg(scene)
                            .arg(monitorClear ? "; completion armed" : "; manual clear"));
                        statusLabel_->setText(monitorClear
                            ? QString("Wario’s Woods · Round %1 loaded · watching for next-round RAM signal").arg(level)
                            : QString("Wario’s Woods · Round %1 loaded; RAM hold released").arg(level));
                        if (monitorClear) {
                            levelPollTimer_.start();
                            pollWarioMode();
                        }
                    }
                } else if (warioCompletionArmed_ && saveCheckpointRequestId_ == 0 && warioTopState_ >= 0 &&
                           warioClearDetector_.observe(actualRound, warioTopState_)) {
                    warioCompletionArmed_ = false;
                    gameSignalTriggered_ = true;
                    sceneAdvanceTriggered_ = true;
                    sceneAutoAdvanceTimer_.stop();
                    levelPollTimer_.stop();
                    writeDiagnosticMessage(QString("Wario’s Woods Round %1 cleared: $6291 advanced $%2 -> $%3 ($0054=$%4)")
                        .arg(level)
                        .arg(warioExpectedRound_, 2, 16, QChar('0')).toUpper()
                        .arg(actualRound, 2, 16, QChar('0')).toUpper()
                        .arg(warioTopState_, 2, 16, QChar('0')).toUpper());
                    statusLabel_->setText("Wario’s Woods · next round entered · advancing");
                    playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                    completeClearStage();
                }
                continue;
            }
            if (!yoshiReadPending_ || responseId != yoshiReadRequestId_) continue;
            yoshiReadPending_ = false;
            if (!response.value("ok").toBool()) {
                if (yoshiCompletionMonitoring_) {
                    yoshiCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Yoshi’s Cookie · RAM completion signal unavailable; clear manually");
                }
                continue;
            }
            const auto& stage = stages_.at(stage_);
            if (games_.at(stage.gameIndex).title != "Yoshi’s Cookie" || stage.gameLevel < 0) continue;
            const int round = stage.gameLevel / 10 + 1;
            const int gameStage = stage.gameLevel % 10 + 1;
            const QString memory = response.value("hex").toString().toUpper();
            if (memory.size() < 0x34 * 2) {
                if (yoshiCompletionMonitoring_) {
                    yoshiCompletionMonitoring_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText("Yoshi’s Cookie · RAM completion signal unavailable; clear manually");
                }
                continue;
            }
            const QString mode = memory.mid(0, 2);
            bool roundOk = false, stageOk = false;
            const int actualRound = memory.mid(0x32 * 2, 2).toInt(&roundOk, 16);
            const int actualStage = memory.mid(0x33 * 2, 2).toInt(&stageOk, 16);
            bool modeOk = false;
            const int actualMode = mode.toInt(&modeOk, 16);
            if (!roundOk || !stageOk || !modeOk) continue;
            if (yoshiCompletionMonitoring_ && saveCheckpointRequestId_ == 0 &&
                yoshiClearDetector_.observe(actualRound, actualStage, actualMode)) {
                yoshiCompletionMonitoring_ = false;
                gameSignalTriggered_ = true;
                sceneAdvanceTriggered_ = true;
                sceneAutoAdvanceTimer_.stop();
                levelPollTimer_.stop();
                statusLabel_->setText("Yoshi’s Cookie · stage clear confirmed · showing it for 1.5 seconds");
                clearButton_->setEnabled(false);
                pauseButton_->setEnabled(false);
                playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
                const auto completedStage = stage_;
                QTimer::singleShot(1500, this, [this, completedStage] {
                    if (stage_ == completedStage) completeClearStage();
                });
                continue;
            }
            if (actualRound != round || actualStage != gameStage) {
                statusLabel_->setText(QString("Yoshi’s Cookie · applying Round %1 / Stage %2 (RAM readback %3 / %4)")
                    .arg(round).arg(gameStage).arg(actualRound).arg(actualStage));
                continue;
            }
            if (yoshiStartPhase_ == 0 && yoshiStartupReady_) {
                yoshiTitleStableReads_ = mode == "01" ? yoshiTitleStableReads_ + 1 : 0;
            }
            if (yoshiStartPhase_ == 0 && yoshiStartupReady_ &&
                yoshiTitleStableReads_ >= 2 && mode == "01") {
                // Wait for the ROM's natural boot/title initialization before
                // advancing its native menu state; never synthesize pad input.
                // Keep the already-presented title frame on screen while the
                // game runs its menu-state transitions and prepares the board.
                // The native window stays visible; only presenting new frames pauses.
                sendDebugRequest(QJsonObject{{"cmd", "visual_hold"}, {"hold", true}, {"frames", 30}});
                yoshiVisualHoldActive_ = true;
                // Write the adjacent mode/transition bytes together.
                sendCheat("POKE 03D9-03DA 12");
                yoshiStartPhase_ = 1;
                statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 selected; opening game menu from RAM")
                    .arg(round).arg(gameStage));
            } else if (yoshiStartPhase_ == 1 && mode == "12") {
                sendCheat("POKE 03D9-03DA 13");
                yoshiStartPhase_ = 2;
            } else if (yoshiStartPhase_ == 2 && mode == "13") {
                sendCheat("POKE 03D9-03DA 14");
                yoshiStartPhase_ = 3;
            } else if (yoshiStartPhase_ == 3 && mode == "14") {
                sendCheat("POKE 03D9-03DA 02");
                yoshiStartPhase_ = 4;
                statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 starting from RAM state")
                    .arg(round).arg(gameStage));
            } else if (yoshiStartPhase_ == 4 && yoshiHoldsActive_ && mode == "02") {
                // Release the selected round/stage after the game's selected
                // start screen is reached, then let it settle before presenting it.
                sendCheat("UNHOLD 040B-040C");
                yoshiHoldsActive_ = false;
                yoshiStartupReady_ = false;
                yoshiTitleStableReads_ = 0;
                yoshiStartupDelayTimer_.stop();
                levelPollTimer_.stop();
                levelPollTimer_.setInterval(yoshiCompletionMonitoring_ ? 17 : 200);
                if (yoshiCompletionMonitoring_) levelPollTimer_.start();
                if (yoshiVisualHoldActive_) {
                    statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 settling start screen")
                        .arg(round).arg(gameStage));
                    yoshiVisualReleaseTimer_.start(120);
                } else {
                    statusLabel_->setText(yoshiCompletionMonitoring_
                        ? QString("Yoshi’s Cookie · Round %1 / Stage %2 loaded · watching for stage-clear RAM")
                            .arg(round).arg(gameStage)
                        : QString("Yoshi’s Cookie · Round %1 / Stage %2 loaded; RAM holds released")
                            .arg(round).arg(gameStage));
                }
            }
        }
    }
    std::vector<std::size_t> allIndexes() const {
        std::vector<std::size_t> result;
        result.reserve(games_.size());
        for (std::size_t i = 0; i < games_.size(); ++i) result.push_back(i);
        return result;
    }
    void playCustomSound(QMediaPlayer& player, const QString& path) {
        if (path.isEmpty()) return;
        if (!QFileInfo::exists(path)) {
            statusLabel_->setText("A selected custom sound file is missing; manage it in the launcher soundboard.");
            return;
        }
        player.stop();
        player.setSource(QUrl::fromLocalFile(path));
        player.play();
    }
    qint64 currentElapsedMs() const {
        return elapsedMs_ + (runClockActive_ ? runClock_.elapsed() : 0);
    }
    void setRunClockActive(bool active) {
        if (runClockActive_ == active) return;
        if (runClockActive_) elapsedMs_ += runClock_.elapsed();
        runClockActive_ = active;
        if (runClockActive_) runClock_.start();
        updateRunTimerDisplay();
    }
    void updateRunTimerDisplay() {
        const qint64 totalSeconds = std::max<qint64>(0, currentElapsedMs() / 1000);
        if (tetrisChallengeMonitoring_ || tetrisGameOverPending_ || tetrisGoalReached_) {
            updateTetrisDisplay();
            return;
        }
        auto formatTime = [](qint64 seconds) {
            const qint64 hours = seconds / 3600;
            const qint64 minutes = (seconds / 60) % 60;
            const qint64 remainder = seconds % 60;
            return hours > 0
                ? QString("%1:%2:%3").arg(hours, 2, 10, QChar('0')).arg(minutes, 2, 10, QChar('0')).arg(remainder, 2, 10, QChar('0'))
                : QString("%1:%2").arg(seconds / 60, 2, 10, QChar('0')).arg(remainder, 2, 10, QChar('0'));
        };
        if (mode_ == RunMode::SoftcoreMedals) {
            timeLabel_->setText(formatTime(totalSeconds));
            timerCaption_->setText(QStringLiteral("/ %1 TARGET").arg(formatTime(survivalTargetSeconds_)));
            progress_->setValue(std::min(survivalTargetSeconds_, static_cast<int>(totalSeconds)));
        } else {
            timeLabel_->setText(formatTime(totalSeconds));
            timerCaption_->clear();
        }
        if (stageClockLabel_) {
            const qint64 splitSeconds = std::max<qint64>(0, (currentElapsedMs() - stageStartElapsedMs_) / 1000);
            stageClockLabel_->setText(QStringLiteral("STAGE %1").arg(formatTime(splitSeconds)));
        }
    }
    void updateSoftcoreMedals(int survivedSeconds) {
        if (mode_ != RunMode::SoftcoreMedals || stage_ >= stages_.size()) return;
        int earnedTier = 0;
        for (int tier = 1; tier <= 3; ++tier) {
            const int threshold = (survivalTargetSeconds_ * tier + 2) / 3;
            if (survivedSeconds >= threshold) earnedTier = tier;
        }
        if (earnedTier <= currentRunMedalTier_) return;
        currentRunMedalTier_ = earnedTier;
        const QString gameId = qs(games_.at(stages_.at(stage_).gameIndex).id);
        QSettings settings;
        const QString settingsKey = "softcore/medals/" + gameId;
        const int previousBest = std::clamp(settings.value(settingsKey, 0).toInt(), 0, 3);
        if (earnedTier > previousBest) {
            settings.setValue(settingsKey, earnedTier);
            settings.sync();
            statusLabel_->setText(QString("NEW %1 MEDAL · SAVED FOR THIS GAME")
                .arg(medalTierName(earnedTier)));
        } else {
            statusLabel_->setText(QString("%1 TIER REACHED · PERSONAL BEST: %2")
                .arg(medalTierName(earnedTier), medalTierName(previousBest)));
        }
        medalLabel_->setText(medalTierName(earnedTier));
    }
    void finishSoftcoreRun() {
        if (softcoreRunFinished_) return;
        softcoreRunFinished_ = true;
        runDisplayTimer_.stop();
        updateSoftcoreMedals(survivalTargetSeconds_);
        recordStageSplit(rr::StageOutcome::Cleared);
        persistRunHistory(rr::RunOutcome::MedalEarned);
        stopGame();
        clearSoundPlayer_.stop();
        lostLifeSoundPlayer_.stop();
        playCustomSound(runWonSoundPlayer_, runWonSoundPath_);
        clearButton_->setEnabled(false);
        pauseButton_->setEnabled(false);
        quitButton_->setText("DONE");
        titleLabel_->setText("GOLD MEDAL!");
        if (targetStageLabel_) targetStageLabel_->hide();
        if (nextStageLabel_) nextStageLabel_->hide();
        const auto& game = games_.at(stages_.at(stage_).gameIndex);
        subtitleLabel_->setText(QString("Survived %1 minutes in %2 · best medal saved to your library")
            .arg(survivalTargetSeconds_ / 60).arg(qs(game.title)));
        statusLabel_->setText("Softcore survival complete.");
        progress_->setValue(survivalTargetSeconds_);
        showPostRunSummary();
    }
    void requestPause(bool pause) {
        if (pendingPauseRequestId_ > 0) return;
        if (process_.state() != QProcess::Running) {
            pauseButton_->setEnabled(false);
            statusLabel_->setText("No game is running.");
            return;
        }
        /* A process paused at the host level has a frozen TCP thread, so it
         * can only be resumed the same way. */
        if (hostPaused_ ||
            !runnerConnected_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) {
            applyHostPause(pause);
            return;
        }
        pendingPauseDesired_ = pause;
        if (activeConsoleName() == QStringLiteral("Genesis")) {
            pendingPauseRequestId_ = sendDebugRequest(QJsonObject{
                {"cmd", "owner_review"},
                {"action", pause ? QStringLiteral("pause") : QStringLiteral("play")},
            });
        } else {
            pendingPauseRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "full_pause"}, {"paused", pause}});
        }
        pauseButton_->setEnabled(false);
        statusLabel_->setText(pause ? "Pausing emulation and audio…" : "Resuming emulation and audio…");
        QTimer::singleShot(1200, this, [this] {
            if (pendingPauseRequestId_ > 0) {
                pendingPauseRequestId_ = 0;
                pauseButton_->setEnabled(true);
                statusLabel_->setText("Pause response timed out · rebuild this native game");
            }
        });
    }
    /* Pause without a runner command channel. Suspending the native process
     * freezes the guest, audio and all engine threads; it is the only pause
     * available for SNES, Game Boy and runners whose debug bridge failed. */
    bool applyHostPause(bool pause) {
        if (process_.state() != QProcess::Running) {
            pauseButton_->setEnabled(false);
            statusLabel_->setText("No game is running.");
            return false;
        }
        QString error;
        if (!setNativeProcessSuspended(process_.processId(), pause, error)) {
            statusLabel_->setText(error);
            return false;
        }
        hostPaused_ = pause;
        paused_ = pause;
        setRunClockActive(!pause);
        if (pause) {
            levelPollTimer_.stop();
        } else if (!levelPollTimer_.isActive()) {
            levelPollTimer_.start();
        }
        pauseButton_->setText(pause ? "▶  RESUME" : "Ⅱ  PAUSE");
        pauseButton_->setEnabled(true);
        statusLabel_->setText(pause ? "Game paused · timer stopped" : "Game resumed");
        return true;
    }
    int ensureResolvedStageTarget(std::size_t stageIndex) {
        if (stageIndex >= stages_.size()) return -1;
        const auto existing = resolvedSnesTargets_.find(stageIndex);
        if (existing != resolvedSnesTargets_.end()) return existing->second;
        const auto& stage = stages_.at(stageIndex);
        const auto& game = games_.at(stage.gameIndex);

        auto pickWeightedFromTable = [&](const NamedSnesLevel* table, int count, QSet<int>& usedSet, const char* openingKey) {
            if (stageIndex == 0) usedSet.clear();
            auto draw = [&]() {
                QVector<int> candidates;
                for (int i = 0; i < count; ++i) {
                    if (!usedSet.contains(table[i].id)) candidates.push_back(i);
                }
                if (candidates.isEmpty()) {
                    usedSet.clear();
                    for (int i = 0; i < count; ++i) candidates.push_back(i);
                }
                const LevelDifficultyRamp ramp =
                    levelDifficultyRamp(static_cast<qsizetype>(stageIndex),
                                        static_cast<qsizetype>(stages_.size()),
                                        runSettings_.rampStyle);
                double total = 0.0;
                QVector<double> weights;
                weights.reserve(candidates.size());
                for (const int i : candidates) {
                    const double weight = levelDifficultyWeight(table[i].difficulty, ramp);
                    weights.push_back(weight);
                    total += weight;
                }
                double roll = QRandomGenerator::global()->generateDouble() * total;
                int chosen = candidates.last();
                for (qsizetype i = 0; i < candidates.size(); ++i) {
                    roll -= weights.at(i);
                    if (roll <= 0.0) {
                        chosen = candidates.at(i);
                        break;
                    }
                }
                const int picked = table[chosen].id;
                usedSet.insert(picked);
                return picked;
            };
            int picked = draw();
            if (stageIndex == 0) picked = avoidRepeatedOpening(picked, openingKey, draw);
            return picked;
        };

        int resolved = stage.gameLevel;
        if (game.title == "Super Mario World") {
            int count = 0;
            const auto* table = smwLevelsTable(count);
            resolved = pickWeightedFromTable(table, count, usedSmwLevels_, "smw/lastOpening");
        } else if (game.title == "Donkey Kong Country") {
            int count = 0;
            const auto* table = dkcLevelsTable(count);
            resolved = pickWeightedFromTable(table, count, usedDkcLevels_, "dkc/lastOpening");
        } else if (game.title == "Super Mario World 2: Yoshi’s Island") {
            int count = 0;
            const auto* table = yiLevelsTable(count);
            resolved = pickWeightedFromTable(table, count, usedYiLevels_, "yi/lastOpening");
        }
        resolvedSnesTargets_[stageIndex] = resolved;
        return resolved;
    }

    QPair<QString, QString> targetStageDisplayFor(std::size_t stageIndex) {
        if (stageIndex >= stages_.size()) return {QString(), QString()};
        const auto& stage = stages_.at(stageIndex);
        const auto& game = games_.at(stage.gameIndex);
        const int target = ensureResolvedStageTarget(stageIndex);
        const auto formatted = formatStageTargetLabel(game, stage, target, tetrisGoalLines_, tetrisTimeLimitSeconds_);
        return {formatted.headline, formatted.detail};
    }

    void updateDisplay() {
        if (stage_ >= stages_.size()) return;
        const auto& stage = stages_.at(stage_);
        const auto& game = games_.at(stage.gameIndex);
        const auto [targetHeadline, targetDetail] = targetStageDisplayFor(stage_);
        if (targetStageLabel_) {
            targetStageLabel_->setText(targetHeadline);
            targetStageLabel_->setVisible(!targetHeadline.isEmpty());
        }
        if (mode_ == RunMode::SoftcoreMedals) {
            levelLabel_->setText(QStringLiteral("SURVIVAL"));
            titleLabel_->setText(qs(game.title));
            subtitleLabel_->setText(QString("Survive for %1 minutes to earn Gold · Bronze and Silver unlock along the way")
                .arg(survivalTargetSeconds_ / 60));
        } else if (practiceMode_) {
            levelLabel_->setText(QStringLiteral("PRACTICE · 01 / 01"));
            titleLabel_->setText(qs(game.title));
        } else {
            levelLabel_->setText(QStringLiteral("LEVEL %1 / %2")
                .arg(std::min(levelsCleared_ + 1, goal_), 2, 10, QChar('0'))
                .arg(goal_, 2, 10, QChar('0')));
            titleLabel_->setText(qs(game.title));
        }
        const bool isTetrisChallenge = mode_ == RunMode::ClassicHearts && game.title == "Tetris";
        clearButton_->setText("✳   NEXT GAME · LEVEL CLEARED   ↗");
        clearButton_->setVisible(mode_ != RunMode::SoftcoreMedals && !isTetrisChallenge);
        if (restartButton_) {
            restartButton_->setVisible((practiceMode_ || mode_ == RunMode::SoftcoreMedals) && !historyRecorded_);
        }
        if (mode_ != RunMode::SoftcoreMedals && game.title == "Tetris" && stage.gameLevel >= 0) {
            subtitleLabel_->setText(QString("NES · speed %1 · clear %2 lines in %3 seconds · timer/goal appear in-game")
                .arg(stage.gameLevel).arg(tetrisGoalLines_).arg(tetrisTimeLimitSeconds_));
        } else if (mode_ != RunMode::SoftcoreMedals) {
            subtitleLabel_->setText(QString("%1 · %2 · catalog stars %3/5 (reference) · pressure %4/5")
                .arg(qs(game.console), targetDetail,
                     QString::number(game.difficulty), QString::number(stage.pressure)));
        }
        if (nextStageLabel_) {
            if (mode_ == RunMode::SoftcoreMedals) {
                nextStageLabel_->hide();
            } else {
                const bool isFinalClear = (levelsCleared_ + 1 >= goal_);
                std::string nextTitle;
                std::string nextTarget;
                if (!isFinalClear && stage_ + 1 < stages_.size()) {
                    const auto& nextGame = games_.at(stages_.at(stage_ + 1).gameIndex);
                    nextTitle = nextGame.title;
                    const auto [_nextHeadline, nextDetail] = targetStageDisplayFor(stage_ + 1);
                    nextTarget = ss(nextDetail);
                }
                const std::string banner = rr::formatNextStageBanner(nextTitle, nextTarget, blindMode_, isFinalClear);
                nextStageLabel_->setText(qs(banner));
                nextStageLabel_->setVisible(!compactMode_ && !banner.empty());
            }
        }
        seedLabel_->setText(blindMode_ ? QStringLiteral("BLIND SEED") : "SEED  " + seed_);
        if (copySeedButton_) copySeedButton_->setVisible((!compactMode_ && !blindMode_) || historyRecorded_);
        if (mode_ == RunMode::SoftcoreMedals) {
            progress_->setRange(0, survivalTargetSeconds_);
            progress_->setValue(std::min(survivalTargetSeconds_, static_cast<int>(currentElapsedMs() / 1000)));
        } else {
            progress_->setRange(0, goal_);
            progress_->setValue(std::clamp(levelsCleared_, 0, goal_));
        }
        heartsWidget_->setHearts(lives_, startingLives_);
    }
    void launchCurrent() {
        if (stage_ >= stages_.size()) return;
        refreshAudioPanelForCurrentStage();
        activeInvincibilityHolds_.clear();
        stageStartElapsedMs_ = currentElapsedMs();
        completionCarry_.clear();
        const auto& stage = stages_.at(stage_);
        const auto& game = games_.at(stage.gameIndex);
        QString executablePath = qs(game.executablePath);
        const QFileInfo binary(executablePath);
        // Every way a stage can be refused is written to the log, so "the game
        // never opened" can be answered from the log alone instead of guessed.
        auto refuseLaunch = [this, &game](const QString& reason) {
            writeDiagnosticMessage(QString("launch of %1 (level %2) refused: %3")
                .arg(qs(game.title)).arg(stages_.at(stage_).gameLevel).arg(reason),
                "launcher", true);
            statusLabel_->setText(reason);
        };
        if (!binary.exists()) {
            refuseLaunch(QString("Native build is missing (requires %1). Use BUILD beside this ROM in the launcher.")
                .arg(requiredRunnerVersionFor(game)));
            return;
        }
        if (!nativeBuildIsCurrent(game)) {
            const QString builtVer = game.buildVersion.empty() ? QStringLiteral("older build") : qs(game.buildVersion);
            /* Name the patches that moved when we can: "the APU port ring
             * changed" is actionable, "requires v74" is not. */
            const QStringList reasons = patchRebuildReasons(game);
            refuseLaunch(reasons.isEmpty()
                ? QString("Native build needs update (%1; Retro Roulette requires %2). Use UPDATE beside this ROM in the launcher.")
                    .arg(builtVer, requiredRunnerVersionFor(game))
                : QString("Native build needs update (%1; changed: %2). Use UPDATE beside this ROM in the launcher.")
                    .arg(builtVer, reasons.join(QStringLiteral(", "))));
            return;
        }
        QString mappingError;
        if (!prepareGamepadMappings(game, binary.absolutePath(), mappingError)) {
            refuseLaunch(mappingError);
            return;
        }
        tetrisCountdownTimer_.stop();
        tetrisGameOverTimer_.stop();
        tetrisChallengeMonitoring_ = false;
        tetrisTimerStarted_ = false;
        tetrisGameOverPending_ = false;
        tetrisGoalReached_ = false;
        tetrisReadPending_ = false;
        tetrisLines_ = 0;
        tetrisSecondsRemaining_ = tetrisTimeLimitSeconds_;
        expectedExit_ = false;
        runnerConnected_ = false;
        cheatRequestCallbacks_.clear();
        paused_ = false;
        hostPaused_ = false;
        pendingPauseRequestId_ = 0;
        pauseButton_->setText("Ⅱ  PAUSE");
        updateRunTimerDisplay();
        /* Usable once the process has actually started. Every console can be
         * paused now: runners with a debug bridge use their pause command, and
         * SNES/GB (or a failed bridge) suspend the native process instead. */
        pauseButton_->setEnabled(false);
        pauseButton_->setToolTip("Freeze the game process and its audio until resumed.");
        startupSocket_.abort();
        startupConnectTimer_.stop();
        levelPollTimer_.stop();
        levelPollTimer_.setInterval(200);
        resetSceneAutoAdvance();
        warioStartDelayTimer_.stop();
        yoshiStartupDelayTimer_.stop();
        yoshiVisualReleaseTimer_.stop();
        yoshiVisualHoldActive_ = false;
        debugResponseBuffer_.clear();
        yoshiReadPending_ = false;
        yoshiHoldsActive_ = false;
        yoshiCompletionMonitoring_ = false;
        yoshiClearDetector_.reset(-1, -1);
        yoshiStartupReady_ = false;
        yoshiTitleStableReads_ = 0;
        yoshiStartPhase_ = 0;
        pacmanReadPending_ = false;
        pacmanCompletionMonitoring_ = false;
        pacmanClearDetector_.reset(-1);
        smbReadPending_ = false;
        smbCompletionMonitoring_ = false;
        smbClearDetector_.reset(-1, -1);
        drMarioModePending_ = false;
        drMarioCountPending_ = false;
        drMarioCompletionMonitoring_ = false;
        drMarioMode_ = -1;
        drMarioCountdownRunning_ = false;
        drMarioCountdownElapsed_ = false;
        drMarioClearConfirmed_ = false;
        drMarioSawViruses_ = false;
        drMarioClearDetector_.reset();
        zelda2ZeroReadPending_ = false;
        zelda2StateReadPending_ = false;
        zelda2CompletionMonitoring_ = false;
        zelda2Enemy0State_ = 0;
        zelda2Enemy0Hp_ = 0;
        zelda2Enemy5State_ = 0;
        zelda2ClearDetector_.reset(rr::Zelda2ClearDetector::Objective::BossDefeat);
        kirbyReadPending_ = false;
        kirbyCompletionMonitoring_ = false;
        kirbyClearDetector_.reset(-1, -1);
        ninjaGaidenReadPending_ = false;
        ninjaGaidenCompletionMonitoring_ = false;
        ninjaGaidenUnholdSent_ = false;
        ninjaGaidenClearDetector_.reset(-1);
        megaManReadPending_ = false;
        megaManCompletionMonitoring_ = false;
        megaManActiveTitle_.clear();
        megaMan1ClearDetector_.reset(-1);
        megaMan2ClearDetector_.reset(-1);
        megaMan3ClearDetector_.reset(-1);
        megaMan4ClearDetector_.reset(-1);
        megaMan5ClearDetector_.reset(-1);
        megaMan6ClearDetector_.reset(-1);
        sonicReadPending_ = false;
        sonicActClearReadPending_ = false;
        sonic1GotThroughAct_ = false;
        sonicCompletionMonitoring_ = false;
        sonicActiveTitle_.clear();
        sonicClearDetector_.reset(0, false, false, false);
        warioTopStatePending_ = false;
        warioTopState_ = -1;
        warioReadPending_ = false;
        warioHoldActive_ = false;
        warioCompletionArmed_ = false;
        warioExpectedRound_ = -1;
        warioStartPhase_ = 0;
        warioClearDetector_.reset(-1);
        gameSignalTriggered_ = false;
        nextDebugRequestId_ = 1;
        startupPort_ = availableLocalPort();
        /* gbcllr has no debug TCP channel (unlike the NES and Genesis runners),
         * so a GB stage must not wait for a connection that cannot arrive. */
        debugConnectionEnabled_ = game.console != "SNES" && game.console != "GB" && startupPort_ > 0;
        QString runtimeRom;
        QString runtimeRomError;
        if (!prepareRuntimeRom(game, runtimeRom, runtimeRomError)) {
            refuseLaunch(runtimeRomError);
            return;
        }
        QStringList arguments{runtimeRom};
        const bool rewindEnabled = rewindUnlocked_;
        const int rewindSeconds = configuredRewindSeconds();
        if (game.console == "NES") {
            QString runnerConfig;
            QString configError;
            if (!prepareRunnerConfig(game, binary.absolutePath(), rewindEnabled, rewindSeconds, runnerConfig, configError)) {
                refuseLaunch(configError);
                return;
            }
            arguments << "--config" << runnerConfig;
        } else if (game.console == "GB") {
            /* gbcllr takes its bindings, volume and rewind switch from a
             * profile directory and needs to be told to open a window. The
             * profile keeps the battery save and the state slots too, so that
             * directory -- not the build tree -- is the session boundary. */
            QString profileError;
            if (!prepareGameboyProfile(game, rewindEnabled, profileError)) {
                refuseLaunch(profileError);
                return;
            }
            /* The code list is written even when it is empty. Two reasons: the
             * engine was started with this path, so a file that disappeared
             * would be a stale state rather than "no cheats", and an empty file
             * is what switches its cheat register off. A reward rewrites it
             * while the game runs; see gameboyCheatListPath. */
            if (!writeGameboyCheatList(game, false, profileError)) {
                refuseLaunch(profileError);
                return;
            }
            arguments = {QStringLiteral("--window"), QStringLiteral("--rom"), runtimeRom,
                         QStringLiteral("--profile"), gameboyProfileDirectory(game),
                         QStringLiteral("--cheats"), gameboyCheatListPath(game)};
        } else {
            prepareConsoleAudioAndRewindConfig(game, binary.absolutePath(), rewindEnabled, rewindSeconds);
            if (game.console == "Genesis") {
                arguments << "--no-launcher";
            }
        }
        if ((game.title == "Donkey Kong Classics" || game.title == "Dr. Mario" || game.title == "Super Mario Bros." || game.title == "Excitebike" ||
             game.title == "Mario & Yoshi" || game.title == "Metroid" || game.title == "Ninja Gaiden" ||
             game.title == "Mike Tyson’s Punch-Out!!" || game.title == "Ghosts’n Goblins (USA)" || game.title == "Contra" || game.title == "Tetris" ||
             game.title == "Teenage Mutant Hero Turtles" || game.title == "Zelda II: The Adventure of Link" ||
             game.title == "Kirby’s Adventure" || isMegaManTitle(qs(game.title))) &&
            resumeStatePath_.isEmpty()) {
            QString inputPath;
            QString inputError;
            if (!prepareRuntimeInput(game, stage, inputPath, inputError)) {
                refuseLaunch(inputError);
                return;
            }
            // --input forces NESRecomp's host into headless mode (600 frames
            // by default); use --window-input for scheduled startup RAM cheats.
            arguments << "--window-input" << inputPath;
        }
        if (debugConnectionEnabled_) {
            arguments << (game.console == "Genesis" ? QStringLiteral("--port") : QStringLiteral("--tcp"))
                      << QString::number(startupPort_);
        }
        reopenButton_->hide();
        reopenButton_->setEnabled(false);
        process_.setProgram(binary.absoluteFilePath());
        process_.setArguments(arguments);
        process_.setWorkingDirectory(binary.absolutePath());
        QProcessEnvironment gameEnvironment = QProcessEnvironment::systemEnvironment();
        // Both NES and SNES runners automatically write the closing game's RAM
        // to RR_MEM_DUMP_DIR/last-game-ram.txt on exit (overwriting prior dumps).
        const QString dumpDir = memoryDumpDirectory();
        for (const QFileInfo& stale : QDir(dumpDir).entryInfoList(QStringList() << QStringLiteral("dump-*"),
                                                                 QDir::Files))
            QFile::remove(stale.absoluteFilePath());
        QFile::remove(dumpDir + QStringLiteral("/request"));
        gameEnvironment.insert(QStringLiteral("RR_MEM_DUMP_DIR"), dumpDir);
        const bool allowBackgroundInput = configuredAllowBackgroundControllerInput();
        gameEnvironment.insert(QStringLiteral("RR_ALLOW_BACKGROUND_INPUT"),
                               allowBackgroundInput ? QStringLiteral("1") : QStringLiteral("0"));
        gameEnvironment.insert(QStringLiteral("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"),
                               allowBackgroundInput ? QStringLiteral("1") : QStringLiteral("0"));
        gameEnvironment.insert(QStringLiteral("RR_SAVESTATES_UNLOCKED"),
                               savestatesUnlocked_ ? QStringLiteral("1") : QStringLiteral("0"));
        gameEnvironment.insert(QStringLiteral("RR_REWIND_UNLOCKED"),
                               rewindEnabled ? QStringLiteral("1") : QStringLiteral("0"));
        rewindTriggerSeq_ = 0;
        writeLiveRewindControlFile(rewindEnabled,
                                   rr::rewindDepthForSeconds(rewindSeconds),
                                   rr::kRewindCaptureIntervalFrames,
                                   0, 0);
        gameEnvironment.insert(QStringLiteral("RR_REWIND_CONTROL_FILE"), rewindControlFilePath());
        /* The viewer effects channel, told to every runner.
         *
         * It was never exported before, which is why Ink Splat and the rest did
         * nothing anywhere except the NES runner -- and that one only because its
         * effect runtime is compiled into the binary with a global fallback. The
         * file is written by the launcher whenever a viewer buys an effect; this
         * is the other half of that contract.
         *
         * Write an empty state first, exactly as the rewind file is reset on
         * launch: a leftover ttl from the previous game would otherwise greet the
         * next one with somebody else's ink on the screen. */
        writeLiveEffectsControlFile(LiveEffect{}, 0);
        gameEnvironment.insert(QStringLiteral("RR_EFFECTS_CONTROL_FILE"), effectsControlFilePath());
        /* One window name for a capture tool to lock onto.
         *
         * Every runner names its own window differently -- the SNES host takes
         * the cartridge header, the Genesis host the spec's display name, the
         * Game Boy host a per-cartridge string from its own table -- so an OBS
         * window-capture source had to be reconfigured per title, and a title
         * that renamed itself mid-run silently broke the one it had. Setting
         * this makes every game window read exactly "Retro Roulette".
         *
         * Exact, with no per-game suffix: OBS matches a capture source on the
         * whole window name and has no wildcards, so "<base> · <title>" is no
         * easier to capture than the bare title was. The run panel identifies
         * the title instead. */
        if (configuredUnanimousGameWindowTitle()) {
            gameEnvironment.insert(QStringLiteral("RR_WINDOW_TITLE"),
                                   QStringLiteral("Retro Roulette"));
        }
        {
            const int audioMasterPct = configuredCueVolumePercent();
            const int audioGamePct = configuredGameVolumePercent(qs(game.id));
            const bool audioNormalize = configuredAudioNormalize();
            const bool audioMuted = configuredMasterMuted();
            const QString audioGameId = qs(game.id);
            writeLiveAudioControlFile(audioMasterPct, audioGamePct, audioNormalize, audioMuted, audioGameId);
            gameEnvironment.insert(QStringLiteral("RR_AUDIO_MASTER"), QString::number(audioMasterPct));
            gameEnvironment.insert(QStringLiteral("RR_AUDIO_GAME"), QString::number(audioGamePct));
            gameEnvironment.insert(QStringLiteral("RR_AUDIO_GAME_ID"), audioGameId);
            gameEnvironment.insert(QStringLiteral("RR_AUDIO_NORMALIZE"), audioNormalize ? QStringLiteral("1") : QStringLiteral("0"));
            gameEnvironment.insert(QStringLiteral("RR_AUDIO_MUTE"), audioMuted ? QStringLiteral("1") : QStringLiteral("0"));
            gameEnvironment.insert(QStringLiteral("RR_AUDIO_CONTROL_FILE"), audioControlFilePath());
        }
        QString runtimeInvincibilityHolds;
        if (game.console == "SNES" || game.console == "Genesis") {
            runtimeInvincibilityHolds = formatRuntimeInvincibilityHolds(game, invincibilityEnabled_, invincibilityTitles_);
            writeLiveInvincibilityControlFile(runtimeInvincibilityHolds);
            gameEnvironment.insert(QStringLiteral("RR_INVINCIBILITY_HOLDS"), runtimeInvincibilityHolds);
            gameEnvironment.insert(QStringLiteral("RR_INVINCIBILITY_CONTROL_FILE"), invincibilityControlFilePath());
            if (!runtimeInvincibilityHolds.isEmpty()) {
                writeDiagnosticMessage(QStringLiteral("Invincibility override active for %1 (%2)")
                    .arg(qs(game.title), runtimeInvincibilityHolds));
            }
        }
        if (verboseLogging) {
            gameEnvironment.insert(QStringLiteral("RR_VERBOSE"), QStringLiteral("1"));
            // The runtime traces stop after RR_FRAME_TRACE frames, default 240
            // -- about four seconds, i.e. the boot sequence of a SNES title and
            // nothing after it. A picture that only misbehaves once the title
            // screen is up needs a window that reaches it, so verbose runs carry
            // a forty-second default. An explicit setting in the environment
            // still wins, and RR_FRAME_TRACE_START moves the window forward
            // without lengthening it.
            if (!gameEnvironment.contains(QStringLiteral("RR_FRAME_TRACE")))
                gameEnvironment.insert(QStringLiteral("RR_FRAME_TRACE"), QStringLiteral("2400"));
            if (!gameEnvironment.contains(QStringLiteral("RR_FRAME_TRACE_START")))
                gameEnvironment.insert(QStringLiteral("RR_FRAME_TRACE_START"), QStringLiteral("0"));
        }
        // SNESRecomp's reference SPC timeline. Its compiled default is the legacy
        // per-frame-rebased model, in which a guest that synchronises with the
        // sound driver from inside its NMI handler -- Super Mario World polls
        // $2140 before it finishes the field's VRAM/DMA work -- loses the
        // handshake often enough that alternate frames are presented half
        // updated (the SMW title screen strobed between a complete picture and a
        // black one). The master-clock timeline removes the rebasing: the SPC's
        // time is the CPU's master clock, as on hardware.
        // That is the two hosted titles' reason to run it, and it is not a
        // reason for any other title to. Every one of the framework's own
        // companion projects runs the compiled default, so forcing the
        // reference timeline on an unqualified game is a deviation nobody has
        // justified: Teenage Mutant Ninja Turtles IV parks its main loop on
        // $2140 waiting for a byte its driver never sends, and the timeline is
        // what decides how those two sides see each other's writes. So the
        // hosted titles keep the reference timeline, everything else gets the
        // framework's own default, and an explicit setting in the environment
        // still wins for any of them.
        if (game.console == "SNES") {
            gameEnvironment.insert(QStringLiteral("SNESRECOMP_REWIND"),
                                   rewindEnabled ? QStringLiteral("1") : QStringLiteral("0"));
            gameEnvironment.insert(QStringLiteral("SNESRECOMP_REWIND_DEPTH"),
                                   QString::number(rr::rewindDepthForSeconds(rewindSeconds)));
            gameEnvironment.insert(QStringLiteral("SNESRECOMP_REWIND_INTERVAL"),
                                   QString::number(rr::kRewindCaptureIntervalFrames));
            const bool hostedSnes = game.title == "Super Mario World" ||
                game.title == "Donkey Kong Country" ||
                game.title == "Super Mario World 2: Yoshi’s Island";
            const bool inheritedTimeline =
                gameEnvironment.contains(QStringLiteral("SNESRECOMP_APU_MASTER_CLOCK"));
            if (hostedSnes && !inheritedTimeline)
                gameEnvironment.insert(QStringLiteral("SNESRECOMP_APU_MASTER_CLOCK"), QStringLiteral("1"));
            // Which timeline this process is about to run decides the SMW
            // title-screen strobe, and the native side only reports the APU
            // timeline when its verbose traces are on. Name it here so a
            // support log always answers the question.
            writeDiagnosticMessage(QStringLiteral("SNES SPC timeline: %1")
                                       .arg(inheritedTimeline
                                                ? QStringLiteral("inherited from the environment (%1=%2)")
                                                      .arg(QStringLiteral("SNESRECOMP_APU_MASTER_CLOCK"),
                                                           gameEnvironment.value(QStringLiteral(
                                                               "SNESRECOMP_APU_MASTER_CLOCK")))
                                                : hostedSnes
                                                      ? QStringLiteral("master clock (the hosted titles' timeline)")
                                                      : QStringLiteral("framework default (per-frame rebasing)")),
                                   "apu");
            if (game.title == "Super Mario World") {
                int count = 0;
                const auto* levels = smwLevelsTable(count);
                const int targetLevel = ensureResolvedStageTarget(stage_);
                int targetDifficulty = 0;
                const char* targetName = "";
                for (int i = 0; i < count; ++i) {
                    if (levels[i].id == targetLevel) {
                        targetDifficulty = levels[i].difficulty;
                        targetName = levels[i].name;
                        break;
                    }
                }
                writeDiagnosticMessage(QStringLiteral(
                    "SMW random level: 0x%1 %2 (stage %3/%4, difficulty %5/10, ramp target %6)")
                                           .arg(QString::number(targetLevel, 16),
                                                QString::fromLatin1(targetName))
                                           .arg(stage_ + 1)
                                           .arg(stages_.size())
                                           .arg(targetDifficulty)
                                           .arg(levelDifficultyRamp(stage_, stages_.size(),
                                                                    runSettings_.rampStyle).target,
                                                0, 'f', 1));
                gameEnvironment.insert(QStringLiteral("RR_SMW_TARGET_LEVEL"),
                                       QString::number(targetLevel, 16));
                if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                    gameEnvironment.insert(QStringLiteral("RR_SMW_AUTO_ADVANCE"),
                                           QStringLiteral("1"));
                }
            } else if (game.title == "Donkey Kong Country") {
                int count = 0;
                const auto* levels = dkcLevelsTable(count);
                const int targetLevel = ensureResolvedStageTarget(stage_);
                const char* targetName = "";
                int targetDifficulty = 0;
                for (int i = 0; i < count; ++i) {
                    if (levels[i].id == targetLevel) {
                        targetName = levels[i].name;
                        targetDifficulty = levels[i].difficulty;
                        break;
                    }
                }
                gameEnvironment.insert(QStringLiteral("RR_DKC_TARGET_LEVEL"),
                                       QString::number(targetLevel, 16));
                if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                    gameEnvironment.insert(QStringLiteral("RR_DKC_AUTO_ADVANCE"),
                                           QStringLiteral("1"));
                }
                writeDiagnosticMessage(QStringLiteral(
                    "DKC random level: 0x%1 %2 (gauntlet %3/%4, difficulty %5/10, "
                    "ramp target %6)")
                                           .arg(QString::number(targetLevel, 16),
                                                QString::fromLatin1(targetName))
                                           .arg(stage_ + 1)
                                           .arg(stages_.size())
                                           .arg(targetDifficulty)
                                           .arg(levelDifficultyRamp(stage_, stages_.size(), runSettings_.rampStyle).target,
                                                0, 'f', 1));
            } else if (game.title == "Teenage Mutant Ninja Turtles IV: Turtles in Time") {
                const int stageIndex = stage.gameLevel >= 0 && stage.gameLevel <= 9
                    ? stage.gameLevel : -1;
                if (stageIndex >= 0) {
                    gameEnvironment.insert(QStringLiteral("RR_TMNT4_TARGET_STAGE"),
                                           QString::number(stageIndex));
                    if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                        gameEnvironment.insert(QStringLiteral("RR_TMNT4_AUTO_ADVANCE"),
                                               QStringLiteral("1"));
                    }
                    writeDiagnosticMessage(QStringLiteral(
                        "TMNT IV random scene: %1 (%2/10, index %3, gauntlet %4/%5)%6")
                                               .arg(tmnt4StageName(stageIndex))
                                               .arg(stageIndex + 1)
                                               .arg(stageIndex)
                                               .arg(stage_ + 1)
                                               .arg(stages_.size())
                                               .arg(stageIndex == 0
                                                        ? QStringLiteral(" — the game's own start")
                                                        : QString()));
                } else {
                    writeDiagnosticMessage(QStringLiteral(
                        "TMNT IV stage: none drawn; the game's own start is used"));
                }
            } else if (game.title == "Super Mario World 2: Yoshi’s Island") {
                int count = 0;
                const auto* levels = yiLevelsTable(count);
                const int targetLevel = ensureResolvedStageTarget(stage_);
                int targetDifficulty = 0;
                const char* targetName = "";
                for (int i = 0; i < count; ++i) {
                    if (levels[i].id == targetLevel) {
                        targetDifficulty = levels[i].difficulty;
                        targetName = levels[i].name;
                        break;
                    }
                }
                gameEnvironment.insert(QStringLiteral("RR_YI_TARGET_LEVEL"),
                                       QString::number(targetLevel, 16));
                if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                    gameEnvironment.insert(QStringLiteral("RR_YI_AUTO_ADVANCE"),
                                           QStringLiteral("1"));
                }
                writeDiagnosticMessage(QStringLiteral(
                    "Yoshi's Island random level: 0x%1 %2 (gauntlet %3/%4, difficulty %5/10, "
                    "ramp target %6)")
                                           .arg(QString::number(targetLevel, 16),
                                                QString::fromLatin1(targetName))
                                           .arg(stage_ + 1)
                                           .arg(stages_.size())
                                           .arg(targetDifficulty)
                                           .arg(levelDifficultyRamp(stage_, stages_.size(), runSettings_.rampStyle).target,
                                                0, 'f', 1));
            } else if (rr::isSuperBombermanTitle(game.title) && stage.gameLevel >= 0) {
                if (const auto* spec = rr::superBombermanStageFor(game.title, stage.gameLevel)) {
                    const QString slug = game.title == "Super Bomberman" ? QStringLiteral("SB1")
                        : game.title == "Super Bomberman 2" ? QStringLiteral("SB2")
                        : game.title == "Super Bomberman 3" ? QStringLiteral("SB3")
                        : game.title == "Super Bomberman 4" ? QStringLiteral("SB4")
                        : QStringLiteral("SB5");
                    const QString targetHex = QStringLiteral("%1").arg(spec->stageId, 2, 16, QChar('0'));
                    gameEnvironment.insert(QStringLiteral("RR_%1_TARGET_STAGE").arg(slug), targetHex);
                    const bool sb3AllSubstages = game.title == "Super Bomberman 3" &&
                        QSettings().value("superBomberman3/allSubstages", false).toBool();
                    if (sb3AllSubstages) {
                        gameEnvironment.insert(QStringLiteral("RR_SB3_ALL_SUBSTAGES"), QStringLiteral("1"));
                    }
                    if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                        gameEnvironment.insert(QStringLiteral("RR_%1_AUTO_ADVANCE").arg(slug),
                                               QStringLiteral("1"));
                    }
                    writeDiagnosticMessage(QStringLiteral(
                        "%1 target stage: 0x%2 %3 (gauntlet %4/%5%6)")
                                               .arg(qs(game.title), targetHex,
                                                    QString::fromLatin1(spec->name))
                                               .arg(stage_ + 1)
                                               .arg(stages_.size())
                                               .arg(sb3AllSubstages ? QStringLiteral(", all substages") : QString()));
                }
            } else if (game.title == "Arkanoid: Doh It Again" && stage.gameLevel >= 0) {
                const int roundIdx = std::clamp(stage.gameLevel, 0, rr::kArkanoidStageCount - 1);
                const QString targetHex = QStringLiteral("%1").arg(roundIdx, 2, 16, QChar('0'));
                gameEnvironment.insert(QStringLiteral("RR_ARKANOID_TARGET_STAGE"), targetHex);
                if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                    gameEnvironment.insert(QStringLiteral("RR_ARKANOID_AUTO_ADVANCE"), QStringLiteral("1"));
                }
                writeDiagnosticMessage(QStringLiteral("Arkanoid target round: 0x%1 (Round %2/%3, gauntlet %4/%5)")
                    .arg(targetHex).arg(roundIdx + 1).arg(rr::kArkanoidStageCount)
                    .arg(stage_ + 1).arg(stages_.size()));
            } else if (game.title == "Bust-A-Move" && stage.gameLevel >= 0) {
                const int roundNum = std::clamp(stage.gameLevel, 0, rr::kBustAMoveStageCount - 1) + 1;
                const QString targetHex = QStringLiteral("%1").arg(roundNum, 2, 16, QChar('0'));
                gameEnvironment.insert(QStringLiteral("RR_BAM_TARGET_STAGE"), targetHex);
                if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                    gameEnvironment.insert(QStringLiteral("RR_BAM_AUTO_ADVANCE"), QStringLiteral("1"));
                }
                writeDiagnosticMessage(QStringLiteral("Bust-A-Move target round: 0x%1 (Round %2/%3, gauntlet %4/%5)")
                    .arg(targetHex).arg(roundNum).arg(rr::kBustAMoveStageCount)
                    .arg(stage_ + 1).arg(stages_.size()));
            } else if (game.title == "Contra III: The Alien Wars" && stage.gameLevel >= 0) {
                const int stageNum = std::clamp(stage.gameLevel, 0, rr::kContra3StageCount - 1) + 1;
                gameEnvironment.insert(QStringLiteral("RR_C3_TARGET_STAGE"), QString::number(stageNum));
                if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                    gameEnvironment.insert(QStringLiteral("RR_C3_AUTO_ADVANCE"), QStringLiteral("1"));
                }
                writeDiagnosticMessage(QStringLiteral("Contra III target stage: %1 (%2, gauntlet %3/%4)")
                    .arg(stageNum).arg(QString::fromLatin1(rr::contra3StageName(stage.gameLevel)))
                    .arg(stage_ + 1).arg(stages_.size()));
            } else if (rr::isSnesHostedStageTitle(game.title) && stage.gameLevel >= 0) {
                if (const auto* spec = rr::snesStageFor(game.title, stage.gameLevel)) {
                    const QString prefix = game.title == "Donkey Kong Country 2: Diddy’s Kong Quest"
                        ? QStringLiteral("RR_DKC2")
                        : game.title == "Donkey Kong Country 3: Dixie Kong’s Double Trouble!"
                            ? QStringLiteral("RR_DKC3")
                            : game.title == "Mega Man 7"
                                ? QStringLiteral("RR_MM7")
                                : game.title == "Mega Man X"
                                    ? QStringLiteral("RR_MMX")
                                    : game.title == "Mega Man X2"
                                        ? QStringLiteral("RR_MMX2")
                                        : game.title == "Mega Man X3"
                                            ? QStringLiteral("RR_MMX3")
                                            : game.title == "The Jungle Book"
                                                ? QStringLiteral("RR_JB")
                                                : game.title == "The Lion King"
                                                    ? QStringLiteral("RR_TLK")
                                                    : game.title == "Kirby Super Star"
                                                    ? QStringLiteral("RR_KSS")
                                                    : game.title == "Kirby’s Dream Course"
                                                        ? QStringLiteral("RR_KDC")
                                                        : game.title == "Super Castlevania IV"
                                                            ? QStringLiteral("RR_SCIV")
                                                            : game.title == "Super Ghouls ’N Ghosts"
                                                                ? QStringLiteral("RR_SGNG")
                                                                : QStringLiteral("RR_SMAS");
                    const QString targetHex = QStringLiteral("%1").arg(spec->stageId, 2, 16, QChar('0'));
                    gameEnvironment.insert(prefix + QStringLiteral("_TARGET_STAGE"), targetHex);
                    if (experimentalAutoAdvance_ && mode_ != RunMode::SoftcoreMedals) {
                        gameEnvironment.insert(prefix + QStringLiteral("_AUTO_ADVANCE"), QStringLiteral("1"));
                    }
                    writeDiagnosticMessage(QStringLiteral("%1 target stage: 0x%2 (%3, gauntlet %4/%5)")
                        .arg(QString::fromStdString(game.title), targetHex,
                             QString::fromLatin1(spec->name))
                        .arg(stage_ + 1).arg(stages_.size()));
                }
            }
        } else if (game.console == "Genesis") {
            if (debugConnectionEnabled_) {
                gameEnvironment.insert(QStringLiteral("GENESIS_OWNER_REVIEW"), QStringLiteral("1"));
            }
            if (rr::isSonicTitle(game.title) && stage.gameLevel >= 0) {
                if (const auto* spec = rr::sonicStageFor(game.title, stage.gameLevel)) {
                    const QString targetHex = QStringLiteral("0x%1")
                        .arg(spec->zoneAct, 4, 16, QChar('0'));
                    gameEnvironment.insert(QStringLiteral("RR_SONIC_TARGET_STAGE"), targetHex);
                    writeDiagnosticMessage(QStringLiteral("%1 target stage: %2 (%3)")
                        .arg(qs(game.title), QString::fromLatin1(spec->name), targetHex), "genesis");
                }
            }
        }
        process_.setProcessEnvironment(gameEnvironment);
        // The line that answers "did the game even start?" from a log.
        writeDiagnosticMessage(QString("launching %1 (level %2): %3 %4")
            .arg(qs(game.title)).arg(stage.gameLevel)
            .arg(binary.absoluteFilePath(), process_.arguments().join(QLatin1Char(' '))));
        triage_ = NativeRunTriage();
        triageCarry_.clear();
        process_.start();
        syncRunThemeAndRewindUi();
#ifdef Q_OS_WIN
        if (const qint64 pid = process_.processId(); pid > 0) {
            AllowSetForegroundWindow(static_cast<DWORD>(pid));
        }
        gameWindowHwnd_ = nullptr;
        gameWindowConsole_ = qs(game.console);
        gameWindowPositioned_ = false;
        gameWindowRaised_ = false;
        gameWindowLastPos_.reset();
        gameWindowLastMaximized_.reset();
        gameWindowTrackTimer_.setInterval(50);
        gameWindowTrackTimer_.start();
#endif
        statusLabel_->setText((debugConnectionEnabled_
            ? QStringLiteral("Starting game · connecting state helper…")
            : QStringLiteral("Starting native game…")) +
            (runtimeInvincibilityHolds.isEmpty() ? QString() : QStringLiteral(" · INVINCIBLE")));
    }
    void stopGame() {
        /* SIGSTOP/NtSuspendProcess also freezes the process's signal handling,
         * so a paused game must be thawed before terminate() can be delivered. */
        if (hostPaused_) {
            if (process_.state() == QProcess::Running) {
                QString ignored;
                setNativeProcessSuspended(process_.processId(), false, ignored);
            }
            hostPaused_ = false;
            paused_ = false;
        }
        writeLiveInvincibilityControlFile(QString());
        setRunClockActive(false);
        if (tetrisChallengeMonitoring_ || tetrisGameOverPending_ || tetrisGoalReached_) sendTetrisOverlay(false);
        if (zelda2CompletionMonitoring_ || kirbyCompletionMonitoring_ || megaManCompletionMonitoring_) sendStageOverlay(false);
#ifdef Q_OS_WIN
        gameWindowTrackTimer_.stop();
        gameWindowHwnd_ = nullptr;
#endif
        tetrisCountdownTimer_.stop();
        tetrisGameOverTimer_.stop();
        tetrisChallengeMonitoring_ = false;
        tetrisTimerStarted_ = false;
        tetrisGameOverPending_ = false;
        tetrisGoalReached_ = false;
        tetrisReadPending_ = false;
        if (runnerConnected_ && startupSocket_.state() == QAbstractSocket::ConnectedState &&
            process_.state() == QProcess::Running &&
            activeConsoleName() == QStringLiteral("NES")) {
            dumpNesRamBeforeStop();
        }
        activeInvincibilityHolds_.clear();
        runnerConnected_ = false;
        startupConnectTimer_.stop();
        levelPollTimer_.stop();
        levelPollTimer_.setInterval(200);
        resetSceneAutoAdvance();
        warioStartDelayTimer_.stop();
        yoshiStartupDelayTimer_.stop();
        yoshiVisualReleaseTimer_.stop();
        yoshiVisualHoldActive_ = false;
        yoshiReadPending_ = false;
        yoshiHoldsActive_ = false;
        yoshiCompletionMonitoring_ = false;
        yoshiClearDetector_.reset(-1, -1);
        yoshiStartupReady_ = false;
        yoshiTitleStableReads_ = 0;
        yoshiStartPhase_ = 0;
        pacmanReadPending_ = false;
        pacmanCompletionMonitoring_ = false;
        pacmanClearDetector_.reset(-1);
        smbReadPending_ = false;
        smbCompletionMonitoring_ = false;
        smbClearDetector_.reset(-1, -1);
        drMarioModePending_ = false;
        drMarioCountPending_ = false;
        drMarioCompletionMonitoring_ = false;
        drMarioMode_ = -1;
        drMarioCountdownRunning_ = false;
        drMarioCountdownElapsed_ = false;
        drMarioClearConfirmed_ = false;
        drMarioSawViruses_ = false;
        drMarioClearDetector_.reset();
        zelda2ZeroReadPending_ = false;
        zelda2StateReadPending_ = false;
        zelda2CompletionMonitoring_ = false;
        zelda2Enemy0State_ = 0;
        zelda2Enemy0Hp_ = 0;
        zelda2Enemy5State_ = 0;
        zelda2ClearDetector_.reset(rr::Zelda2ClearDetector::Objective::BossDefeat);
        kirbyReadPending_ = false;
        kirbyCompletionMonitoring_ = false;
        kirbyClearDetector_.reset(-1, -1);
        ninjaGaidenReadPending_ = false;
        ninjaGaidenCompletionMonitoring_ = false;
        ninjaGaidenUnholdSent_ = false;
        ninjaGaidenClearDetector_.reset(-1);
        megaManReadPending_ = false;
        megaManCompletionMonitoring_ = false;
        megaManActiveTitle_.clear();
        megaMan1ClearDetector_.reset(-1);
        megaMan2ClearDetector_.reset(-1);
        megaMan3ClearDetector_.reset(-1);
        megaMan4ClearDetector_.reset(-1);
        megaMan5ClearDetector_.reset(-1);
        megaMan6ClearDetector_.reset(-1);
        sonicReadPending_ = false;
        sonicActClearReadPending_ = false;
        sonic1GotThroughAct_ = false;
        sonicCompletionMonitoring_ = false;
        sonicActiveTitle_.clear();
        sonicClearDetector_.reset(0, false, false, false);
        warioTopStatePending_ = false;
        warioTopState_ = -1;
        warioReadPending_ = false;
        warioHoldActive_ = false;
        warioCompletionArmed_ = false;
        warioExpectedRound_ = -1;
        warioStartPhase_ = 0;
        warioClearDetector_.reset(-1);
        gameSignalTriggered_ = false;
        completionCarry_.clear();
        expectedExit_ = true;
        if (startupSocket_.state() == QAbstractSocket::ConnectedState)
            startupSocket_.disconnectFromHost();
        startupSocket_.abort();
        if (process_.state() == QProcess::NotRunning) return;
        process_.terminate();
        if (!process_.waitForFinished(650)) {
            process_.kill();
            process_.waitForFinished(650);
        }
    }
    void clearStage() {
        if (saveCheckpointRequestId_ > 0) return;
        const bool snesGame = stage_ < stages_.size() &&
            games_.at(stages_.at(stage_).gameIndex).console == "SNES";
        sceneAdvanceTriggered_ = true;
        sceneAutoAdvanceTimer_.stop();
        playCustomSound(clearSoundPlayer_, levelClearedSoundPath_);
        if (runnerConnected_ && startupSocket_.state() == QAbstractSocket::ConnectedState && process_.state() == QProcess::Running) {
            pendingCheckpointStatePath_ = appDataRoot() + "/run-checkpoint-" +
                QString::number(QRandomGenerator::global()->generate64(), 16) + ".state";
            saveCheckpointRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "save_state"}, {"path", pendingCheckpointStatePath_}});
            const int requestId = saveCheckpointRequestId_;
            QTimer::singleShot(5000, this, [this, requestId] {
                if (saveCheckpointRequestId_ != requestId) return;
                saveCheckpointRequestId_ = 0;
                clearButton_->setEnabled(true);
                loseLifeButton_->setEnabled(true);
                pauseButton_->setEnabled(true);
                quitButton_->setEnabled(true);
                statusLabel_->setText("Checkpoint request timed out · try clearing the level again");
            });
            clearButton_->setEnabled(false);
            loseLifeButton_->setEnabled(false);
            pauseButton_->setEnabled(false);
            quitButton_->setEnabled(false);
            statusLabel_->setText("Saving a resumable level checkpoint…");
            return;
        }
        statusLabel_->setText(snesGame
            ? "SNES clear manually acknowledged · no Roulette checkpoint is available"
            : "Runner unavailable · advancing without a saved state");
        completeClearStage();
    }
    void recordStageSplit(rr::StageOutcome outcome) {
        if (stage_ >= stages_.size()) return;
        const auto& st = stages_.at(stage_);
        const auto& game = games_.at(st.gameIndex);
        const auto [_headline, targetDetail] = targetStageDisplayFor(stage_);
        rr::StageSplitRecord split;
        split.stageNumber = static_cast<int>(splits_.size()) + 1;
        split.gameId = game.id;
        split.gameTitle = game.title;
        split.console = game.console;
        split.targetLabel = ss(targetDetail);
        split.durationMs = std::max<std::int64_t>(0, currentElapsedMs() - stageStartElapsedMs_);
        split.outcome = outcome;
        splits_.push_back(std::move(split));
    }
    void persistRunHistory(rr::RunOutcome outcome) {
        if (historyRecorded_) return;
        historyRecorded_ = true;
        rr::RunHistoryEntry entry;
        entry.timestampUtc = ss(QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        entry.seed = ss(seed_);
        entry.blindMode = blindMode_;
        entry.softcore = mode_ == RunMode::SoftcoreMedals;
        entry.goal = goal_;
        entry.startingLives = startingLives_;
        entry.levelsCleared = levelsCleared_;
        entry.heartsRemaining = std::max(0, lives_);
        entry.bestMedalTier = currentRunMedalTier_;
        entry.totalDurationMs = std::max<std::int64_t>(0, currentElapsedMs());
        entry.outcome = outcome;
        entry.splits = splits_;
        lastRecordedEntry_ = entry;
        if (QSettings().value("history/record", true).toBool()) {
            appendRunHistoryEntry(std::move(entry));
        }
    }
    void showPostRunSummary() {
        if (!postRunCard_ || !postRunSplitsTable_) return;
        if (restartButton_) restartButton_->hide();
        if (audioCard_) audioCard_->hide();
        if (helpLabel_) helpLabel_->hide();
        if (compactMode_) applyCompactLayout(false);
        if (seedLabel_ && blindMode_) seedLabel_->setText("SEED  " + seed_ + " (REVEALED)");
        if (copySeedButton_) copySeedButton_->show();
        if (playAgainBtn_) playAgainBtn_->setVisible(static_cast<bool>(onPlayAgain));
        postRunSummaryLabel_->setText(QString("RUN SPLITS · %1 STAGE%2")
            .arg(lastRecordedEntry_.splits.size())
            .arg(lastRecordedEntry_.splits.size() == 1 ? QStringLiteral("") : QStringLiteral("S")));
        postRunSplitsTable_->setRowCount(static_cast<int>(lastRecordedEntry_.splits.size()));
        for (int row = 0; row < static_cast<int>(lastRecordedEntry_.splits.size()); ++row) {
            const auto& split = lastRecordedEntry_.splits[static_cast<std::size_t>(row)];
            auto makeCell = [](const QString& text, Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter,
                               const QColor& fg = QColor("#e5e3dc")) {
                auto* item = new QTableWidgetItem(text);
                item->setTextAlignment(align);
                item->setForeground(fg);
                return item;
            };
            postRunSplitsTable_->setItem(row, 0, makeCell(QString::number(split.stageNumber), Qt::AlignCenter, QColor("#9eb0c4")));
            postRunSplitsTable_->setItem(row, 1, makeCell(qs(split.gameTitle)));
            postRunSplitsTable_->setItem(row, 2, makeCell(qs(split.targetLabel), Qt::AlignLeft | Qt::AlignVCenter, QColor("#b7c2d0")));
            postRunSplitsTable_->setItem(row, 3, makeCell(qs(rr::formatDurationMs(split.durationMs)), Qt::AlignRight | Qt::AlignVCenter, QColor("#c5f36b")));
            const QColor resultColor = split.outcome == rr::StageOutcome::Cleared ? QColor("#c5f36b")
                                     : split.outcome == rr::StageOutcome::LifeLost ? QColor("#ff8f9b")
                                                                                   : QColor("#e5c15b");
            postRunSplitsTable_->setItem(row, 4, makeCell(qs(rr::stageOutcomeLabel(split.outcome)), Qt::AlignCenter, resultColor));
            postRunSplitsTable_->setRowHeight(row, 26);
        }
        postRunCard_->show();
        syncRunThemeAndRewindUi();
    }
    void completeClearStage() {
        stopGame();
        recordStageSplit(rr::StageOutcome::Cleared);
        ++stage_;
        ++levelsCleared_;
        if (levelsCleared_ >= goal_) {
            clearRunCheckpoint();
            persistRunHistory(rr::RunOutcome::Won);
            runDisplayTimer_.stop();
            clearSoundPlayer_.stop();
            lostLifeSoundPlayer_.stop();
            playCustomSound(runWonSoundPlayer_, runWonSoundPath_);
            reopenButton_->hide();
            levelLabel_->setText(QStringLiteral("LEVEL %1 / %2").arg(goal_, 2, 10, QChar('0')).arg(goal_, 2, 10, QChar('0')));
            titleLabel_->setText("RUN COMPLETE ✳");
            if (targetStageLabel_) targetStageLabel_->hide();
            if (nextStageLabel_) nextStageLabel_->hide();
            subtitleLabel_->setText(QString("All %1 levels cleared · Seed %2").arg(goal_).arg(seed_));
            statusLabel_->setText("A perfect run.");
            progress_->setValue(goal_);
            clearButton_->setEnabled(false);
            loseLifeButton_->setEnabled(false);
            pauseButton_->setEnabled(false);
            quitButton_->setEnabled(true);
            quitButton_->setText("DONE");
            connect(quitButton_, &QPushButton::clicked, this, &QDialog::accept, Qt::UniqueConnection);
            showPostRunSummary();
            return;
        }
        if (stage_ >= stages_.size()) {
            finishRunFailure("SEED EXHAUSTED", QString("Cleared %1 of %2 levels, but all seeded attempts were used.")
                .arg(levelsCleared_).arg(goal_), rr::RunOutcome::SeedExhausted);
            return;
        }
        clearButton_->setEnabled(true);
        loseLifeButton_->setEnabled(true);
        pauseButton_->setEnabled(true);
        quitButton_->setEnabled(true);
        updateDisplay();
        launchCurrent();
    }
    void finishRunFailure(const QString& heading, const QString& detail,
                          rr::RunOutcome outcome = rr::RunOutcome::OutOfHearts) {
        stopGame();
        clearRunCheckpoint();
        persistRunHistory(outcome);
        runDisplayTimer_.stop();
        reopenButton_->hide();
        levelLabel_->setText(QStringLiteral("RUN OVER"));
        titleLabel_->setText(heading);
        if (targetStageLabel_) targetStageLabel_->hide();
        if (nextStageLabel_) nextStageLabel_->hide();
        subtitleLabel_->setText(detail);
        statusLabel_->setText("Run over · restart from the launcher.");
        clearButton_->setEnabled(false);
        loseLifeButton_->setEnabled(false);
        pauseButton_->setEnabled(false);
        quitButton_->setEnabled(true);
        quitButton_->setText("DONE");
        connect(quitButton_, &QPushButton::clicked, this, &QDialog::accept, Qt::UniqueConnection);
        updateDisplayAfterGameOver();
        showPostRunSummary();
    }
    void loseLifeAndAdvance() {
        if (saveCheckpointRequestId_ > 0 || mode_ == RunMode::SoftcoreMedals) return;
        sceneAdvanceTriggered_ = true;
        sceneAutoAdvanceTimer_.stop();
        playCustomSound(lostLifeSoundPlayer_, lifeLostSoundPath_);
        stopGame();
        recordStageSplit(rr::StageOutcome::LifeLost);
        --lives_;
        ++stage_;
        heartsWidget_->setHearts(lives_, startingLives_);
        if (lives_ <= 0) {
            finishRunFailure("OUT OF HEARTS", QString("Cleared %1 of %2 levels before running out of hearts.")
                .arg(levelsCleared_).arg(goal_), rr::RunOutcome::OutOfHearts);
            return;
        }
        if (stage_ >= stages_.size()) {
            finishRunFailure("SEED EXHAUSTED", QString("Cleared %1 of %2 levels; no seeded games remain.")
                .arg(levelsCleared_).arg(goal_), rr::RunOutcome::SeedExhausted);
            return;
        }
        clearButton_->setEnabled(true);
        loseLifeButton_->setEnabled(true);
        pauseButton_->setEnabled(true);
        quitButton_->setEnabled(true);
        updateDisplay();
        statusLabel_->setText(QString("Life lost · advancing to next seeded game (%1 lives remain).")
            .arg(lives_));
        launchCurrent();
    }
    void loseTetrisLifeAndAdvance() {
        playCustomSound(lostLifeSoundPlayer_, lifeLostSoundPath_);
        stopGame();
        recordStageSplit(rr::StageOutcome::LifeLost);
        --lives_;
        ++stage_;
        heartsWidget_->setHearts(lives_, startingLives_);
        if (lives_ <= 0) {
            finishRunFailure("OUT OF HEARTS", QString("Cleared %1 of %2 levels before the Tetris time limit ended the run.")
                .arg(levelsCleared_).arg(goal_), rr::RunOutcome::OutOfHearts);
            return;
        }
        if (stage_ >= stages_.size()) {
            finishRunFailure("SEED EXHAUSTED", QString("Cleared %1 of %2 levels; no seeded games remain.")
                .arg(levelsCleared_).arg(goal_), rr::RunOutcome::SeedExhausted);
            return;
        }
        updateDisplay();
        statusLabel_->setText(QString("Tetris time expired · life lost · next seeded game (%1 lives remain).")
            .arg(lives_));
        launchCurrent();
    }
    void updateDisplayAfterGameOver() {
        heartsWidget_->setHearts(lives_, startingLives_);
        progress_->setRange(0, goal_);
        progress_->setValue(std::clamp(levelsCleared_, 0, goal_));
    }

    std::vector<rr::Game> games_;
    std::vector<rr::Stage> stages_;
    std::size_t stage_ = 0;
    int levelsCleared_ = 0;
    int goal_ = 30;
    int startingLives_ = 3;
    int lives_ = 3;
    QString seed_;
    bool blindMode_ = false;
    bool practiceMode_ = false;
    bool compactMode_ = false;
    bool audioDrawerOpen_ = false;
    rr::RunSettings runSettings_;
    RunMode mode_ = RunMode::ClassicHearts;
    int survivalTargetSeconds_ = 300;
    int tetrisTimeLimitSeconds_ = 180;
    int tetrisGoalLines_ = 10;
    int currentRunMedalTier_ = 0;
    bool softcoreRunFinished_ = false;
    QString levelClearedSoundPath_;
    QString lifeLostSoundPath_;
    QString runWonSoundPath_;
    QAudioOutput clearSoundOutput_;
    QAudioOutput lostLifeSoundOutput_;
    QAudioOutput runWonSoundOutput_;
    QMediaPlayer clearSoundPlayer_;
    QMediaPlayer lostLifeSoundPlayer_;
    QMediaPlayer runWonSoundPlayer_;
    QString resumeStatePath_;
    QString pendingCheckpointStatePath_;
    qint64 elapsedMs_ = 0;
    QElapsedTimer runClock_;
    bool runClockActive_ = false;
    bool paused_ = false;
    bool hostPaused_ = false;
    bool runnerConnected_ = false;
    bool expectedExit_ = false;
    bool debugConnectionEnabled_ = false;
    bool pendingPauseDesired_ = false;
    int pendingPauseRequestId_ = 0;
    int resumeLoadRequestId_ = 0;
    int saveCheckpointRequestId_ = 0;
    /* When temporary invincibility lapses. Written by grantInvincibilityFromTwitch
     * and checked by the queue drain, so a queued grant cannot live forever. */
    QDateTime invincibilityUntil_;
    int tetrisReadRequestId_ = 0;
    int tetrisLines_ = 0;
    int tetrisSecondsRemaining_ = 180;
    bool tetrisChallengeMonitoring_ = false;
    bool tetrisTimerStarted_ = false;
    bool tetrisGameOverPending_ = false;
    bool tetrisGoalReached_ = false;
    bool tetrisReadPending_ = false;
    int startupPort_ = 0;
    int startupConnectAttempts_ = 0;
    int nextDebugRequestId_ = 1;
    int yoshiReadRequestId_ = 0;
    bool yoshiReadPending_ = false;
    bool yoshiHoldsActive_ = false;
    bool yoshiCompletionMonitoring_ = false;
    rr::YoshiCookieClearDetector yoshiClearDetector_;
    bool yoshiStartupReady_ = false;
    int yoshiTitleStableReads_ = 0;
    int yoshiStartPhase_ = 0;
    bool yoshiVisualHoldActive_ = false;
    int pacmanReadRequestId_ = 0;
    bool pacmanReadPending_ = false;
    bool pacmanCompletionMonitoring_ = false;
    rr::PacManClearDetector pacmanClearDetector_;
    int smbReadRequestId_ = 0;
    bool smbReadPending_ = false;
    bool smbCompletionMonitoring_ = false;
    rr::SuperMarioBrosClearDetector smbClearDetector_;
    rr::DrMarioClearDetector drMarioClearDetector_;
    bool zelda2ZeroReadPending_ = false;
    bool zelda2StateReadPending_ = false;
    bool zelda2CompletionMonitoring_ = false;
    int zelda2ZeroReadRequestId_ = 0;
    int zelda2StateReadRequestId_ = 0;
    int zelda2Enemy0State_ = 0;
    int zelda2Enemy0Hp_ = 0;
    int zelda2Enemy5State_ = 0;
    rr::Zelda2ClearDetector zelda2ClearDetector_;
    bool rewindUnlocked_ = false;
    bool savestatesUnlocked_ = false;
    bool invincibilityEnabled_ = false;
    QSet<QString> invincibilityTitles_;
    std::vector<rr::InvincibilityHoldCheat> activeInvincibilityHolds_;
    bool kirbyReadPending_ = false;
    bool kirbyCompletionMonitoring_ = false;
    int kirbyReadRequestId_ = 0;
    rr::KirbyAdventureClearDetector kirbyClearDetector_;
    bool ninjaGaidenReadPending_ = false;
    bool ninjaGaidenCompletionMonitoring_ = false;
    bool ninjaGaidenUnholdSent_ = false;
    int ninjaGaidenReadRequestId_ = 0;
    rr::NinjaGaidenClearDetector ninjaGaidenClearDetector_;
    bool megaManReadPending_ = false;
    bool megaManCompletionMonitoring_ = false;
    int megaManReadRequestId_ = 0;
    QString megaManActiveTitle_;
    rr::MegaMan1ClearDetector megaMan1ClearDetector_;
    rr::MegaMan2ClearDetector megaMan2ClearDetector_;
    rr::MegaMan3ClearDetector megaMan3ClearDetector_;
    rr::MegaMan4ClearDetector megaMan4ClearDetector_;
    rr::MegaMan5ClearDetector megaMan5ClearDetector_;
    rr::MegaMan6ClearDetector megaMan6ClearDetector_;
    bool sonicReadPending_ = false;
    bool sonicActClearReadPending_ = false;
    bool sonicCompletionMonitoring_ = false;
    int sonicReadRequestId_ = 0;
    int sonicActClearRequestId_ = 0;
    bool sonic1GotThroughAct_ = false;
    QString sonicActiveTitle_;
    rr::SonicClearDetector sonicClearDetector_;
    bool drMarioCompletionMonitoring_ = false;
    bool drMarioModePending_ = false;
    bool drMarioCountPending_ = false;
    int drMarioModeRequestId_ = 0;
    int drMarioCountRequestId_ = 0;
    int drMarioMode_ = -1;
    bool drMarioCountdownRunning_ = false;
    bool drMarioCountdownElapsed_ = false;
    bool drMarioClearConfirmed_ = false;
    bool drMarioSawViruses_ = false;
    int warioTopStateRequestId_ = 0;
    bool warioTopStatePending_ = false;
    int warioTopState_ = -1;
    int warioReadRequestId_ = 0;
    bool warioReadPending_ = false;
    bool warioHoldActive_ = false;
    bool warioCompletionArmed_ = false;
    int warioExpectedRound_ = -1;
    int warioStartPhase_ = 0;
    rr::WarioRoundClearDetector warioClearDetector_;
    // Which reason last stopped the $6291 poll, so the log gets one line per change.
    QString warioPollStoppedReason_;
    int researchRamReadRequestId_ = 0;
    bool researchRamReadPending_ = false;
    bool researchRamMonitoring_ = false;
    bool researchRamIsContra_ = false;
    bool researchRamIsCastlevania_ = false;
    rr::ContraClearDetector contraClearDetector_;
    rr::CastlevaniaClearDetector castlevaniaClearDetector_;
    bool gameSignalTriggered_ = false;
    bool experimentalAutoAdvance_ = false;
    bool sceneScreenshotPending_ = false;
    bool sceneAdvanceTriggered_ = false;
    bool sceneFirstTransitionIgnored_ = false;
    int sceneScreenshotRequestId_ = 0;
    int sceneCandidateStableSamples_ = 0;
    QString sceneCapturePath_;
    QImage sceneLastFrame_;
    QImage sceneCandidateFrame_;
    QByteArray debugResponseBuffer_;
    QTcpSocket startupSocket_;
    QTimer levelPollTimer_;
    QTimer sceneAutoAdvanceTimer_;
    QTimer warioStartDelayTimer_;
    QTimer yoshiStartupDelayTimer_;
    QTimer yoshiVisualReleaseTimer_;
    QTimer startupConnectTimer_;
    QTimer tetrisCountdownTimer_;
    QTimer tetrisGameOverTimer_;
    QTimer runDisplayTimer_;
    QTimer twitchAlertTimer_;
    bool positionTrackingReady_ = false;
#ifdef Q_OS_WIN
    QTimer gameWindowTrackTimer_;
    HWND gameWindowHwnd_ = nullptr;
    QString gameWindowConsole_;
    bool gameWindowPositioned_ = false;
    bool gameWindowRaised_ = false;
    std::optional<QPoint> gameWindowLastPos_;
    std::optional<bool> gameWindowLastMaximized_;
#endif
    QProcess process_;
    NativeRunTriage triage_;
    QByteArray triageCarry_;
    QByteArray completionCarry_;
    QLabel* titleLabel_ = nullptr;
    QLabel* targetStageLabel_ = nullptr;
    QLabel* subtitleLabel_ = nullptr;
    QLabel* nextStageLabel_ = nullptr;
    std::unordered_map<std::size_t, int> resolvedSnesTargets_;
    QSet<int> usedSmwLevels_;
    QSet<int> usedDkcLevels_;
    QSet<int> usedYiLevels_;
    QLabel* seedLabel_ = nullptr;
    QPushButton* copySeedButton_ = nullptr;
    QPushButton* muteCuesButton_ = nullptr;
    QPushButton* audioToggleButton_ = nullptr;
    QPushButton* compactToggleButton_ = nullptr;
    QFrame* audioCard_ = nullptr;
    QPushButton* masterMuteBtn_ = nullptr;
    QSlider* masterVolSlider_ = nullptr;
    QLabel* masterVolValue_ = nullptr;
    QPushButton* autoLevelBtn_ = nullptr;
    QSlider* gameVolSlider_ = nullptr;
    QLabel* gameVolValue_ = nullptr;
    QPushButton* gameVolResetBtn_ = nullptr;
    bool cuesMuted_ = false;
    bool skipQuitConfirmation_ = false;
    HeartsWidget* heartsWidget_ = nullptr;
    QLabel* medalLabel_ = nullptr;
    QLabel* twitchAlertLabel_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QLabel* timerCaption_ = nullptr;
    QLabel* stageClockLabel_ = nullptr;
    QLabel* levelLabel_ = nullptr;
    QPushButton* reopenButton_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QLabel* helpLabel_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* clearButton_ = nullptr;
    QPushButton* loseLifeButton_ = nullptr;
    QPushButton* restartButton_ = nullptr;
    QPushButton* rewindButton_ = nullptr;
    QPushButton* pauseButton_ = nullptr;
    QPushButton* quitButton_ = nullptr;
    qint64 rewindTriggerSeq_ = 0;
    QHash<int, std::function<void(const QJsonObject&)>> cheatRequestCallbacks_;
    QFrame* postRunCard_ = nullptr;
    QLabel* postRunSummaryLabel_ = nullptr;
    QPushButton* copyRunSummaryBtn_ = nullptr;
    QPushButton* playAgainBtn_ = nullptr;
    QTableWidget* postRunSplitsTable_ = nullptr;
    qint64 stageStartElapsedMs_ = 0;
    std::vector<rr::StageSplitRecord> splits_;
    bool historyRecorded_ = false;
    rr::RunHistoryEntry lastRecordedEntry_;

    // Folder where the last closed game's RAM dump (last-game-ram.txt) is written.
    static QString memoryDumpDirectory() {
        const QString path = appDataRoot() + QStringLiteral("/memory-dumps");
        QDir().mkpath(path);
        return path;
    }

    void dumpNesRamBeforeStop() {
        auto readRange = [this](int addr, int len) -> QByteArray {
            const int id = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", addr}, {"len", len}});
            QElapsedTimer waitTimer;
            waitTimer.start();
            while (waitTimer.elapsed() < 160 && startupSocket_.state() == QAbstractSocket::ConnectedState) {
                startupSocket_.waitForReadyRead(40);
                debugResponseBuffer_.append(startupSocket_.readAll());
                while (true) {
                    const int nl = debugResponseBuffer_.indexOf('\n');
                    if (nl < 0) break;
                    const QByteArray line = debugResponseBuffer_.left(nl).trimmed();
                    debugResponseBuffer_.remove(0, nl + 1);
                    if (line.isEmpty()) continue;
                    const auto doc = QJsonDocument::fromJson(line);
                    if (!doc.isObject()) continue;
                    const auto obj = doc.object();
                    if (obj.value("id").toInt() == id && obj.value("ok").toBool()) {
                        return QByteArray::fromHex(obj.value("hex").toString().toLatin1());
                    }
                }
            }
            return {};
        };
        const QByteArray internalRam = readRange(0x0000, 0x0800);
        const QByteArray sramLo = readRange(0x6000, 0x1000);
        const QByteArray sramHi = readRange(0x7000, 0x1000);
        if (internalRam.size() != 0x0800 && sramLo.size() != 0x1000 && sramHi.size() != 0x1000) return;

        const QString dumpPath = memoryDumpDirectory() + QStringLiteral("/last-game-ram.txt");
        QSaveFile out(dumpPath);
        if (!out.open(QIODevice::WriteOnly)) return;
        QByteArray text;
        text.append("console: NES\n");
        if (stage_ < stages_.size()) {
            const auto& stage = stages_.at(stage_);
            const auto& game = games_.at(stage.gameIndex);
            text.append(QStringLiteral("game: %1\nlevel: %2\n")
                .arg(qs(game.title)).arg(stage.gameLevel).toUtf8());
        }
        auto appendBlock = [&text](const char* heading, int baseAddr, const QByteArray& bytes) {
            if (bytes.isEmpty()) return;
            text.append('\n');
            text.append(heading);
            text.append('\n');
            for (int off = 0; off < bytes.size(); off += 32) {
                text.append(QStringLiteral("$%1:").arg(baseAddr + off, 4, 16, QChar('0')).toUpper().toLatin1());
                const int count = std::min(32, static_cast<int>(bytes.size()) - off);
                for (int i = 0; i < count; ++i) {
                    const unsigned char b = static_cast<unsigned char>(bytes.at(off + i));
                    text.append(QStringLiteral(" %1").arg(b, 2, 16, QChar('0')).toUpper().toLatin1());
                }
                text.append('\n');
            }
        };
        appendBlock("-- internal RAM $0000-$07FF", 0x0000, internalRam);
        QByteArray sram = sramLo;
        sram.append(sramHi);
        appendBlock("-- cart/WRAM $6000-$7FFF", 0x6000, sram);
        out.write(text);
        out.commit();
    }
};

class SoundboardDialog final : public QDialog {
public:
    explicit SoundboardDialog(QWidget* parent = nullptr) : QDialog(parent) {
        setWindowTitle("Retro Roulette · Custom Soundboard");
        setMinimumWidth(610);
        setStyleSheet("QDialog{background:#141e2d;color:#f4f1e9;} QLabel{color:#f4f1e9;}");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(20, 18, 20, 18);
        layout->setSpacing(12);
        auto* intro = new QLabel("Import separate sounds for clearing a level, losing a life, and winning the full run. Nothing is bundled by default.");
        intro->setWordWrap(true);
        intro->setStyleSheet("color:#a2a6ae;font-size:11px;");
        layout->addWidget(intro);
        addCueRow(layout, "LEVEL COMPLETED", QStringLiteral("soundboard/level-cleared"), clearPathLabel_);
        addCueRow(layout, "LIFE LOST", QStringLiteral("soundboard/life-lost"), lostPathLabel_);
        addCueRow(layout, "RUN WON", QStringLiteral("soundboard/run-won"), runWonPathLabel_);
        auto* formatHint = new QLabel("Choose audio files such as WAV, MP3, OGG, FLAC, M4A, AAC, AIFF, or WMA. Actual playback support depends on the platform's Qt Multimedia codecs.");
        formatHint->setWordWrap(true);
        formatHint->setStyleSheet("color:#898e97;font-size:9px;");
        layout->addWidget(formatHint);
        statusLabel_ = new QLabel;
        statusLabel_->setStyleSheet("color:#c5f36b;font-size:10px;");
        layout->addWidget(statusLabel_);
        auto* close = new QPushButton("DONE");
        close->setObjectName("secondary");
        layout->addWidget(close, 0, Qt::AlignRight);
        connect(close, &QPushButton::clicked, this, &QDialog::accept);
        previewPlayer_.setAudioOutput(&previewOutput_);
        previewOutput_.setVolume(perceptualLinearVolume(configuredCueVolumePercent(), configuredMasterMuted()));
        connect(&previewPlayer_, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString& text) { statusLabel_->setText("Preview failed: " + text); });
        refreshLabels();
    }
private:
    static QString audioFilter() {
        return QStringLiteral("Audio files (*.wav *.mp3 *.ogg *.flac *.m4a *.aac *.aiff *.wma);;All files (*)");
    }
    void addCueRow(QVBoxLayout* parent, const QString& title, const QString& settingKey, QLabel*& pathLabel) {
        auto* card = new QFrame;
        card->setStyleSheet("QFrame{background:#1d2b3d;border:0;border-radius:0;}");
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(11, 9, 11, 9);
        auto* text = new QVBoxLayout;
        auto* heading = new QLabel(title);
        heading->setStyleSheet("color:#c5f36b;font:9px sans-serif;font-weight:700;letter-spacing:1px;");
        pathLabel = new QLabel;
        pathLabel->setStyleSheet("color:#c9cbd0;font-size:10px;");
        pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        text->addWidget(heading);
        text->addWidget(pathLabel);
        row->addLayout(text, 1);
        auto* choose = new QPushButton("ADD / CHANGE");
        auto* preview = new QPushButton("PREVIEW");
        auto* clear = new QPushButton("CLEAR");
        choose->setObjectName("secondary");
        preview->setObjectName("secondary");
        clear->setObjectName("secondary");
        row->addWidget(choose);
        row->addWidget(preview);
        row->addWidget(clear);
        connect(choose, &QPushButton::clicked, this, [this, settingKey] { chooseCue(settingKey); });
        connect(preview, &QPushButton::clicked, this, [this, settingKey] { previewCue(settingKey); });
        connect(clear, &QPushButton::clicked, this, [this, settingKey] { clearCue(settingKey); });
        parent->addWidget(card);
    }
    void refreshLabels() {
        QSettings settings;
        const auto pathFor = [&settings](const QString& key) {
            const QString path = settings.value(key).toString();
            if (path.isEmpty()) return QStringLiteral("No sound selected");
            return QFileInfo::exists(path) ? QFileInfo(path).fileName() : QStringLiteral("Missing file — choose another");
        };
        clearPathLabel_->setText(pathFor(QStringLiteral("soundboard/level-cleared")));
        lostPathLabel_->setText(pathFor(QStringLiteral("soundboard/life-lost")));
        runWonPathLabel_->setText(pathFor(QStringLiteral("soundboard/run-won")));
    }
    void chooseCue(const QString& settingKey) {
        const QString path = QFileDialog::getOpenFileName(this, "Choose a custom sound", QDir::homePath(), audioFilter());
        if (path.isEmpty()) return;
        const QString directory = appDataRoot() + "/custom-sounds";
        if (!QDir().mkpath(directory)) {
            statusLabel_->setText("Could not create the custom sound folder.");
            return;
        }
        const QString suffix = QFileInfo(path).suffix().toLower();
        const QString destination = directory + "/sound-" +
            QString::number(QRandomGenerator::global()->generate64(), 16) + (suffix.isEmpty() ? QString() : "." + suffix);
        if (!QFile::copy(path, destination)) {
            statusLabel_->setText("Could not copy that audio file into the launcher soundboard.");
            return;
        }
        QSettings settings;
        settings.setValue(settingKey, QFileInfo(destination).absoluteFilePath());
        settings.sync();
        statusLabel_->setText("Custom sound assigned to this cue.");
        refreshLabels();
    }
    void previewCue(const QString& settingKey) {
        QSettings settings;
        const QString path = settings.value(settingKey).toString();
        if (path.isEmpty() || !QFileInfo::exists(path)) {
            statusLabel_->setText("Choose a sound before previewing this cue.");
            return;
        }
        previewPlayer_.stop();
        previewPlayer_.setSource(QUrl::fromLocalFile(path));
        previewPlayer_.play();
        statusLabel_->setText("Previewing " + QFileInfo(path).fileName());
    }
    void clearCue(const QString& settingKey) {
        if (previewPlayer_.source().toLocalFile() == QSettings().value(settingKey).toString()) previewPlayer_.stop();
        QSettings settings;
        settings.remove(settingKey);
        settings.sync();
        statusLabel_->setText("Cue cleared; the imported file remains in app data, and this event will be silent.");
        refreshLabels();
    }
    QAudioOutput previewOutput_;
    QMediaPlayer previewPlayer_;
    QLabel* clearPathLabel_ = nullptr;
    QLabel* lostPathLabel_ = nullptr;
    QLabel* runWonPathLabel_ = nullptr;
    QLabel* statusLabel_ = nullptr;
};

class UseSelectionHeader final : public QHeaderView {
public:
    explicit UseSelectionHeader(QWidget* parent = nullptr) : QHeaderView(Qt::Horizontal, parent) {
        setSectionsClickable(true);
        setHighlightSections(false);
        setAccessibleName(QStringLiteral("Select all visible installed games"));
        setToolTip(QStringLiteral("Select or deselect all visible installed games."));
    }
    void setSelectionState(Qt::CheckState state) {
        if (selectionState_ == state) return;
        selectionState_ = state;
        viewport()->update();
    }
    Qt::CheckState selectionState() const { return selectionState_; }

    std::function<void()> toggleVisibleSelection;

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override {
        QHeaderView::paintSection(painter, rect, logicalIndex);
        if (logicalIndex != 0 || !rect.isValid()) return;
        QStyleOptionButton option;
        option.rect = QRect(rect.center().x() - 9, rect.center().y() - 9, 18, 18);
        option.state = QStyle::State_Enabled;
        if (selectionState_ == Qt::Checked) option.state |= QStyle::State_On;
        else if (selectionState_ == Qt::PartiallyChecked) option.state |= QStyle::State_NoChange;
        else option.state |= QStyle::State_Off;
        style()->drawControl(QStyle::CE_CheckBox, &option, painter, this);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && logicalIndexAt(event->pos()) == 0) {
            if (toggleVisibleSelection) toggleVisibleSelection();
            event->accept();
            return;
        }
        QHeaderView::mouseReleaseEvent(event);
    }

private:
    Qt::CheckState selectionState_ = Qt::Checked;
};

/* The library table's columns. The name, publisher and release year are three
 * columns rather than one stacked cell: sorting by publisher or by year is a
 * column click away, and a row reads as a catalogue line instead of a card. */
enum GameColumn {
    GameColumnUse = 0,
    GameColumnName,
    GameColumnStatus,
    GameColumnWeight,
    GameColumnBuild,
    GameColumnMedal,
    GameColumnRemove,
    GameColumnCount
};

class CompileManagerWindow final : public QDialog {
public:
    struct BuildEntry {
        int tabId = 0;
        std::string gameId;
        QString gameTitle;
        bool decompileOnly = false;
        bool running = false;
        bool finished = false;
        bool succeeded = false;
        QWidget* page = nullptr;
        QLabel* headingLabel = nullptr;
        QLabel* stateBadge = nullptr;
        QPlainTextEdit* outputView = nullptr;
        QPushButton* actionButton = nullptr;
        QPointer<QProcess> process;
    };

    explicit CompileManagerWindow(QWidget* parent = nullptr) : QDialog(parent) {
        setWindowTitle("Retro Roulette · Native Compiles");
        resize(860, 560);
        setMinimumSize(680, 420);
        setStyleSheet(
            "QDialog{background:#141e2d;color:#f4f1e9;}"
            "QLabel{color:#f4f1e9;}");

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(14, 12, 14, 12);
        root->setSpacing(10);

        auto* headerBar = new QFrame;
        headerBar->setStyleSheet("QFrame{background:#1b2838;border:1px solid #2b3f56;border-radius:0;}");
        auto* headerLayout = new QHBoxLayout(headerBar);
        headerLayout->setContentsMargins(12, 8, 12, 8);
        headerLayout->setSpacing(10);

        auto* titleCol = new QVBoxLayout;
        titleCol->setSpacing(2);
        auto* titleLbl = new QLabel("NATIVE COMPILE QUEUE");
        titleLbl->setStyleSheet("font-size:13px;font-weight:800;letter-spacing:.9px;color:#f4f1e9;border:0;");
        summaryLabel_ = new QLabel("Idle · no active builds");
        summaryLabel_->setStyleSheet("color:#9eb0c4;font-size:11px;border:0;");
        titleCol->addWidget(titleLbl);
        titleCol->addWidget(summaryLabel_);
        headerLayout->addLayout(titleCol, 1);

        auto* concurrencyLbl = new QLabel("SIMULTANEOUS:");
        concurrencyLbl->setStyleSheet("color:#aeb9c8;font:10px sans-serif;font-weight:700;letter-spacing:.4px;border:0;");
        maxSimultaneousSpin_ = new WheelSafeSpinBox;
        maxSimultaneousSpin_->setRange(1, kMaxSimultaneousBuilds);
        maxSimultaneousSpin_->setValue(1);
        maxSimultaneousSpin_->setToolTip("Maximum native builds allowed to compile at the same time (1 to 8). Higher values use more CPU and memory.");
        styleCompactNumber(maxSimultaneousSpin_, 62, 11);
        connect(maxSimultaneousSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
            if (suppressConcurrencySignal_) return;
            if (onConcurrencyChanged) onConcurrencyChanged(value);
            updateSummary();
        });

        clearFinishedButton_ = new QPushButton("CLEAR FINISHED");
        clearFinishedButton_->setObjectName("secondary");
        clearFinishedButton_->setMinimumHeight(32);
        clearFinishedButton_->setEnabled(false);
        connect(clearFinishedButton_, &QPushButton::clicked, this, [this] { clearFinishedTabs(); });

        auto* hideBtn = new QPushButton("HIDE");
        hideBtn->setObjectName("secondary");
        hideBtn->setMinimumHeight(32);
        hideBtn->setToolTip("Hide this window while builds continue running in the background.");
        connect(hideBtn, &QPushButton::clicked, this, [this] { hide(); });

        headerLayout->addWidget(concurrencyLbl);
        headerLayout->addWidget(maxSimultaneousSpin_);
        headerLayout->addWidget(clearFinishedButton_);
        headerLayout->addWidget(hideBtn);
        root->addWidget(headerBar);

        tabs_ = new QTabWidget;
        tabs_->setTabsClosable(true);
        tabs_->setMovable(false);
        tabs_->setDocumentMode(true);
        tabs_->tabBar()->setExpanding(false);
        connect(tabs_, &QTabWidget::tabCloseRequested, this, [this](int index) {
            requestCloseTabAt(index);
        });
        root->addWidget(tabs_, 1);

        emptyLabel_ = new QLabel("No build tabs open yet. Click BUILD, UPDATE, UPDATE OUTDATED, or BUILD ALL in the main library to start compiling.");
        emptyLabel_->setWordWrap(true);
        emptyLabel_->setAlignment(Qt::AlignCenter);
        emptyLabel_->setStyleSheet("color:#8f9fb2;font-size:12px;padding:24px;background:#182436;border:1px solid #283a50;");
        root->addWidget(emptyLabel_, 1);

        updateSummary();
    }

    std::function<void(int)> onConcurrencyChanged;
    std::function<void()> onStateChanged;

    void setMaxSimultaneous(int count) {
        const int clamped = std::clamp(count, 1, kMaxSimultaneousBuilds);
        if (maxSimultaneousSpin_ && maxSimultaneousSpin_->value() != clamped) {
            suppressConcurrencySignal_ = true;
            maxSimultaneousSpin_->setValue(clamped);
            suppressConcurrencySignal_ = false;
        }
        updateSummary();
    }

    int maxSimultaneous() const {
        return maxSimultaneousSpin_ ? maxSimultaneousSpin_->value() : 1;
    }

    void setQueuedCount(int queued) {
        const int clamped = std::max(0, queued);
        if (queuedCount_ == clamped) return;
        queuedCount_ = clamped;
        updateSummary(false);
    }

    int activeCount() const {
        int active = 0;
        for (const auto& entry : entries_) {
            if (entry.running) ++active;
        }
        return active;
    }

    bool isGameBuilding(const std::string& gameId) const {
        for (const auto& entry : entries_) {
            if (entry.gameId == gameId && entry.running) return true;
        }
        return false;
    }

    bool focusRunningOrFinishedGame(const std::string& gameId) {
        for (const auto& entry : entries_) {
            if (entry.gameId == gameId && entry.running && entry.page) {
                const int idx = tabs_->indexOf(entry.page);
                if (idx >= 0) {
                    tabs_->setCurrentIndex(idx);
                    showAndRaise();
                    return true;
                }
            }
        }
        return false;
    }

    void showAndRaise() {
        show();
        raise();
        activateWindow();
    }

    int createTab(const std::string& gameId, const QString& gameTitle, bool decompileOnly,
                  const QString& explanationText, bool showWindow) {
        BuildEntry entry;
        entry.tabId = nextTabId_++;
        entry.gameId = gameId;
        entry.gameTitle = gameTitle;
        entry.decompileOnly = decompileOnly;
        entry.running = true;

        entry.page = new QWidget;
        auto* layout = new QVBoxLayout(entry.page);
        layout->setContentsMargins(12, 10, 12, 10);
        layout->setSpacing(8);

        auto* topRow = new QHBoxLayout;
        topRow->setSpacing(8);
        entry.headingLabel = new QLabel((decompileOnly ? QStringLiteral("Generating C · ") : QStringLiteral("Compiling · ")) + gameTitle);
        entry.headingLabel->setStyleSheet("font-weight:700;font-size:13px;color:#f4f1e9;");
        entry.stateBadge = new QLabel("RUNNING");
        entry.stateBadge->setStyleSheet("background:#263950;color:#c5f36b;border:1px solid #3c5674;padding:3px 9px;font:10px sans-serif;font-weight:800;letter-spacing:.6px;");
        entry.actionButton = new QPushButton("CANCEL BUILD");
        entry.actionButton->setObjectName("secondary");
        entry.actionButton->setMinimumHeight(28);
        topRow->addWidget(entry.headingLabel, 1);
        topRow->addWidget(entry.stateBadge);
        topRow->addWidget(entry.actionButton);
        layout->addLayout(topRow);

        auto* explanation = new QLabel(explanationText);
        explanation->setWordWrap(true);
        explanation->setStyleSheet("color:#9eb0c4;font-size:10px;");
        layout->addWidget(explanation);

        entry.outputView = new QPlainTextEdit;
        entry.outputView->setReadOnly(true);
        entry.outputView->setStyleSheet("background:#111b29;color:#b5dc83;font:10px monospace;border:1px solid #31465d;");
        layout->addWidget(entry.outputView, 1);

        const int tabId = entry.tabId;
        connect(entry.actionButton, &QPushButton::clicked, this, [this, tabId] {
            if (auto* found = findEntry(tabId)) {
                const int idx = tabs_->indexOf(found->page);
                if (idx >= 0) requestCloseTabAt(idx);
            }
        });

        const int index = tabs_->addTab(entry.page, QStringLiteral("● ") + shortTabTitle(gameTitle));
        tabs_->setTabToolTip(index, gameTitle);
        tabs_->setCurrentIndex(index);
        entries_.push_back(std::move(entry));
        updateSummary();
        if (showWindow) showAndRaise();
        return tabId;
    }

    void attachProcess(int tabId, QProcess* process) {
        if (auto* entry = findEntry(tabId)) {
            entry->process = process;
            if (process && entry->page) process->setParent(entry->page);
        }
    }

    void appendOutput(int tabId, const QString& text) {
        if (text.isEmpty()) return;
        if (auto* entry = findEntry(tabId)) {
            if (entry->outputView) entry->outputView->appendPlainText(text);
        }
    }

    QString outputText(int tabId) const {
        for (const auto& entry : entries_) {
            if (entry.tabId == tabId && entry.outputView) return entry.outputView->toPlainText();
        }
        return QString();
    }

    void finishTab(int tabId, bool success, const QString& summaryLine) {
        auto* entry = findEntry(tabId);
        if (!entry) return;
        entry->running = false;
        entry->finished = true;
        entry->succeeded = success;
        if (entry->outputView && !summaryLine.isEmpty()) {
            entry->outputView->appendPlainText(QStringLiteral("\n") + summaryLine);
        }
        if (entry->stateBadge) {
            entry->stateBadge->setText(success ? QStringLiteral("READY") : QStringLiteral("FAILED"));
            entry->stateBadge->setStyleSheet(success
                ? QStringLiteral("background:#1e372c;color:#c5f36b;border:1px solid #37654a;padding:3px 9px;font:10px sans-serif;font-weight:800;letter-spacing:.6px;")
                : QStringLiteral("background:#3c2026;color:#ff8f9b;border:1px solid #6b333d;padding:3px 9px;font:10px sans-serif;font-weight:800;letter-spacing:.6px;"));
        }
        if (entry->actionButton) {
            entry->actionButton->setText(QStringLiteral("CLOSE TAB"));
        }
        const int idx = entry->page ? tabs_->indexOf(entry->page) : -1;
        if (idx >= 0) {
            tabs_->setTabText(idx, (success ? QStringLiteral("✓ ") : QStringLiteral("✗ ")) + shortTabTitle(entry->gameTitle));
        }
        updateSummary();
    }

    void stopAllBuilds() {
        for (auto& entry : entries_) {
            if (entry.process && entry.process->state() != QProcess::NotRunning) {
                entry.process->terminate();
                if (!entry.process->waitForFinished(1000)) entry.process->kill();
            }
            entry.running = false;
        }
        updateSummary();
    }

protected:
    void closeEvent(QCloseEvent* event) override {
        hide();
        event->ignore();
    }

private:
    static QString shortTabTitle(const QString& title) {
        return title.size() > 22 ? title.left(20) + QStringLiteral("…") : title;
    }

    BuildEntry* findEntry(int tabId) {
        for (auto& entry : entries_) {
            if (entry.tabId == tabId) return &entry;
        }
        return nullptr;
    }

    void requestCloseTabAt(int index) {
        QWidget* page = tabs_->widget(index);
        if (!page) return;
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            auto& entry = entries_[i];
            if (entry.page != page) continue;
            if (entry.running) {
                const auto answer = QMessageBox::question(
                    this, "Cancel active build",
                    QString("Cancel the active build for %1?").arg(entry.gameTitle),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                if (answer != QMessageBox::Yes) return;
                if (entry.process && entry.process->state() != QProcess::NotRunning) {
                    entry.process->terminate();
                    if (!entry.process->waitForFinished(1000)) entry.process->kill();
                }
                entry.running = false;
            }
            tabs_->removeTab(index);
            page->deleteLater();
            entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        updateSummary();
    }

    void clearFinishedTabs() {
        for (int i = tabs_->count() - 1; i >= 0; --i) {
            QWidget* page = tabs_->widget(i);
            for (std::size_t j = 0; j < entries_.size(); ++j) {
                if (entries_[j].page == page && !entries_[j].running) {
                    tabs_->removeTab(i);
                    page->deleteLater();
                    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(j));
                    break;
                }
            }
        }
        updateSummary();
    }

    void updateSummary(bool notify = true) {
        int running = 0;
        int finished = 0;
        for (const auto& entry : entries_) {
            if (entry.running) ++running;
            else ++finished;
        }
        const bool hasTabs = !entries_.empty();
        if (tabs_) tabs_->setVisible(hasTabs);
        if (emptyLabel_) emptyLabel_->setVisible(!hasTabs);
        if (clearFinishedButton_) clearFinishedButton_->setEnabled(finished > 0);
        if (summaryLabel_) {
            if (running == 0 && queuedCount_ == 0 && finished == 0) {
                summaryLabel_->setText("Idle · no active builds");
            } else {
                summaryLabel_->setText(QString("%1 running · %2 queued · %3 finished tab%4 (max %5 simultaneous)")
                    .arg(running).arg(queuedCount_).arg(finished)
                    .arg(finished == 1 ? QStringLiteral("") : QStringLiteral("s"))
                    .arg(maxSimultaneous()));
            }
        }
        if (notify && onStateChanged) onStateChanged();
    }

    std::vector<BuildEntry> entries_;
    int nextTabId_ = 1;
    int queuedCount_ = 0;
    bool suppressConcurrencySignal_ = false;
    QLabel* summaryLabel_ = nullptr;
    QSpinBox* maxSimultaneousSpin_ = nullptr;
    QPushButton* clearFinishedButton_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QLabel* emptyLabel_ = nullptr;
};

class MainWindow final : public QMainWindow {
public:
    MainWindow() {
        QCoreApplication::setOrganizationName("RetroRoulette");
        QCoreApplication::setApplicationName("RetroRoulette");
        connect(&twitchIntegration_, &TwitchIntegration::statusChanged, this, [this](const QString& status) {
            twitchStatus_ = status;
            statusBar()->showMessage("Twitch · " + status, 6000);
        });
        connect(&twitchIntegration_, &TwitchIntegration::redemptionReceived, this,
            [this](const QString& action, const QString& viewer, const QString& reward, const QString& redemptionId) {
                statusBar()->showMessage(QString("Twitch · %1 redeemed %2").arg(viewer, reward), 7000);
                if (activeRun_) activeRun_->showTwitchAlert(viewer, reward, action);
                applyViewerEffect(action, redemptionId, viewer, reward);
            });
        setWindowTitle("Retro Roulette");
        setMinimumSize(1024, 620);
        setAcceptDrops(true);
        loadLibrary();
        applyWindowPreset();
        if (windowSizePreset_ != 2) {
            if (const auto remembered = loadRememberedWindowPos("mainPos", windowPlacementStore().mainPos)) {
                move(clampWindowPosition(*remembered, size()));
            }
        }
        buildUi();
        refreshTable();
    }
    /* The streamer's per-effect duration, clamped to the effect's own range.
     * Falls back to the catalogue default when nothing has been configured. */
    int configuredEffectDuration(const rr::ViewerEffect& effect) const {
        QSettings settings;
        const int saved = settings.value(QStringLiteral("twitch/%1.duration").arg(effect.action),
                                         effect.defaultDuration).toInt();
        if (effect.maxDuration <= 0) return 0;
        return std::clamp(saved, effect.minDuration, effect.maxDuration);
    }

    /* One entry point for every viewer effect, Channel Points or Bits.
     *
     * The refund rule is uniform and lives here rather than in each branch: an
     * effect that cannot run right now is either *queued* (invincibility, which
     * is worth waiting for) or *refused with a refund* (everything else).
     * Nothing is ever silently dropped, and a redemption is never left pending
     * in the channel's queue.
     */
    void applyViewerEffect(const QString& actionWithValue, const QString& redemptionId,
                           const QString& viewer, const QString& reward) {
        /* No Retro Roulette reward prompts for viewer input any more, so the
         * action arrives on its own. Older redemptions and Bits purchases can
         * still carry a "rewind:15" suffix, so the value is split off and
         * discarded rather than allowed to fail the lookup. */
        QString action = actionWithValue;
        const qsizetype sep = actionWithValue.indexOf(QLatin1Char(':'));
        if (sep > 0) action = actionWithValue.left(sep);

        const auto* effect = rr::findViewerEffect(action);
        if (!effect) {
            refuse(redemptionId, action, "unknown effect");
            return;
        }
        /* The streamer's configured duration, not the catalogue default: a value
         * set in the settings UI must be what the viewer actually gets. */
        const int configuredSeconds = configuredEffectDuration(*effect);

        if (action == QStringLiteral("reset")) {
            const bool applied = activeRun_ && activeRun_->restartCurrentGameFromTwitch();
            if (applied) { flash(QStringLiteral("RESET by %1").arg(viewer.trimmed().isEmpty() ? reward : viewer)); }
            else refuse(redemptionId, action, "no game running");
            return;
        }

        if (action == QStringLiteral("rewind")) {
            if (!activeRun_) { refuse(redemptionId, action, "no game running"); return; }
            /* Always the configured amount. A viewer cannot choose how far to
             * rewind, so any digits that arrived are ignored rather than
             * honoured -- a streamer who wants a different rewind changes it in
             * settings, and every viewer gets the same one. */
            const int clamped = std::clamp(configuredEffectDuration(*effect),
                                           effect->minDuration, effect->maxDuration);
            const bool started = activeRun_->rewindCurrentGameFromTwitch(clamped,
                [this, redemptionId](bool applied) {
                    twitchIntegration_.completeAction(redemptionId, QStringLiteral("rewind"), applied);
                    if (!applied) statusBar()->showMessage(
                        "Twitch rewind could not be applied; points were refunded.", 9000);
                });
            if (started) flash(QStringLiteral("REWIND %1s by %2").arg(clamped).arg(viewer));
            else refuse(redemptionId, action, "rewind unavailable");
            return;
        }

        if (action == QStringLiteral("skip")) {
            if (!activeRun_) { refuse(redemptionId, action, "no game running"); return; }
            const bool applied = activeRun_->skipCurrentGameFromTwitch();
            if (applied) flash(QStringLiteral("SKIPPED by %1").arg(viewer));
            else refuse(redemptionId, action, "skip unavailable");
            return;
        }

        if (action == QStringLiteral("invincible")) {
            /* Queued rather than refused: invincibility is worth waiting for, and
             * a viewer who spends points on a puzzle game should get it on the
             * next game that can use it. */
            const int seconds = configuredSeconds;
            /* Queue only when it did not apply: appending unconditionally would
             * hand the viewer a second, free grant on the next game. */
            if (activeRun_ && activeRun_->grantInvincibilityFromTwitch(seconds)) {
                flash(QStringLiteral("INVINCIBLE %1s by %2").arg(seconds).arg(viewer));
                twitchIntegration_.completeAction(redemptionId, action, true);
            } else {
                pendingInvincibility_.append(seconds);
                flash(QStringLiteral("INVINCIBILITY QUEUED by %1").arg(viewer),
                      QStringLiteral("Applies when a supported game starts."));
                /* Fulfilled, not refunded: the promise is kept, just later. A
                 * refund here would let the viewer keep the points and still
                 * receive the queued effect. */
                twitchIntegration_.completeAction(redemptionId, action, true);
            }
            return;
        }

        /* The timed visual and control effects all go through the same runner
         * control file. No active run means nothing to affect. */
        if (!activeRun_) { refuse(redemptionId, action, "no game running"); return; }
        /* The streamer's duration only; viewer-supplied digits are ignored. */
        const int seconds = configuredSeconds;
        const LiveEffect live = liveEffectFor(action);
        if (!writeLiveEffectsControlFile(live, seconds * 1000)) {
            refuse(redemptionId, action, "control file unwritable");
            return;
        }
        effectUntil_ = QDateTime::currentDateTime().addSecs(seconds);
        flash(QStringLiteral("%1 for %2s by %3").arg(action.toUpper()).arg(seconds).arg(viewer));
        twitchIntegration_.completeAction(redemptionId, action, true);
        startEffectHeartbeat();
    }

    void refuse(const QString& redemptionId, const QString& action, const QString& why) {
        statusBar()->showMessage(
            QStringLiteral("Twitch %1 unavailable (%2); points were refunded.").arg(action, why), 9000);
        /* An empty id means a Bits purchase: there is no redemption to cancel,
         * and Twitch cannot refund bits. Say so rather than doing nothing
         * silently. */
        if (redemptionId.isEmpty())
            statusBar()->showMessage(
                QStringLiteral("A bits purchase for %1 could not be applied.").arg(action), 12000);
        else
            twitchIntegration_.completeAction(redemptionId, action, false);
    }

    /* Three arguments, all meaningful: the alert label renders
     * "TWITCH REDEEM · <viewer> · <reward> · <action>", so passing a detail
     * string as the viewer would put a sentence where a name belongs. */
    void flash(const QString& headline, const QString& detail = QString()) {
        const QString line = detail.isEmpty() ? headline
                                              : headline + QStringLiteral(" · ") + detail;
        if (activeRun_) activeRun_->showTwitchAlert(line, detail, QString());
        statusBar()->showMessage(line, 9000);
    }

    /* Write the effect file once more on the deadline, so the runner's own
     * expiry and the launcher agree even if the runner polled late. */
    void startEffectHeartbeat() {
        QTimer::singleShot(1000, this, [this] {
            if (effectUntil_.isValid() && QDateTime::currentDateTime() < effectUntil_) {
                startEffectHeartbeat();
                return;
            }
            writeLiveEffectsControlFile(LiveEffect(), 0);
            effectUntil_ = QDateTime();
            /* Anything queued for a game that never started is not lost: it is
             * retried on the next launch. */
        });
    }

    ~MainWindow() override {
        shuttingDown_ = true;
        if (librarySaveTimer_ && librarySaveTimer_->isActive()) saveLibrary();
        /* Also here, not only in closeEvent: an application quit that never
         * closes the window (a session logout, or a command-line exit) skips
         * that path entirely, and the alerts would outlive the app. The flag
         * makes a normal close-then-destroy a single shutdown. */
        if (!twitchShutDown_) {
            twitchShutDown_ = true;
            twitchIntegration_.shutDownAtExit();
        }
        if (compileManager_) {
            compileManager_->onStateChanged = {};
            compileManager_->onConcurrencyChanged = {};
            compileManager_->stopAllBuilds();
            delete compileManager_.data();
            compileManager_.clear();
        }
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == versionBadge_ && event->type() == QEvent::MouseButtonDblClick) {
            openSecretInvincibilityDialog();
            return true;
        }
        if (watched == modePillLabel_ && event->type() == QEvent::MouseButtonRelease) {
            openGeneralSettings();
            return true;
        }
        return QMainWindow::eventFilter(watched, event);
    }
    void showEvent(QShowEvent* event) override {
        QMainWindow::showEvent(event);
        if (!positionTrackingReady_) {
            QTimer::singleShot(0, this, [this] { positionTrackingReady_ = true; });
        }
    }
    void moveEvent(QMoveEvent* event) override {
        QMainWindow::moveEvent(event);
        if (positionTrackingReady_ && isVisible() && !isMinimized() && !isMaximized()) {
            saveRememberedWindowPos("mainPos", windowPlacementStore().mainPos, pos());
        }
    }
    void closeEvent(QCloseEvent* event) override {
        if (isVisible() && !isMinimized() && !isMaximized()) {
            saveRememberedWindowPos("mainPos", windowPlacementStore().mainPos, pos());
        }
        if (compileManager_) {
            compileManager_->stopAllBuilds();
        }
        if (activeRun_) {
            activeRun_->forceQuitRun();
        }
        /* Closing Retro Roulette must stop the alerts, not just stop listening
         * for them: the OBS browser source outlives this process, so anything on
         * screen when the app exits stays on screen. This clears the overlay and
         * takes the rewards out of service so a viewer cannot redeem an effect
         * that nothing is left to perform. Guarded so it runs once even if the
         * window is closed and reopened. */
        if (!twitchShutDown_) {
            twitchShutDown_ = true;
            twitchIntegration_.shutDownAtExit();
        }
        QMainWindow::closeEvent(event);
    }
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData() && event->mimeData()->hasUrls()) {
            event->acceptProposedAction();
            return;
        }
        QMainWindow::dragEnterEvent(event);
    }
    void dropEvent(QDropEvent* event) override {
        if (!event->mimeData() || !event->mimeData()->hasUrls()) {
            QMainWindow::dropEvent(event);
            return;
        }
        QStringList romPaths;
        for (const QUrl& url : event->mimeData()->urls()) {
            if (!url.isLocalFile()) continue;
            const QString local = url.toLocalFile();
            const QFileInfo info(local);
            if (info.isDir()) {
                collectRomFilesInDirectory(local, romPaths);
            } else if (info.isFile()) {
                romPaths << local;
            }
        }
        if (!romPaths.isEmpty()) {
            event->acceptProposedAction();
            importRomPaths(romPaths, true);
        }
    }

public:

    void startNativeBuildWorker(const QString& gameId, bool buildAll, bool decompileOnly) {
#ifdef Q_OS_WIN
        writeDiagnosticMessage(buildAll
            ? QStringLiteral("Native build worker initializing a full-library queue")
            : QString("Native build worker initializing game %1").arg(gameId), "native-build");
        nativeBuildWorkerMode_ = true;
        maxSimultaneousBuilds_ = 1; // Keep a one-click full-library worker build within ordinary memory limits.
        buildQueue_.clear();
        if (buildAll) {
            for (const auto& game : games_) buildQueue_.push_back({game.id, decompileOnly});
        } else if (findGame(ss(gameId))) {
            buildQueue_.push_back({ss(gameId), decompileOnly});
        }
        if (buildQueue_.empty()) {
            writeDiagnosticMessage(buildAll ? "Native build worker found no installed games."
                                            : "Native build worker could not find the requested game.", "native-build", true);
            qCritical().noquote() << (buildAll ? "No installed games are available to build."
                                               : "The requested game is no longer installed in the library.");
            QCoreApplication::exit(1);
            return;
        }
        writeDiagnosticMessage(QString("Native build queue contains %1 game(s)").arg(buildQueue_.size()), "native-build");
        buildAllFailures_.clear();
        batchSummaryPending_ = true;
        buildAllActive_ = 0;
        updateBuildButtonsState();
        QTimer::singleShot(0, this, [this] { pumpBuildQueue(); });
#else
        Q_UNUSED(gameId);
        Q_UNUSED(buildAll);
        Q_UNUSED(decompileOnly);
#endif
    }

private:
    void applyWindowPreset() {
        if (windowSizePreset_ == 2) {
            showMaximized();
            return;
        }
        if (isMaximized()) showNormal();
        resize(windowSizePreset_ == 1 ? QSize(1600, 900) : QSize(1280, 720));
    }
    void editControllerMapping(const QString& console) {
        const bool nes = console == QStringLiteral("NES");
        const QString title = nes ? QStringLiteral("NES Gamepad Buttons") : QStringLiteral("SNES Gamepad Buttons");
        QDialog dialog(this);
        dialog.setWindowTitle(title);
        dialog.setMinimumWidth(430);
        auto* layout = new QVBoxLayout(&dialog);
        auto* description = new QLabel("Choose which standard gamepad button sends each console input. Changes apply the next time a game starts. Rewind defaults to L2 on both NES and SNES; on SNES, holding the fast-forward button runs the game unpaced until you let go.");
        description->setWordWrap(true);
        layout->addWidget(description);
        auto* form = new QFormLayout;
        layout->addLayout(form);
        const QStringList actions = nes
            ? QStringList{"a", "b", "select", "start", "up", "down", "left", "right", "rewind"}
            : QStringList{"up", "down", "left", "right", "select", "start", "a", "b", "x", "y", "l", "r",
                          "fastforward", "rewind"};
        const QHash<QString, QString> labels{{"a", "A"}, {"b", "B"}, {"x", "X"}, {"y", "Y"},
            {"select", "Select"}, {"start", "Start"}, {"up", "Up"}, {"down", "Down"},
            {"left", "Left"}, {"right", "Right"}, {"l", "L shoulder"}, {"r", "R shoulder"},
            {"fastforward", "Fast forward (hold)"}, {"rewind", "Rewind timeline"}};
        QStringList displayOptions{"A (bottom)", "B (right)", "X (left)", "Y (top)", "Back / Select", "Start",
                                  "Left shoulder", "Right shoulder", "D-pad up", "D-pad down", "D-pad left", "D-pad right"};
        QStringList values{"a", "b", "x", "y", "back", "start", "leftshoulder", "rightshoulder",
                           "dpup", "dpdown", "dpleft", "dpright"};
        if (!nes) values = {"A", "B", "X", "Y", "Back", "Start", "Lb", "Rb",
                            "DpadUp", "DpadDown", "DpadLeft", "DpadRight"};
        QHash<QString, QComboBox*> selectors;
        for (const QString& action : actions) {
            auto* selector = new QComboBox;
            if (action == QStringLiteral("rewind")) {
                if (nes) {
                    selector->addItem("L2 (trigger) [default]", "lefttrigger+");
                    selector->addItem("R2 (trigger)", "righttrigger+");
                    selector->addItem("L1 (LB)", "leftshoulder");
                    selector->addItem("R1 (RB)", "rightshoulder");
                    selector->addItem("Back + R3", "back+rightstick");
                    selector->addItem("None", "none");
                } else {
                    selector->addItem("L2 (trigger) [default]", "L2");
                    selector->addItem("R2 (trigger)", "R2");
                    selector->addItem("L1 (LB)", "L1");
                    selector->addItem("R1 (RB)", "R1");
                    selector->addItem("None", "none");
                }
            } else {
                for (int i = 0; i < values.size(); ++i) selector->addItem(displayOptions.at(i), values.at(i));
                if (nes && action == QStringLiteral("a")) selector->addItem("A + B (default)", "a,b");
                if (nes && action == QStringLiteral("b")) selector->addItem("X + Y (default)", "x,y");
                if (action == QStringLiteral("fastforward")) {
                    // The analog triggers are the natural hold-to-speed-up input;
                    // they are only offered here so a seat input keeps its own list.
                    selector->addItem("R2 (trigger)", "R2");
                    selector->addItem("L2 (trigger)", "L2");
                    selector->addItem("None", "none");
                }
            }
            const QString key = QStringLiteral("controller/") + (nes ? QStringLiteral("nes/") : QStringLiteral("snes/")) + action;
            const QString current = QSettings().value(key, controllerMappingValue(console, action)).toString();
            const int index = selector->findData(current);
            selector->setCurrentIndex(index >= 0 ? index : 0);
            selectors.insert(action, selector);
            form->addRow((nes ? QStringLiteral("NES ") : QStringLiteral("SNES ")) + labels.value(action), selector);
        }
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto* reset = buttons->addButton("Restore defaults", QDialogButtonBox::ResetRole);
        connect(reset, &QPushButton::clicked, &dialog, [selectors, actions, nes] {
            const QString consoleName = nes ? QStringLiteral("NES") : QStringLiteral("SNES");
            for (const QString& action : actions) {
                const int index = selectors.value(action)->findData(defaultControllerMappingValue(consoleName, action));
                if (index >= 0) selectors.value(action)->setCurrentIndex(index);
            }
        });
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted) return;
        QSettings settings;
        for (const QString& action : actions) {
            const QString key = QStringLiteral("controller/") + (nes ? QStringLiteral("nes/") : QStringLiteral("snes/")) + action;
            settings.setValue(key, selectors.value(action)->currentData().toString());
        }
        settings.sync();
        statusBar()->showMessage(title + " saved. It will apply when the next game starts.", 5000);
    }

    void openGeneralSettings() {
        QDialog dialog(this);
        dialog.setWindowTitle("Retro Roulette · Settings");
        dialog.setMinimumSize(780, 560);
        dialog.resize(820, 600);
        dialog.setStyleSheet(
            "QDialog{background:#141e2d;color:#f4f1e9;}"
            "QLabel{color:#f4f1e9;}"
            "QScrollArea{background:transparent;border:0;}"
            "QScrollArea > QWidget > QWidget{background:transparent;}"
            "QListWidget#settingsNav{background:#182436;border:0;border-right:1px solid #283a50;outline:0;padding:8px 0;font-size:12px;font-weight:600;}"
            "QListWidget#settingsNav::item{color:#b7c2d0;padding:12px 16px;border-left:3px solid transparent;}"
            "QListWidget#settingsNav::item:hover{background:#1e2e44;color:#f4f1e9;}"
            "QListWidget#settingsNav::item:selected{background:#23364c;color:#c5f36b;border-left:3px solid #c5f36b;font-weight:700;}"
            "QFrame#settingsCard{background:#1b2838;border:1px solid #2b3f56;border-left:3px solid #c5f36b;border-radius:0;}"
            "QFrame#settingsCardAmber{background:#1b2838;border:1px solid #2b3f56;border-left:3px solid #e6a84b;border-radius:0;}");

        auto* root = new QVBoxLayout(&dialog);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);

        auto* header = new QFrame;
        header->setStyleSheet("QFrame{background:#182436;border-bottom:1px solid #283a50;}");
        auto* headerLayout = new QVBoxLayout(header);
        headerLayout->setContentsMargins(20, 14, 20, 12);
        headerLayout->setSpacing(2);
        auto* headerTitle = new QLabel("SETTINGS");
        headerTitle->setStyleSheet("font-size:17px;font-weight:800;letter-spacing:1.2px;color:#f4f1e9;");
        auto* headerSubtitle = new QLabel("Configure run rules, audio and cues, controller layouts, Twitch rewards, and library behavior.");
        headerSubtitle->setStyleSheet("color:#93a4b8;font-size:11px;");
        headerLayout->addWidget(headerTitle);
        headerLayout->addWidget(headerSubtitle);
        root->addWidget(header);

        auto* body = new QHBoxLayout;
        body->setContentsMargins(0, 0, 0, 0);
        body->setSpacing(0);

        auto* nav = new QListWidget;
        nav->setObjectName("settingsNav");
        nav->setFixedWidth(196);
        nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        nav->addItems({
            QStringLiteral("General"),
            QStringLiteral("Runs & Rules"),
            QStringLiteral("Audio & Cues"),
            QStringLiteral("Controls"),
            QStringLiteral("Games"),
            QStringLiteral("Twitch"),
            QStringLiteral("Library & Advanced"),
        });

        auto* stack = new QStackedWidget;
        body->addWidget(nav);
        body->addWidget(stack, 1);
        root->addLayout(body, 1);

        auto makePage = [stack]() -> QVBoxLayout* {
            auto* page = new QWidget;
            auto* layout = new QVBoxLayout(page);
            layout->setContentsMargins(20, 18, 20, 18);
            layout->setSpacing(14);
            auto* scroll = new QScrollArea;
            scroll->setWidgetResizable(true);
            scroll->setFrameShape(QFrame::NoFrame);
            scroll->setWidget(page);
            stack->addWidget(scroll);
            return layout;
        };

        auto makeCard = [](QVBoxLayout* parent, const QString& title, const QString& subtitle, bool amber = false) -> QVBoxLayout* {
            auto* card = new QFrame;
            card->setObjectName(amber ? QStringLiteral("settingsCardAmber") : QStringLiteral("settingsCard"));
            auto* cardLayout = new QVBoxLayout(card);
            cardLayout->setContentsMargins(16, 13, 16, 14);
            cardLayout->setSpacing(10);
            auto* titleLabel = new QLabel(title);
            titleLabel->setStyleSheet(QString("font-size:12px;font-weight:800;letter-spacing:.8px;color:%1;")
                .arg(amber ? QStringLiteral("#e6a84b") : QStringLiteral("#c5f36b")));
            cardLayout->addWidget(titleLabel);
            if (!subtitle.isEmpty()) {
                auto* subLabel = new QLabel(subtitle);
                subLabel->setWordWrap(true);
                subLabel->setStyleSheet("color:#9eb0c4;font-size:11px;");
                cardLayout->addWidget(subLabel);
            }
            parent->addWidget(card);
            return cardLayout;
        };

        auto makeHint = [](const QString& text) -> QLabel* {
            auto* label = new QLabel(text);
            label->setWordWrap(true);
            label->setStyleSheet("color:#8f9fb2;font-size:11px;");
            return label;
        };

        // ── 1. General ────────────────────────────────────────────────────────
        auto* generalPage = makePage();

        auto* windowCard = makeCard(generalPage, "LAUNCHER WINDOW",
            "Starting size, remembered positions, and how windows sit over the game.");
        auto* windowForm = new QFormLayout;
        windowForm->setSpacing(10);
        auto* windowSize = new QComboBox;
        windowSize->addItem("720p · 1280 × 720", 0);
        windowSize->addItem("900p · 1600 × 900", 1);
        windowSize->addItem("Maximized", 2);
        windowSize->setCurrentIndex(std::max(0, windowSize->findData(windowSizePreset_)));
        styleInput(windowSize);
        auto* windowPositionMemory = new QComboBox;
        windowPositionMemory->addItem("Off · always center/default", static_cast<int>(WindowPositionMemory::Off));
        windowPositionMemory->addItem("Session only · reset when closed", static_cast<int>(WindowPositionMemory::SessionOnly));
        windowPositionMemory->addItem("On · remember across launches", static_cast<int>(WindowPositionMemory::Persistent));
        windowPositionMemory->setCurrentIndex(std::max(0, windowPositionMemory->findData(
            static_cast<int>(configuredWindowPositionMemory()))));
        styleInput(windowPositionMemory);
        auto* unanimousWindowTitle = new QCheckBox("Give every game window one name for OBS");
        unanimousWindowTitle->setChecked(unanimousGameWindowTitle_);
        unanimousWindowTitle->setToolTip(
            "Every native game window on every console (NES, SNES, Genesis and Game Boy) is "
            "titled exactly “Retro Roulette”, whatever game is running. OBS then needs one "
            "window-capture source instead of one per game. Applies to the next game launched.");
        auto* alwaysOnTop = new QCheckBox("Keep the live run panel above the game");
        alwaysOnTop->setChecked(runPanelOnTop_);
        auto* neverOnTop = new QCheckBox("Never keep any window above the game");
        neverOnTop->setChecked(neverOnTop_);
        neverOnTop->setToolTip("Overrides the setting above, and anything else on this tab that "
                               "would raise a window over the game.");
        connect(neverOnTop, &QCheckBox::toggled, alwaysOnTop, [alwaysOnTop](bool on) {
            alwaysOnTop->setEnabled(!on);
        });
        alwaysOnTop->setEnabled(!neverOnTop_);
        windowForm->addRow("Launcher window", windowSize);
        windowForm->addRow("Window positions", windowPositionMemory);
        windowForm->addRow(QString(), unanimousWindowTitle);
        windowForm->addRow(QString(), alwaysOnTop);
        windowForm->addRow(QString(), neverOnTop);
        windowCard->addLayout(windowForm);
        windowCard->addWidget(makeHint("Remembers where you placed the launcher, live run panel, and each console’s game window (including maximized state)."));

        auto* panelCard = makeCard(generalPage, "RUN PANEL",
            "How the live panel behaves when a run starts and while it is on screen.");
        auto* startCompactCheck = new QCheckBox("Always start the run panel in compact mode");
        startCompactCheck->setChecked(QSettings().value(
            "ui/startCompactRun", QSettings().value("ui/runCompactMode", false)).toBool());
        startCompactCheck->setStyleSheet("font-weight:600;");
        panelCard->addWidget(startCompactCheck);
        panelCard->addWidget(makeHint("Compact mode keeps the seed, hearts, timer and clear controls visible without the full stage table. You can still toggle it from the panel itself."));
        auto* opacityRow = new QHBoxLayout;
        opacityRow->setSpacing(12);
        auto* opacitySlider = new QSlider(Qt::Horizontal);
        opacitySlider->setRange(60, 100);
        opacitySlider->setValue(std::clamp(QSettings().value("ui/runPanelOpacity", 100).toInt(), 60, 100));
        opacitySlider->setStyleSheet("QSlider::groove:horizontal{height:6px;background:#344960;} QSlider::handle:horizontal{width:18px;margin:-6px 0;background:#c5f36b;border:0;}");
        auto* opacityValue = new QLabel(QString("%1%").arg(opacitySlider->value()));
        opacityValue->setMinimumWidth(44);
        opacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        opacityValue->setStyleSheet("color:#c5f36b;font-weight:700;");
        connect(opacitySlider, &QSlider::valueChanged, opacityValue, [opacityValue](int value) {
            opacityValue->setText(QString("%1%").arg(value));
        });
        opacityRow->addWidget(new QLabel("Panel opacity"));
        opacityRow->addWidget(opacitySlider, 1);
        opacityRow->addWidget(opacityValue);
        panelCard->addLayout(opacityRow);
        panelCard->addWidget(makeHint("Applies to the active run panel immediately after saving. Lower values let the game show through; 100% is fully opaque."));

        auto* behaviorCard = makeCard(generalPage, "RUN BEHAVIOR",
            "Confirmation and local history for finished or abandoned runs.");
        auto* confirmQuitCheck = new QCheckBox("Ask before ending an active run");
        confirmQuitCheck->setChecked(QSettings().value("ui/confirmQuitDuringRun", true).toBool());
        confirmQuitCheck->setStyleSheet("font-weight:600;");
        behaviorCard->addWidget(confirmQuitCheck);
        behaviorCard->addWidget(makeHint("When on, closing the run panel during an unfinished run asks whether to keep playing or record the run as ended."));
        auto* recordHistoryCheck = new QCheckBox("Save finished runs to the local run history");
        recordHistoryCheck->setChecked(QSettings().value("history/record", true).toBool());
        behaviorCard->addWidget(recordHistoryCheck);
        behaviorCard->addWidget(makeHint("The post-run summary and splits still appear when this is off; only the permanent history entry is skipped. History never leaves this computer."));

        auto* maintenanceCard = makeCard(generalPage, "MAINTENANCE",
            "Open the per-user configuration and log folder, or start over.", true);
        auto* maintenanceRow = new QHBoxLayout;
        maintenanceRow->setSpacing(10);
        auto* openConfigBtn = new QPushButton("OPEN CONFIG & LOGS");
        openConfigBtn->setObjectName("secondary");
        connect(openConfigBtn, &QPushButton::clicked, this, [] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(appDataRoot()));
        });
        auto* resetSettingsBtn = new QPushButton("RESET ALL SETTINGS…");
        resetSettingsBtn->setObjectName("secondary");
        resetSettingsBtn->setStyleSheet("QPushButton{background:#4a2531;border:1px solid #6b3c4b;color:#f3a8b8;} QPushButton:hover{background:#663041;color:#ffd0da;}");
        connect(resetSettingsBtn, &QPushButton::clicked, &dialog, [&dialog] {
            const auto answer = QMessageBox::warning(&dialog, "Reset all settings?",
                "This removes every Retro Roulette preference: the imported library, per-game options, "
                "window positions, Twitch rewards, controller mappings and run-history settings. "
                "ROM files and native builds are not deleted.\n\nRetro Roulette will close afterwards.",
                QMessageBox::Cancel | QMessageBox::Reset, QMessageBox::Cancel);
            if (answer != QMessageBox::Reset) return;
            QSettings settings;
            settings.clear();
            settings.sync();
            QMessageBox::information(&dialog, "Settings reset",
                "Preferences were cleared. Retro Roulette will close now; start it again to import your ROMs.");
            QCoreApplication::quit();
        });
        maintenanceRow->addWidget(openConfigBtn);
        maintenanceRow->addWidget(resetSettingsBtn);
        maintenanceRow->addStretch(1);
        maintenanceCard->addLayout(maintenanceRow);
        generalPage->addStretch();

        // ── 2. Runs & Rules ───────────────────────────────────────────────────
        auto* runPage = makePage();

        auto* modeCard = makeCard(runPage, "RUN MODE & PACING",
            "Choose between timed Softcore Medals or Classic Hearts difficulty ramping.");
        auto* softcoreCheck = new QCheckBox("Enable Softcore Medals mode");
        softcoreCheck->setChecked(softcoreEnabled_);
        softcoreCheck->setStyleSheet("font-weight:600;");
        modeCard->addWidget(softcoreCheck);
        modeCard->addWidget(makeHint("Timed survival runs with per-game Bronze, Silver, and Gold medal records."));

        auto* targetRow = new QWidget;
        auto* targetLayout = new QHBoxLayout(targetRow);
        targetLayout->setContentsMargins(26, 2, 0, 2);
        targetLayout->setSpacing(10);
        targetLayout->addWidget(new QLabel("Gold medal target"));
        auto* targetSpin = new WheelSafeSpinBox;
        targetSpin->setRange(1, 180);
        targetSpin->setSuffix(" min");
        targetSpin->setValue(survivalMinutes_);
        styleInput(targetSpin);
        auto* medalHint = makeHint("Bronze unlocks at 1/3 and Silver at 2/3 of this target.");
        targetLayout->addWidget(targetSpin);
        targetLayout->addWidget(medalHint, 1);
        modeCard->addWidget(targetRow);

        auto* rampRow = new QHBoxLayout;
        rampRow->setSpacing(12);
        auto* rampLabel = new QLabel("Stage ramp pace (Classic Hearts)");
        auto* rampControl = new QComboBox;
        rampControl->addItem("Steady", static_cast<int>(rr::RampStyle::Steady));
        rampControl->addItem("Gentle", static_cast<int>(rr::RampStyle::Gentle));
        rampControl->addItem("Fast", static_cast<int>(rr::RampStyle::Fast));
        rampControl->addItem("No ramp", static_cast<int>(rr::RampStyle::None));
        rampControl->setCurrentIndex(std::max(0, rampControl->findData(rampStyle_)));
        rampControl->setToolTip("Controls how a run climbs from easy to hard: the lengths of Classic Hearts rounds, the "
                                "levels picked inside a game, and where in Super Mario World's and Donkey Kong "
                                "Country's level lists its stages are drawn from. No ramp draws every level evenly.");
        rampControl->setEnabled(!softcoreEnabled_);
        styleInput(rampControl);
        rampRow->addWidget(rampLabel);
        rampRow->addWidget(rampControl, 1);
        modeCard->addLayout(rampRow);

        targetRow->setVisible(softcoreEnabled_);
        connect(softcoreCheck, &QCheckBox::toggled, this, [targetRow, rampControl](bool enabled) {
            targetRow->setVisible(enabled);
            rampControl->setEnabled(!enabled);
        });

        runPage->addWidget(makeHint("Tetris time and line goals, Super Bomberman 3 substage rules, Dr. Mario pill speed and every other title-specific option now live under Games."));
        runPage->addStretch();

        // ── 3. Audio & Cues ───────────────────────────────────────────────────
        auto* avPage = makePage();

        auto* audioCard = makeCard(avPage, "AUDIO CONTROLLER & CUES",
            "Perceptual master volume, cross-game loudness normalization, and per-game boosts across NES, SNES, Genesis, and cues.");
        auto* volumeRow = new QHBoxLayout;
        volumeRow->setSpacing(12);
        auto* volumeSlider = new QSlider(Qt::Horizontal);
        volumeSlider->setRange(0, 100);
        cueVolumePercent_ = configuredCueVolumePercent();
        volumeSlider->setValue(cueVolumePercent_);
        auto* volumeValue = new QLabel(QString("%1%").arg(cueVolumePercent_));
        volumeValue->setMinimumWidth(44);
        volumeValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        volumeValue->setStyleSheet("color:#c5f36b;font-weight:700;");
        volumeRow->addWidget(new QLabel("Master volume"));
        volumeRow->addWidget(volumeSlider, 1);
        volumeRow->addWidget(volumeValue);
        connect(volumeSlider, &QSlider::valueChanged, volumeValue, [volumeValue](int value) {
            volumeValue->setText(QString("%1%").arg(value));
        });
        audioCard->addLayout(volumeRow);
        auto* muteCheck = new QCheckBox("Mute all game audio and soundboard cues");
        muteCheck->setChecked(configuredMasterMuted());
        audioCard->addWidget(muteCheck);
        auto* autoNormalizeCheck = new QCheckBox("Auto-level loudness across all games (recommended)");
        autoNormalizeCheck->setChecked(configuredAudioNormalize());
        autoNormalizeCheck->setStyleSheet("font-weight:600;");
        audioCard->addWidget(autoNormalizeCheck);
        audioCard->addWidget(makeHint("Normalizes quiet and loud NES, SNES, and Genesis games to the same perceived loudness with peak limiting. You can also adjust master, auto-level, and per-game volume boosts (0–300%) live in the Run Panel during gameplay."));
        auto* soundboardRow = new QHBoxLayout;
        soundboardRow->setSpacing(12);
        auto* resetBoostsBtn = new QPushButton("RESET ALL PER-GAME BOOSTS");
        resetBoostsBtn->setObjectName("secondary");
        connect(resetBoostsBtn, &QPushButton::clicked, this, [this, resetBoostsBtn] {
            QSettings s;
            s.beginGroup(QStringLiteral("audio/gameVolume"));
            s.remove(QString());
            s.endGroup();
            s.sync();
            if (activeRun_) activeRun_->syncAudioControllerFromSettings();
            resetBoostsBtn->setText("PER-GAME BOOSTS RESET");
            QTimer::singleShot(1600, resetBoostsBtn, [resetBoostsBtn] {
                if (resetBoostsBtn) resetBoostsBtn->setText("RESET ALL PER-GAME BOOSTS");
            });
        });
        soundboardRow->addWidget(resetBoostsBtn);
        soundboardRow->addStretch();
        auto* openSoundboard = new QPushButton("CUSTOM SOUNDBOARD…");
        openSoundboard->setObjectName("secondary");
        soundboardRow->addWidget(openSoundboard);
        connect(openSoundboard, &QPushButton::clicked, this, [this] {
            SoundboardDialog soundboard(this);
            soundboard.exec();
        });
        audioCard->addLayout(soundboardRow);

        avPage->addStretch();

        // ── 4. Controls ───────────────────────────────────────────────────────
        auto* controlsPage = makePage();

        auto* nesCard = makeCard(controlsPage, "NES CONTROLLER",
            "Standard SDL gamepad button mapping for native NES games.");
        auto* nesRow = new QHBoxLayout;
        nesRow->setSpacing(12);
        nesRow->addWidget(makeHint("Changes apply the next time an NES game starts."), 1);
        auto* nesRemap = new QPushButton("NES BUTTON REMAPPING…");
        nesRemap->setObjectName("secondary");
        nesRow->addWidget(nesRemap);
        connect(nesRemap, &QPushButton::clicked, this, [this] { editControllerMapping(QStringLiteral("NES")); });
        nesCard->addLayout(nesRow);

        auto* snesCard = makeCard(controlsPage, "SNES CONTROLLER",
            "Standard SDL gamepad buttons and hold-to-fast-forward trigger (R2 by default).");
        auto* snesRow = new QHBoxLayout;
        snesRow->setSpacing(12);
        snesRow->addWidget(makeHint("Applies to SNES native builds on the next game launch."), 1);
        auto* snesRemap = new QPushButton("SNES BUTTON REMAPPING…");
        snesRemap->setObjectName("secondary");
        snesRow->addWidget(snesRemap);
        connect(snesRemap, &QPushButton::clicked, this, [this] { editControllerMapping(QStringLiteral("SNES")); });
        snesCard->addLayout(snesRow);

        auto* bgInputCard = makeCard(controlsPage, "BACKGROUND CONTROLLER INPUT",
            "Control whether gamepads keep working while the launcher run panel or another window is focused.");
        auto* allowBgInputCheck = new QCheckBox("Allow controller input while the game window is unfocused");
        allowBgInputCheck->setChecked(allowBackgroundControllerInput_);
        allowBgInputCheck->setStyleSheet("font-weight:600;");
        bgInputCard->addWidget(allowBgInputCheck);
        bgInputCard->addWidget(makeHint("Uncheck so gamepads only respond when the game window itself has focus. Applies to the next launched game across NES, SNES, and Genesis."));
        controlsPage->addStretch();

        // ── 5. Games ──────────────────────────────────────────────────────────
        auto* gamesPage = makePage();

        auto* gamesCard = makeCard(gamesPage, "GAME-SPECIFIC SETTINGS",
            "Every rule that applies to one title lives here. Select a game, then open its options.");
        auto* gamesList = new QListWidget;
        gamesList->setObjectName("gameList");
        gamesList->setMinimumHeight(280);
        for (const auto& game : games_) {
            auto* item = new QListWidgetItem(
                QString("%1  ·  %2  ·  %3%").arg(qs(game.title), qs(game.console)).arg(game.selectionWeight));
            item->setData(Qt::UserRole, qs(game.id));
            gamesList->addItem(item);
        }
        if (games_.empty()) {
            auto* item = new QListWidgetItem("No games imported yet. Import a ROM in the launcher first.");
            item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
            gamesList->addItem(item);
        }
        gamesCard->addWidget(gamesList);
        auto* gameActions = new QHBoxLayout;
        gameActions->setSpacing(10);
        auto* editGameBtn = new QPushButton("GAME OPTIONS…");
        editGameBtn->setObjectName("secondary");
        auto* gameHintLabel = makeHint("Double-click a title for the same options.");
        gameActions->addWidget(editGameBtn);
        gameActions->addWidget(gameHintLabel, 1);
        gamesCard->addLayout(gameActions);
        auto editSelectedGame = [this, gamesList] {
            auto* item = gamesList->currentItem();
            if (!item) return;
            const QString id = item->data(Qt::UserRole).toString();
            if (!id.isEmpty()) openGameOptionsDialog(ss(id));
        };
        connect(editGameBtn, &QPushButton::clicked, this, editSelectedGame);
        connect(gamesList, &QListWidget::itemDoubleClicked, this, [this, gamesList](QListWidgetItem*) {
            auto* item = gamesList->currentItem();
            if (!item) return;
            const QString id = item->data(Qt::UserRole).toString();
            if (!id.isEmpty()) openGameOptionsDialog(ss(id));
        });
        gamesCard->addWidget(makeHint(
            "Tetris time/line goals, Super Bomberman 3 substage rules, Dr. Mario pill speed and selection weight are stored per title. "
            "All other titles use the run rules on this page."));
        gamesPage->addStretch();

        // ── 6. Twitch ─────────────────────────────────────────────────────────
        auto* twitchPage = makePage();

        auto* twitchCard = makeCard(twitchPage, "VIEWER REWARDS",
            "Sell viewer interactions for Channel Points, Bits, or both. Every effect is configured separately.");
        auto* twitchForm = new QFormLayout;
        twitchForm->setSpacing(10);
        auto* twitchClientId = new QLineEdit(QSettings().value("twitch/clientId").toString());
        twitchClientId->setPlaceholderText("Twitch Developer Application Client ID");
        styleInput(twitchClientId);
        twitchForm->addRow("Client ID", twitchClientId);
        twitchCard->addLayout(twitchForm);

        /* One row per catalogue entry, built from the table so a new effect
         * appears here without touching this file. Each row carries its own
         * enable switch, price, currency and (where the effect has one)
         * duration -- the task's requirement that costs, durations and toggles
         * are per effect, not global. */
        auto* rewardGrid = new QGridLayout;
        rewardGrid->setHorizontalSpacing(10);
        rewardGrid->setVerticalSpacing(8);
        const QStringList headers{QStringLiteral("Reward name"), QStringLiteral("On"),
                                  QStringLiteral("Price"), QStringLiteral("Currency"),
                                  QStringLiteral("Duration")};
        for (qsizetype col = 0; col < headers.size(); ++col) {
            auto* label = new QLabel(headers.at(col));
            label->setStyleSheet("color:#8b93a1;font-size:10px;font-weight:700;letter-spacing:0.08em;");
            rewardGrid->addWidget(label, 0, col);
        }

        struct RewardRow {
            QLineEdit* title = nullptr;
            QCheckBox* enabled = nullptr;
            QSpinBox* cost = nullptr;
            QComboBox* currency = nullptr;
            QSpinBox* duration = nullptr;
        };
        QHash<QString, RewardRow> rewardRows;

        int row = 1;
        for (const auto& effect : rr::viewerEffects()) {
            RewardRow widgets;
            QSettings settings;
            const QString enabledKey = QStringLiteral("twitch/%1.enabled").arg(effect.action);
            const QString currencyKey = QStringLiteral("twitch/%1.currency").arg(effect.action);
            const QString durationKey = QStringLiteral("twitch/%1.duration").arg(effect.action);
            const QString titleKey = QStringLiteral("twitch/%1.title").arg(effect.action);

            /* The reward name is the streamer's. Twitch caps a custom reward
             * title at 45 characters, so the field refuses more rather than
             * letting the reward creation fail later with a 400. */
            widgets.title = new QLineEdit(settings.value(titleKey, effect.title).toString());
            widgets.title->setMaxLength(45);
            widgets.title->setToolTip(effect.summary);
            widgets.title->setPlaceholderText(effect.title);
            styleInput(widgets.title);

            widgets.enabled = new QCheckBox;
            widgets.enabled->setChecked(settings.value(enabledKey, effect.defaultEnabled).toBool());

            widgets.cost = new WheelSafeSpinBox;
            widgets.cost->setRange(effect.minCost, effect.maxCost);
            widgets.cost->setValue(std::clamp(settings.value(QStringLiteral("twitch/%1").arg(effect.settingsKey),
                                                            effect.defaultCost).toInt(),
                                              effect.minCost, effect.maxCost));
            styleInput(widgets.cost);

            widgets.currency = new QComboBox;
            widgets.currency->addItem("Channel Points", 0);
            /* Bits are only offered for effects the cheer grammar can name. */
            if (effect.supportsBits) widgets.currency->addItem("Bits", 1);
            const int savedCurrency = settings.value(currencyKey, 0).toInt();
            widgets.currency->setCurrentIndex(std::max(0, widgets.currency->findData(savedCurrency)));
            styleInput(widgets.currency);
            /* A duration is meaningless for a one-shot effect; disable rather
             * than hide, so the row keeps its shape. The streamer sets how long
             * an effect lasts, and a viewer cannot change it: no reward prompts
             * for a number. */
            widgets.duration = new WheelSafeSpinBox;
            widgets.duration->setRange(std::max(0, effect.minDuration),
                                       std::max(0, effect.maxDuration));
            widgets.duration->setValue(std::clamp(settings.value(durationKey, effect.defaultDuration).toInt(),
                                                  effect.minDuration, effect.maxDuration));
            widgets.duration->setSuffix(" s");
            widgets.duration->setEnabled(effect.maxDuration > 0);
            widgets.duration->setToolTip(effect.maxDuration > 0
                ? QStringLiteral("How long the effect lasts. Viewers cannot choose this.")
                : QStringLiteral("This effect has no duration."));
            styleInput(widgets.duration);

            /* The price suffix follows the currency, so "1200 pts" never sits
             * next to a currency dropdown set to Bits. The suffix lives on the
             * spin box; the combo box only chooses it. Capture non-const
             * pointers because setSuffix is non-const. */
            QSpinBox* const costBox = widgets.cost;
            auto syncSuffix = [costBox, currency = widgets.currency] {
                costBox->setSuffix(currency->currentData().toInt() == 1 ? QStringLiteral(" bits")
                                                                       : QStringLiteral(" pts"));
            };
            syncSuffix();
            QObject::connect(widgets.currency, &QComboBox::currentIndexChanged,
                             widgets.currency, [syncSuffix](int) { syncSuffix(); });

            rewardGrid->addWidget(widgets.title, row, 0);
            rewardGrid->addWidget(widgets.enabled, row, 1);
            rewardGrid->addWidget(widgets.cost, row, 2);
            rewardGrid->addWidget(widgets.currency, row, 3);
            rewardGrid->addWidget(widgets.duration, row, 4);
            rewardRows.insert(effect.action, widgets);
            ++row;
        }
        twitchCard->addLayout(rewardGrid);
        twitchCard->addWidget(makeHint(
            "Bits purchases work by cheering the effect name, e.g. \"Cheer500 pixelate\". "
            "A cheer below the effect's price applies nothing. Channel Points refund automatically "
            "when an effect cannot run. Durations are set here and are the same for every viewer."));
        twitchCard->addWidget(makeHint("Redirect URL: http://localhost:43870/twitch-auth/ · OAuth tokens stay in memory only."));

        auto* twitchActions = new QHBoxLayout;
        twitchActions->setSpacing(10);
        auto* twitchConnect = new QPushButton("CONNECT & CREATE REWARDS");
        auto* twitchDisconnect = new QPushButton("DISCONNECT");
        twitchConnect->setObjectName("secondary");
        twitchDisconnect->setObjectName("secondary");
        auto* twitchStatusLabel = new QLabel(twitchStatus_);
        twitchStatusLabel->setWordWrap(true);
        twitchStatusLabel->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:600;");
        twitchActions->addWidget(twitchConnect);
        twitchActions->addWidget(twitchDisconnect);
        twitchActions->addWidget(twitchStatusLabel, 1);
        twitchCard->addLayout(twitchActions);

        auto* overlayCard = makeCard(twitchPage, "OBS BROWSER SOURCE OVERLAY",
            "Localhost-only alert overlay for live Twitch redemptions.");
        auto* overlayRow = new QHBoxLayout;
        overlayRow->setSpacing(10);
        auto* overlayUrl = new QLineEdit(twitchIntegration_.overlayUrl());
        overlayUrl->setReadOnly(true);
        styleInput(overlayUrl);
        auto* copyOverlay = new QPushButton("COPY OBS URL");
        copyOverlay->setObjectName("secondary");
        overlayRow->addWidget(overlayUrl, 1);
        overlayRow->addWidget(copyOverlay);
        overlayCard->addLayout(overlayRow);
        twitchPage->addStretch();

        connect(&twitchIntegration_, &TwitchIntegration::statusChanged, twitchStatusLabel, &QLabel::setText);
        connect(twitchConnect, &QPushButton::clicked, this,
            [this, twitchClientId, rewardRows, twitchStatusLabel] {
            QSettings settings;
            settings.setValue("twitch/clientId", twitchClientId->text().trimmed());
            QHash<QString, int> costs;
            QSet<QString> enabled, bitsActions;
            QHash<QString, QString> titles;
            for (auto it = rewardRows.cbegin(); it != rewardRows.cend(); ++it) {
                const auto* effect = rr::findViewerEffect(it.key());
                if (!effect) continue;
                settings.setValue(QStringLiteral("twitch/%1").arg(effect->settingsKey), it.value().cost->value());
                settings.setValue(QStringLiteral("twitch/%1.enabled").arg(it.key()), it.value().enabled->isChecked());
                settings.setValue(QStringLiteral("twitch/%1.currency").arg(it.key()),
                                  it.value().currency->currentData());
                settings.setValue(QStringLiteral("twitch/%1.duration").arg(it.key()), it.value().duration->value());
                settings.setValue(QStringLiteral("twitch/%1.title").arg(it.key()),
                                  it.value().title->text().trimmed());
                costs.insert(it.key(), it.value().cost->value());
                titles.insert(it.key(), it.value().title->text().trimmed());
                if (it.value().enabled->isChecked()) enabled.insert(it.key());
                if (it.value().currency->currentData().toInt() == 1) bitsActions.insert(it.key());
            }
            settings.sync();
            twitchIntegration_.connectAccount(twitchClientId->text(), costs, enabled, bitsActions, titles);
            twitchStatusLabel->setText(twitchIntegration_.status());
        });
        connect(twitchDisconnect, &QPushButton::clicked, this, [this, twitchStatusLabel] {
            twitchIntegration_.disconnectAccount();
            twitchStatusLabel->setText(twitchIntegration_.status());
        });
        connect(copyOverlay, &QPushButton::clicked, this, [this] {
            QApplication::clipboard()->setText(twitchIntegration_.overlayUrl());
            statusBar()->showMessage("OBS overlay URL copied.", 4000);
        });

        // ── 7. Library & Advanced ─────────────────────────────────────────────
        auto* libraryPage = makePage();

        auto* catalogCard = makeCard(libraryPage, "CARTRIDGE LIBRARY",
            "Control how unimported catalog entries appear in your library table.");
        auto* hideMissingCheck = new QCheckBox("Hide supported games whose ROMs are not installed");
        hideMissingCheck->setChecked(hideMissingGames_);
        catalogCard->addWidget(hideMissingCheck);
        catalogCard->addWidget(makeHint("When unchecked, unavailable catalog games appear greyed out until you add the matching ROM."));

        auto* diagCard = makeCard(libraryPage, "DIAGNOSTICS & LOGS",
            "Inspect launcher, build, and native host logs in per-user application data.");
        auto* diagRow = new QHBoxLayout;
        diagRow->setSpacing(12);
        diagRow->addWidget(makeHint("One log file per launch is retained automatically (newest ten)."), 1);
        auto* openLogs = new QPushButton("OPEN LOG FOLDER");
        openLogs->setObjectName("secondary");
        openLogs->setToolTip("Open Retro Roulette's per-user application data folder, where one log file per launch is kept (newest ten).");
        diagRow->addWidget(openLogs);
        connect(openLogs, &QPushButton::clicked, this, [this] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(appDataRoot()));
        });
        diagCard->addLayout(diagRow);
        auto* performanceCheck = new QCheckBox("Write [performance] timing lines to the support log");
        performanceCheck->setChecked(QSettings().value("diagnostics/performanceLog", true).toBool());
        performanceCheck->setToolTip("Logs startup, library-table and patch-description timings. "
                                     "Turn off for a quieter support log once the launcher is running well.");
        diagCard->addWidget(performanceCheck);

        auto* expCard = makeCard(libraryPage, "NATIVE BUILD QUEUE",
            "Control native build concurrency; auto-advance now lives on the front page.", true);
        auto* buildModeRow = new QHBoxLayout;
        buildModeRow->setSpacing(12);
        auto* maxBuildsSpin = new WheelSafeSpinBox;
        maxBuildsSpin->setRange(1, kMaxSimultaneousBuilds);
        maxBuildsSpin->setValue(std::clamp(maxSimultaneousBuilds_, 1, kMaxSimultaneousBuilds));
        maxBuildsSpin->setToolTip("Maximum native builds allowed to run simultaneously (1 to 8). Higher values use considerably more CPU and RAM.");
        styleCompactNumber(maxBuildsSpin, 72, 11);
        buildModeRow->addWidget(new QLabel("Simultaneous native builds (1–8)"), 1);
        buildModeRow->addWidget(maxBuildsSpin);
        expCard->addLayout(buildModeRow);
        expCard->addWidget(makeHint("Applies to single builds, UPDATE OUTDATED, and BUILD ALL. Simultaneous builds use more CPU and memory."));
        libraryPage->addStretch();

        connect(nav, &QListWidget::currentRowChanged, stack, &QStackedWidget::setCurrentIndex);
        nav->setCurrentRow(0);

        // ── Footer ────────────────────────────────────────────────────────────
        auto* footer = new QFrame;
        footer->setStyleSheet("QFrame{background:#182436;border-top:1px solid #283a50;}");
        auto* footerLayout = new QHBoxLayout(footer);
        footerLayout->setContentsMargins(20, 12, 20, 12);
        footerLayout->setSpacing(10);
        footerLayout->addWidget(makeHint("Saved settings apply to new runs and the next launched game."), 1);
        auto* cancelButton = new QPushButton("CANCEL");
        cancelButton->setObjectName("secondary");
        auto* saveButton = new QPushButton("SAVE SETTINGS");
        saveButton->setObjectName("primary");
        saveButton->setMinimumWidth(148);
        footerLayout->addWidget(cancelButton);
        footerLayout->addWidget(saveButton);
        connect(cancelButton, &QPushButton::clicked, &dialog, &QDialog::reject);
        connect(saveButton, &QPushButton::clicked, &dialog, &QDialog::accept);
        root->addWidget(footer);

        if (dialog.exec() != QDialog::Accepted) return;

        softcoreEnabled_ = softcoreCheck->isChecked();
        runMode_ = softcoreEnabled_ ? RunMode::SoftcoreMedals : RunMode::ClassicHearts;
        survivalMinutes_ = targetSpin->value();
        rampStyle_ = rampControl->currentData().toInt();
        cueVolumePercent_ = volumeSlider->value();
        windowSizePreset_ = windowSize->currentData().toInt();
        const auto previousPosMode = configuredWindowPositionMemory();
        const int newPosModeInt = windowPositionMemory->currentData().toInt();
        const auto newPosMode = static_cast<WindowPositionMemory>(std::clamp(newPosModeInt, 0, 2));
        unanimousGameWindowTitle_ = unanimousWindowTitle->isChecked();
        runPanelOnTop_ = alwaysOnTop->isChecked();
        neverOnTop_ = neverOnTop->isChecked();
        /* Immediately, so the answer to "is the panel on top?" is observable now
         * rather than at the next launch. */
        if (activeRun_) activeRun_->setOnTop(configuredAnyWindowOnTop());
        allowBackgroundControllerInput_ = allowBgInputCheck->isChecked();
        maxSimultaneousBuilds_ = std::clamp(maxBuildsSpin->value(), 1, kMaxSimultaneousBuilds);
        hideMissingGames_ = hideMissingCheck->isChecked();
        QSettings settings;
        settings.setValue("softcore/enabled", softcoreEnabled_);
        settings.setValue("survivalMinutes", survivalMinutes_);
        settings.setValue("rampStyle", rampStyle_);
        /* Per-effect costs, currencies, durations and toggles are written by the
         * "connect" handler, which owns those widgets. Only the client id is
         * global enough to save here. */
        settings.setValue("twitch/clientId", twitchClientId->text().trimmed());
        settings.setValue("audio/globalVolume", cueVolumePercent_);
        settings.setValue("audio/cueVolume", cueVolumePercent_);
        settings.setValue("audio/autoNormalize", autoNormalizeCheck->isChecked());
        settings.setValue("audio/masterMuted", muteCheck->isChecked());
        if (activeRun_) activeRun_->syncAudioControllerFromSettings();
        settings.setValue("ui/startCompactRun", startCompactCheck->isChecked());
        settings.setValue("ui/runPanelOpacity", std::clamp(opacitySlider->value(), 60, 100));
        settings.setValue("ui/confirmQuitDuringRun", confirmQuitCheck->isChecked());
        settings.setValue("history/record", recordHistoryCheck->isChecked());
        settings.setValue("diagnostics/performanceLog", performanceCheck->isChecked());
        if (activeRun_) activeRun_->setWindowOpacity(std::clamp(opacitySlider->value(), 60, 100) / 100.0);
        settings.setValue("graphics/windowSize", windowSizePreset_);
        settings.setValue("graphics/windowPositionMemory", static_cast<int>(newPosMode));
        settings.setValue("graphics/unanimousGameWindowTitle", unanimousGameWindowTitle_);
        settings.setValue("graphics/runPanelOnTop", runPanelOnTop_);
        settings.setValue("graphics/neverOnTop", neverOnTop_);
        settings.setValue("controller/allowBackgroundInput", allowBackgroundControllerInput_);
        settings.setValue("library/nativeBuildEnabled", true);
        settings.setValue("library/maxSimultaneousBuilds", maxSimultaneousBuilds_);
        settings.setValue("library/hideMissingGames", hideMissingGames_);
        if (compileManager_) {
            compileManager_->setMaxSimultaneous(maxSimultaneousBuilds_);
        }
        pumpBuildQueue();
        if (newPosMode == WindowPositionMemory::Off) {
            clearRememberedWindowPositions(true);
        } else if (newPosMode == WindowPositionMemory::SessionOnly && previousPosMode == WindowPositionMemory::Persistent) {
            if (!isMaximized() && !isMinimized()) windowPlacementStore().mainPos = pos();
            if (activeRun_ && !activeRun_->isMinimized() && !activeRun_->isMaximized()) {
                windowPlacementStore().runPos = activeRun_->pos();
            }
        } else if (newPosMode == WindowPositionMemory::Persistent) {
            if (!isMaximized() && !isMinimized()) {
                saveRememberedWindowPos("mainPos", windowPlacementStore().mainPos, pos());
            }
            if (activeRun_ && !activeRun_->isMinimized() && !activeRun_->isMaximized()) {
                saveRememberedWindowPos("runPos", windowPlacementStore().runPos, activeRun_->pos());
            }
        }
        settings.sync();
        updateRunSummaryUi();
        if (table_) {
            table_->setColumnHidden(GameColumnMedal, !softcoreEnabled_);
            refreshTable();
        }
        applyWindowPreset();
        saveLibrary();
    }
    void loadLibrary() {
        QElapsedTimer loadTimer;
        loadTimer.start();
        qint64 hashedBytes = 0;
        QSettings settings;
        goal_ = settings.value("goal", 30).toInt();
        lives_ = settings.value("lives", 3).toInt();
        rampStyle_ = std::clamp(settings.value("rampStyle", static_cast<int>(rr::RampStyle::Steady)).toInt(), 0, 3);
        softcoreEnabled_ = settings.value("softcore/enabled", settings.value("runMode", 0).toInt() == 1).toBool();
        runMode_ = softcoreEnabled_ ? RunMode::SoftcoreMedals : RunMode::ClassicHearts;
        survivalMinutes_ = std::clamp(settings.value("survivalMinutes", 5).toInt(), 1, 180);
        cueVolumePercent_ = configuredCueVolumePercent();
        windowSizePreset_ = std::clamp(settings.value("graphics/windowSize", 0).toInt(), 0, 2);
        unanimousGameWindowTitle_ = settings.value("graphics/unanimousGameWindowTitle", false).toBool();
        runPanelOnTop_ = settings.value("graphics/runPanelOnTop", true).toBool();
        neverOnTop_ = settings.value("graphics/neverOnTop", false).toBool();
        allowBackgroundControllerInput_ = settings.value("controller/allowBackgroundInput", true).toBool();
        if (settings.contains("library/maxSimultaneousBuilds")) {
            maxSimultaneousBuilds_ = std::clamp(settings.value("library/maxSimultaneousBuilds", 1).toInt(), 1, kMaxSimultaneousBuilds);
        } else {
            maxSimultaneousBuilds_ = settings.value("library/nativeBuildMode", 0).toInt() == 1 ? 2 : 1;
        }
        hideMissingGames_ = settings.value("library/hideMissingGames", false).toBool();
        // Invincibility, rewind, and save-state unlocks are session-only and must
        // never persist across launches. Purge any legacy QSettings keys on startup.
        settings.remove("rewind/enabled");
        settings.remove("rewind/secretMenuDefaultOffMigrated");
        settings.remove("cheats/invincibilityEnabled");
        settings.remove("cheats/invincibilityCustomized");
        settings.remove("cheats/invincibilityGames");
        rewindUnlocked_ = false;
        savestatesUnlocked_ = false;
        invincibilityEnabled_ = false;
        invincibilityCustomized_ = false;
        invincibilityGames_.clear();
        const bool legacyWeightsWereEnabled = settings.value("library/weightsEnabled", false).toBool();
        const auto entries = settings.value("library").toList();
        /* Verifying the library is tens of megabytes of SHA-1/SHA-256/CRC work
         * before the window can appear. The cartridges are independent files,
         * so hash them across the thread pool instead of one after another. */
        QStringList libraryPaths;
        libraryPaths.reserve(entries.size());
        for (const auto& entry : entries)
            libraryPaths << entry.toMap().value("rom").toString();
        QList<std::optional<RomHashes>> libraryHashes;
        if (!libraryPaths.isEmpty()) {
            QFuture<std::optional<RomHashes>> hashing =
                QtConcurrent::mapped(libraryPaths, [](const QString& path) { return hashRomFile(path); });
            hashing.waitForFinished();
            libraryHashes = hashing.results();
        }
        for (int entryIndex = 0; entryIndex < entries.size(); ++entryIndex) {
            const auto map = entries.at(entryIndex).toMap();
            const QString romPath = libraryPaths.value(entryIndex);
            if (entryIndex >= libraryHashes.size()) continue;
            const std::optional<RomHashes>& hashes = libraryHashes.at(entryIndex);
            if (!hashes) continue;
            hashedBytes += static_cast<qint64>(hashes->bytes);
            const auto* catalog = rr::findSupportedRom(hashes->bytes, ss(hashes->sha1), hashes->crc32);
            const QString id = hashes->sha256.left(16);
            if (!catalog || map.value("id").toString() != id) continue;
            rr::Game game;
            game.id = ss(id);
            game.title = catalog->gameTitle;
            game.console = catalog->console;
            game.difficulty = catalog->difficulty;
            game.publisher = catalog->publisher;
            game.series = catalog->series;
            game.releaseYear = catalog->releaseYear;
            game.genres = catalog->genres;
            game.selectionWeight = legacyWeightsWereEnabled
                ? std::clamp(map.value("weight", 100).toInt(), 0, 500) : 100;
            game.romPath = ss(romPath);
            game.romSha1 = ss(hashes->sha1);
            game.buildFlavor = ss(map.value("buildFlavor", QStringLiteral("legacy")).toString());
            game.buildStamp = ss(map.value("buildStamp").toString());
            game.buildPatchIdentities = ss(map.value("buildPatchIdentities").toString());
            game.buildVersion = ss(map.value("buildVersion").toString());
            // Keep previously built executables so outdated builds surface as
            // UPDATE in the library instead of losing track of existing binaries.
            game.executablePath = ss(map.value("native").toString());
            games_.push_back(game);
            useSelection_[game.id] = map.value("use", true).toBool();
        }
        std::sort(games_.begin(), games_.end(), [](const rr::Game& a, const rr::Game& b) { return a.title < b.title; });
        /* Startup cost is dominated by verifying every imported cartridge, so
         * report it: a number in the support log turns "the launcher feels
         * slow" into something that can be compared across machines. */
        if (performanceDiagnosticsEnabled()) {
            writeDiagnosticMessage(
                QString("Library loaded: %1 game(s), %2 byte(s) hashed, %3 ms")
                    .arg(games_.size())
                    .arg(hashedBytes)
                    .arg(loadTimer.elapsed()),
                "performance");
        }
    }
    void saveLibrary() {
        if (librarySaveTimer_ && librarySaveTimer_->isActive()) librarySaveTimer_->stop();
        QVariantList entries;
        for (const auto& game : games_) {
            QVariantMap map;
            map.insert("id", qs(game.id)); map.insert("title", qs(game.title));
            map.insert("console", qs(game.console)); map.insert("difficulty", game.difficulty);
            map.insert("weight", game.selectionWeight);
            const auto selected = useSelection_.find(game.id);
            map.insert("use", selected == useSelection_.end() || selected->second);
            map.insert("rom", qs(game.romPath)); map.insert("native", qs(game.executablePath));
            map.insert("buildFlavor", qs(game.buildFlavor));
            map.insert("buildStamp", qs(game.buildStamp));
            map.insert("buildPatchIdentities", qs(game.buildPatchIdentities));
            map.insert("buildVersion", qs(game.buildVersion));
            entries.push_back(map);
        }
        QSettings settings;
        settings.setValue("library", entries);
        settings.setValue("goal", goalSpin_->value());
        settings.setValue("lives", livesSpin_->value());
        settings.setValue("rampStyle", rampStyle_);
        settings.setValue("softcore/enabled", softcoreEnabled_);
        settings.setValue("survivalMinutes", survivalMinutes_);
        settings.setValue("audio/globalVolume", cueVolumePercent_);
        settings.setValue("audio/cueVolume", cueVolumePercent_);
        settings.setValue("graphics/windowSize", windowSizePreset_);
        settings.setValue("graphics/runPanelOnTop", runPanelOnTop_);
        settings.setValue("graphics/neverOnTop", neverOnTop_);
        settings.setValue("controller/allowBackgroundInput", allowBackgroundControllerInput_);
        settings.setValue("library/nativeBuildEnabled", true); // Retain compatibility with older settings.
        settings.setValue("library/maxSimultaneousBuilds", maxSimultaneousBuilds_);
        settings.setValue("library/weightsEnabled", true); // Legacy migration marker: weights are always honored now.
        settings.setValue("library/hideMissingGames", hideMissingGames_);
        settings.sync();
    }
    /* A spin box emits valueChanged for every tick while the user drags it, and
     * each tick used to rewrite and sync the whole library. Coalesce those
     * writes; the in-memory state (and therefore the UI) is updated at once. */
    void scheduleLibrarySave() {
        if (!librarySaveTimer_) {
            librarySaveTimer_ = new QTimer(this);
            librarySaveTimer_->setSingleShot(true);
            librarySaveTimer_->setInterval(400);
            connect(librarySaveTimer_, &QTimer::timeout, this, [this] { saveLibrary(); });
        }
        librarySaveTimer_->start();
    }
    void buildUi() {
        auto* page = new QWidget;
        page->setObjectName("page");
        auto* outer = new QVBoxLayout(page);
        outer->setContentsMargins(18, 14, 18, 14);
        outer->setSpacing(12);

        // Top Header Bar
        auto* top = new QHBoxLayout;
        top->setSpacing(12);
        auto* brand = new QLabel("<span style='color:#12180f;background:#c5f36b;padding:5px 8px;font-weight:900'>RR</span> &nbsp; RETRO<span style='color:#c5f36b'>ROULETTE</span>");
        brand->setTextFormat(Qt::RichText);
        brand->setStyleSheet("font-size:17px;font-weight:800;letter-spacing:1.6px;");
        auto* versionBadge = new QLabel(QStringLiteral("v") + QStringLiteral(RR_VERSION));
        versionBadge->setStyleSheet("background:#1a2738;color:#9eb0c4;border:1px solid #2c3e54;padding:3px 8px;font:11px monospace;");
        versionBadge->setToolTip("Retro Roulette launcher version");
        versionBadge_ = versionBadge;
        versionBadge_->installEventFilter(this);
        runnerVersionLabel_ = new QLabel(requiredRunnerSummaryText());
        runnerVersionLabel_->setStyleSheet("background:#1a2738;color:#c5f36b;border:1px solid #2c3e54;padding:3px 8px;font:11px monospace;");
        runnerVersionLabel_->setToolTip("Current native runner build versions required by this launcher. Games built with an older version show UPDATE.");
        top->addWidget(brand);
        top->addWidget(versionBadge);
        top->addWidget(runnerVersionLabel_);
        top->addStretch(1);

        modePillLabel_ = new QLabel;
        modePillLabel_->setAlignment(Qt::AlignCenter);
        modePillLabel_->setCursor(Qt::PointingHandCursor);
        modePillLabel_->setToolTip("Click to configure Run Mode, Ramp Style, Rewind, or Settings.");
        modePillLabel_->setStyleSheet("QLabel{background:#192638;color:#c5f36b;border:1px solid #30475e;padding:6px 14px;font-size:11px;font-weight:800;letter-spacing:1px;} QLabel:hover{border-color:#c5f36b;background:#203044;}");
        modePillLabel_->installEventFilter(this);
        top->addWidget(modePillLabel_);
        top->addStretch(1);

        auto* historyBtn = new QPushButton("History & Stats");
        historyBtn->setObjectName("secondary");
        historyBtn->setCursor(Qt::PointingHandCursor);
        historyBtn->setToolTip("Inspect past runs, stage splits, personal bests, and per-game mastery.");
        historyBtn->setStyleSheet("QPushButton{background:#223346;color:#dfe7ef;border:1px solid #334a62;border-radius:0;padding:7px 14px;font-size:12px;font-weight:700;min-height:34px;} QPushButton:hover{background:#2d4259;color:#c5f36b;}");
        auto* soundboardBtn = new QPushButton("Soundboard");
        soundboardBtn->setObjectName("secondary");
        soundboardBtn->setCursor(Qt::PointingHandCursor);
        soundboardBtn->setToolTip("Configure level clear, lost heart, and victory sound effects.");
        soundboardBtn->setStyleSheet("QPushButton{background:#223346;color:#dfe7ef;border:1px solid #334a62;border-radius:0;padding:7px 14px;font-size:12px;font-weight:700;min-height:34px;} QPushButton:hover{background:#2d4259;color:#c5f36b;}");
        auto* settingsButton = new QPushButton("Settings");
        settingsButton->setToolTip("General settings");
        settingsButton->setAccessibleName("General settings");
        settingsButton->setCursor(Qt::PointingHandCursor);
        settingsButton->setStyleSheet("QPushButton{background:#c5f36b;color:#12180f;border:0;border-radius:0;padding:7px 16px;font-size:12px;font-weight:800;min-height:34px;} QPushButton:hover{background:#d9ff83;}");
        top->addWidget(historyBtn);
        top->addWidget(soundboardBtn);
        top->addWidget(settingsButton);
        connect(historyBtn, &QPushButton::clicked, this, [this] { openHistoryAndStatsDialog(); });
        connect(soundboardBtn, &QPushButton::clicked, this, [this] { SoundboardDialog dialog(this); dialog.exec(); });
        connect(settingsButton, &QPushButton::clicked, this, [this] { openGeneralSettings(); });
        outer->addLayout(top);

        // Main Two-Column Content
        auto* columns = new QHBoxLayout;
        columns->setSpacing(14);

        // Left: Game Library Card
        auto* library = new QFrame; library->setObjectName("card"); library->setStyleSheet(gameCardStyle());
        auto* left = new QVBoxLayout(library); left->setContentsMargins(14, 14, 14, 14); left->setSpacing(10);

        auto* libraryHead = new QHBoxLayout;
        libraryHead->setSpacing(10);
        auto* libraryText = new QVBoxLayout;
        libraryText->setSpacing(2);
        auto* libraryTitle = new QLabel("GAME LIBRARY");
        libraryTitle->setStyleSheet("font-size:13px;font-weight:800;letter-spacing:1.1px;color:#f4f1e9;");
        librarySummaryLabel_ = new QLabel("Import verified NES or SNES ROMs to build your run pool.");
        librarySummaryLabel_->setStyleSheet("color:#9da8b6;font-size:11px;");
        libraryText->addWidget(libraryTitle);
        libraryText->addWidget(librarySummaryLabel_);
        libraryHead->addLayout(libraryText, 1);

        compileWindowButton_ = new QPushButton("COMPILES");
        compileWindowButton_->setObjectName("secondary");
        compileWindowButton_->setMinimumHeight(36);
        compileWindowButton_->setToolTip("Open the tabbed native compile queue window.");
        connect(compileWindowButton_, &QPushButton::clicked, this, [this] {
            ensureCompileManager()->showAndRaise();
        });
        updateOutdatedButton_ = new QPushButton("UPDATE OUTDATED");
        updateOutdatedButton_->setObjectName("secondary");
        updateOutdatedButton_->setMinimumHeight(36);
        updateOutdatedButton_->setToolTip("Rebuild all installed games whose existing executable has an outdated runner version.");
        connect(updateOutdatedButton_, &QPushButton::clicked, this, [this] { startUpdateOutdated(); });
        buildAllNativeButton_ = new QToolButton;
        buildAllNativeButton_->setObjectName("secondary");
        buildAllNativeButton_->setText("BUILD ALL");
        buildAllNativeButton_->setToolButtonStyle(Qt::ToolButtonTextOnly);
        buildAllNativeButton_->setPopupMode(QToolButton::MenuButtonPopup);
        buildAllNativeButton_->setMinimumHeight(36);
        buildAllNativeButton_->setToolTip("Build or rebuild all installed games, or open the dropdown to build only missing executables.");
        buildAllNativeButton_->setStyleSheet(
            "QToolButton{background:#344960;color:#c5f36b;border:0;padding:8px 26px 8px 14px;font-size:12px;font-weight:700;min-height:36px;}"
            " QToolButton:hover{background:#405c73;}"
            " QToolButton:disabled{color:#6d7d8f;background:#263647;}"
            " QToolButton::menu-button{background:#2b3d52;border-left:1px solid #415973;width:20px;}"
            " QToolButton::menu-button:hover{background:#405c73;}");
        connect(buildAllNativeButton_, &QToolButton::clicked, this, [this] { startBuildAllNative(); });
        auto* buildMenu = new QMenu(buildAllNativeButton_);
        buildAllAction_ = buildMenu->addAction("Build All");
        buildMissingAction_ = buildMenu->addAction("Build Missing");
        buildAllNativeButton_->setMenu(buildMenu);
        connect(buildAllAction_, &QAction::triggered, this, [this] { startBuildAllNative(); });
        connect(buildMissingAction_, &QAction::triggered, this, [this] { startBuildMissingNative(); });
        auto* import = new QToolButton;
        import->setText("＋  ADD ROMS");
        import->setToolButtonStyle(Qt::ToolButtonTextOnly);
        import->setPopupMode(QToolButton::MenuButtonPopup);
        import->setMinimumHeight(36);
        import->setToolTip("Import verified ROM files, scan a folder recursively, or drag-and-drop ROMs onto the window.");
        import->setStyleSheet("QToolButton{background:#c5f36b;color:#12180f;border:0;padding:8px 26px 8px 14px;font-size:12px;font-weight:800;min-height:36px;} QToolButton:hover{background:#d9ff83;} QToolButton::menu-button{background:#b4e25a;border-left:1px solid #96c343;width:20px;} QToolButton::menu-button:hover{background:#d9ff83;}");
        auto* importMenu = new QMenu(import);
        auto* importFilesAct = importMenu->addAction("Select ROM Files…");
        auto* scanFolderAct = importMenu->addAction("Scan Folder Recursively…");
        import->setMenu(importMenu);
        connect(importFilesAct, &QAction::triggered, this, [this] { importRoms(); });
        connect(scanFolderAct, &QAction::triggered, this, [this] { scanRomFolder(); });
        libraryHead->addWidget(compileWindowButton_);
        libraryHead->addWidget(updateOutdatedButton_);
        libraryHead->addWidget(buildAllNativeButton_);
        libraryHead->addWidget(import);
        left->addLayout(libraryHead);

        // Clean Filter Popup + Search & Sort Toolbar
        filterButton_ = new QToolButton;
        filterButton_->setObjectName("secondary");
        filterButton_->setText("FILTERS  ▾");
        filterButton_->setToolButtonStyle(Qt::ToolButtonTextOnly);
        filterButton_->setPopupMode(QToolButton::InstantPopup);
        filterButton_->setMinimumHeight(34);
        filterButton_->setStyleSheet("QToolButton{background:#223346;border:1px solid #354b63;color:#dfe7ef;padding:6px 12px;font-size:11px;font-weight:700;min-height:34px;} QToolButton:hover{background:#2d4259;color:#c5f36b;}");

        auto* filterPanel = new QFrame;
        filterPanel->setObjectName("filterPanel");
        filterPanel->setStyleSheet("QFrame#filterPanel{background:#203044;border:1px solid #354b63;border-radius:0;}");
        auto* filterLayout = new QVBoxLayout(filterPanel);
        filterLayout->setContentsMargins(10, 8, 10, 10);
        filterLayout->setSpacing(6);
        auto* filterHeading = new QHBoxLayout;
        auto* filterTitle = new QLabel("FILTER VIEW · VISIBILITY ONLY");
        filterTitle->setStyleSheet("color:#c5f36b;font:10px sans-serif;font-weight:700;letter-spacing:.6px;");
        filterResultsLabel_ = new QLabel("Showing all games");
        filterResultsLabel_->setStyleSheet("color:#c3ccd8;font-size:10px;");
        auto* clearFilters = new QPushButton("RESET ALL");
        clearFilters->setObjectName("secondary");
        clearFilters->setMinimumHeight(28);
        filterHeading->addWidget(filterTitle);
        filterHeading->addStretch();
        filterHeading->addWidget(filterResultsLabel_);
        filterHeading->addWidget(clearFilters);
        connect(clearFilters, &QPushButton::clicked, this, [this] {
            if (searchInput_) searchInput_->clear();
            const QList<QComboBox*> controls{genreFilter_, consoleFilter_, publisherFilter_, seriesFilter_,
                yearFromFilter_, yearToFilter_, starFilter_, buildFilter_, runPoolFilter_};
            for (auto* control : controls) if (control) control->setCurrentIndex(0);
        });
        filterLayout->addLayout(filterHeading);
        auto* filterGrid = new QGridLayout;
        filterGrid->setContentsMargins(0, 0, 0, 0);
        filterGrid->setHorizontalSpacing(8);
        filterGrid->setVerticalSpacing(6);
        auto addFilter = [this, filterGrid](int row, int column, const QString& label, QComboBox*& combo) {
            auto* cell = new QWidget;
            auto* cellLayout = new QVBoxLayout(cell);
            cellLayout->setContentsMargins(0, 0, 0, 0);
            cellLayout->setSpacing(2);
            auto* caption = new QLabel(label);
            caption->setStyleSheet("color:#aeb9c8;font:9px sans-serif;letter-spacing:.3px;");
            combo = new QComboBox;
            styleInput(combo);
            combo->setMinimumContentsLength(7);
            cellLayout->addWidget(caption);
            cellLayout->addWidget(combo);
            filterGrid->addWidget(cell, row, column);
        };
        addFilter(0, 0, "GENRE", genreFilter_);
        genreFilter_->addItem("Any genre", QString());
        for (const auto& genre : {"Side-scroller", "Platformer", "Beat 'em up", "Metroidvania",
                                   "Action-adventure", "RPG", "Adventure", "Puzzle", "Puzzle-adventure",
                                   "Action", "Arcade", "Maze", "Strategy"}) {
            const QString genreName = QString::fromLatin1(genre);
            genreFilter_->addItem(genreName, genreName);
        }
        addFilter(0, 1, "PUBLISHER", publisherFilter_);
        addFilter(0, 2, "SERIES", seriesFilter_);
        addFilter(0, 3, "NATIVE BUILD", buildFilter_);
        buildFilter_->addItem("Any build", 0);
        buildFilter_->addItem("Ready (Current)", 1);
        buildFilter_->addItem("Needs update", 2);
        buildFilter_->addItem("Needs build", 3);
        buildFilter_->addItem("Not ready", 4);
        addFilter(1, 0, "RELEASE FROM", yearFromFilter_);
        addFilter(1, 1, "RELEASE THROUGH", yearToFilter_);
        addFilter(1, 2, "MINIMUM STARS", starFilter_);
        starFilter_->addItem("Any rating", 0);
        for (int rating = 1; rating <= 5; ++rating) starFilter_->addItem(QString("%1+ stars").arg(rating), rating);
        addFilter(1, 3, "RUN POOL", runPoolFilter_);
        runPoolFilter_->addItem("Any", 0);
        runPoolFilter_->addItem("Selected", 1);
        runPoolFilter_->addItem("Not selected", 2);
        runPoolFilter_->addItem("Weight above 0", 3);
        runPoolFilter_->addItem("Weight is 0", 4);
        for (int column = 0; column < 4; ++column) filterGrid->setColumnStretch(column, 1);
        filterLayout->addLayout(filterGrid);
        filterPanel->setMinimumWidth(580);
        auto* filterMenu = new QMenu(filterButton_);
        auto* filterWidgetAction = new QWidgetAction(filterMenu);
        filterWidgetAction->setDefaultWidget(filterPanel);
        filterMenu->addAction(filterWidgetAction);
        filterButton_->setMenu(filterMenu);

        auto* toolbar = new QFrame;
        toolbar->setObjectName("toolbarPanel");
        toolbar->setStyleSheet("QFrame#toolbarPanel{background:#213145;border:1px solid #2e435b;border-radius:0;}");
        auto* toolbarLayout = new QHBoxLayout(toolbar);
        toolbarLayout->setContentsMargins(8, 6, 8, 6);
        toolbarLayout->setSpacing(8);

        searchInput_ = new QLineEdit;
        searchInput_->setPlaceholderText("Search title, series, publisher, or genre…");
        searchInput_->setClearButtonEnabled(true);
        styleInput(searchInput_);
        searchInput_->setMinimumHeight(34);

        consoleFilter_ = new QComboBox;
        styleInput(consoleFilter_);
        consoleFilter_->setMinimumWidth(115);

        sortByCombo_ = new QComboBox;
        sortByCombo_->addItem("Sort: Title", "title");
        sortByCombo_->addItem("Sort: Console", "console");
        sortByCombo_->addItem("Sort: Year", "year");
        sortByCombo_->addItem("Sort: Stars", "stars");
        sortByCombo_->addItem("Sort: Weight", "weight");
        sortByCombo_->addItem("Sort: Status", "build");
        sortByCombo_->setCurrentIndex(0);
        styleInput(sortByCombo_);

        sortOrderCombo_ = new QComboBox;
        sortOrderCombo_->addItem("A → Z", false);
        sortOrderCombo_->addItem("Z → A", true);
        sortOrderCombo_->setCurrentIndex(0);
        styleInput(sortOrderCombo_);

        toolbarLayout->addWidget(searchInput_, 1);
        toolbarLayout->addWidget(consoleFilter_);
        toolbarLayout->addWidget(filterButton_);
        clearFiltersInlineButton_ = new QPushButton("CLEAR");
        clearFiltersInlineButton_->setObjectName("secondary");
        clearFiltersInlineButton_->setMinimumHeight(34);
        clearFiltersInlineButton_->setToolTip("Clear search text and reset all active filters.");
        clearFiltersInlineButton_->setStyleSheet("QPushButton{background:#2d2431;border:1px solid #6b3c4b;color:#f3a8b8;padding:6px 10px;font-size:10px;font-weight:800;min-height:34px;} QPushButton:hover{background:#402d3b;color:#ffd0da;}");
        clearFiltersInlineButton_->hide();
        connect(clearFiltersInlineButton_, &QPushButton::clicked, this, [this] {
            if (searchInput_) searchInput_->clear();
            if (consoleFilter_) consoleFilter_->setCurrentIndex(0);
            const QList<QComboBox*> controls{genreFilter_, publisherFilter_, seriesFilter_,
                yearFromFilter_, yearToFilter_, starFilter_, buildFilter_, runPoolFilter_};
            for (auto* control : controls) if (control) control->setCurrentIndex(0);
        });
        toolbarLayout->addWidget(clearFiltersInlineButton_);
        presetsButton_ = new QToolButton;
        presetsButton_->setObjectName("secondary");
        presetsButton_->setText("PRESETS  ▾");
        presetsButton_->setToolButtonStyle(Qt::ToolButtonTextOnly);
        presetsButton_->setPopupMode(QToolButton::InstantPopup);
        presetsButton_->setMinimumHeight(34);
        presetsButton_->setToolTip("Apply a built-in or saved run-pool preset.");
        presetsButton_->setStyleSheet("QToolButton{background:#223346;border:1px solid #354b63;color:#dfe7ef;padding:6px 12px;font-size:11px;font-weight:700;min-height:34px;} QToolButton:hover{background:#2d4259;color:#c5f36b;}");
        auto* presetsMenu = new QMenu(presetsButton_);
        connect(presetsMenu, &QMenu::aboutToShow, this, [this, presetsMenu] { populatePresetsMenu(presetsMenu); });
        presetsButton_->setMenu(presetsMenu);
        toolbarLayout->addWidget(presetsButton_);
        toolbarLayout->addWidget(sortByCombo_);
        toolbarLayout->addWidget(sortOrderCombo_);
        left->addWidget(toolbar);

        static const char* const columnTitles[GameColumnCount] = {
            "", "GAME", "STATUS", "WEIGHT", "ACTIONS", "MEDAL", ""};
        table_ = new QTableWidget(0, GameColumnCount);
        auto* useHeader = new UseSelectionHeader(table_);
        table_->setHorizontalHeader(useHeader);
        QStringList headers;
        for (const char* title : columnTitles) headers << QString::fromLatin1(title);
        table_->setHorizontalHeaderLabels(headers);
        table_->setColumnHidden(GameColumnMedal, !softcoreEnabled_);
        selectionHeader_ = useHeader;
        table_->setSortingEnabled(false);
        table_->verticalHeader()->setVisible(false);
        table_->setSelectionMode(QAbstractItemView::NoSelection);
        table_->setShowGrid(false);
        table_->setAlternatingRowColors(false);
        table_->setWordWrap(false);
        auto* header = table_->horizontalHeader();
        header->setSectionResizeMode(GameColumnUse, QHeaderView::Fixed);
        table_->setColumnWidth(GameColumnUse, 44);
        header->setSectionResizeMode(GameColumnName, QHeaderView::Stretch);
        table_->setColumnWidth(GameColumnName, 260);
        header->setSectionResizeMode(GameColumnStatus, QHeaderView::Fixed);
        table_->setColumnWidth(GameColumnStatus, 134);
        header->setSectionResizeMode(GameColumnWeight, QHeaderView::Fixed);
        table_->setColumnWidth(GameColumnWeight, 78);
        header->setSectionResizeMode(GameColumnBuild, QHeaderView::Fixed);
        table_->setColumnWidth(GameColumnBuild, 176);
        header->setSectionResizeMode(GameColumnMedal, QHeaderView::Fixed);
        table_->setColumnWidth(GameColumnMedal, 92);
        header->setSectionResizeMode(GameColumnRemove, QHeaderView::Fixed);
        table_->setColumnWidth(GameColumnRemove, 40);
        header->setMinimumHeight(38);
        table_->setMinimumHeight(260);
        table_->setStyleSheet(
            "QTableWidget{background:#152132;border:1px solid #263950;border-radius:0;color:#e5e3dc;font-size:12px;}"
            "QHeaderView::section{background:#293b52;color:#cdd7e3;border:0;border-bottom:1px solid #3a506b;padding:8px 6px;font:10px sans-serif;font-weight:800;letter-spacing:.7px;}"
            "QTableWidget::item{border:0;border-bottom:1px solid #1f3146;padding:4px 6px;}");
        left->addWidget(table_, 1);
        columns->addWidget(library, 1);

        // Right: Run Setup Sidebar
        auto* setup = new QFrame; setup->setObjectName("card"); setup->setStyleSheet(gameCardStyle());
        setup->setMinimumWidth(295); setup->setMaximumWidth(345);
        auto* right = new QVBoxLayout(setup); right->setContentsMargins(14, 14, 14, 14); right->setSpacing(10);

        auto* setupHeader = new QHBoxLayout;
        auto* setupTitle = new QLabel("RUN SETUP");
        setupTitle->setStyleSheet("font-size:13px;font-weight:800;letter-spacing:1.1px;color:#f4f1e9;");
        setupHeader->addWidget(setupTitle);
        setupHeader->addStretch();
        right->addLayout(setupHeader);

        // Card 1: Course Rules
        auto* rulesCard = new QFrame;
        rulesCard->setStyleSheet("QFrame{background:#1b293b;border:1px solid #2b3f57;border-radius:0;}");
        auto* rulesLayout = new QVBoxLayout(rulesCard);
        rulesLayout->setContentsMargins(12, 10, 12, 10);
        rulesLayout->setSpacing(8);

        softcoreStatusLabel_ = new QLabel;
        softcoreStatusLabel_->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:800;border:0;");
        rulesLayout->addWidget(softcoreStatusLabel_);

        auto* runLimits = new QGridLayout;
        runLimits->setHorizontalSpacing(10);
        runLimits->setVerticalSpacing(4);
        courseGoalLabel_ = new QLabel("LEVELS TO CLEAR");
        courseGoalLabel_->setStyleSheet("color:#9eb0c4;font:9px sans-serif;font-weight:700;letter-spacing:.5px;border:0;");
        goalSpin_ = new WheelSafeSpinBox; goalSpin_->setRange(1, 100); goalSpin_->setValue(goal_);
        goalSpin_->setToolTip("Number of levels in a Classic Hearts course.");
        styleCompactNumber(goalSpin_, 105, 19);
        goalSpin_->setStyleSheet(goalSpin_->styleSheet() + QStringLiteral(" QSpinBox{border:1px solid #c5f36b;}"));

        auto* livesLabel = new QLabel("STARTING HEARTS");
        livesLabel->setStyleSheet("color:#9eb0c4;font:9px sans-serif;font-weight:700;letter-spacing:.5px;border:0;");
        livesSpin_ = new WheelSafeSpinBox; livesSpin_->setRange(1, HeartsWidget::kMaxHearts); livesSpin_->setValue(lives_);
        livesSpin_->setToolTip("Shared hearts for the run, up to twenty.");
        styleCompactNumber(livesSpin_, 105, 19);
        livesSpin_->setStyleSheet(livesSpin_->styleSheet() + QStringLiteral(" QSpinBox{border:1px solid #c5f36b;}"));

        runLimits->addWidget(courseGoalLabel_, 0, 0);
        runLimits->addWidget(livesLabel, 0, 1);
        runLimits->addWidget(goalSpin_, 1, 0);
        runLimits->addWidget(livesSpin_, 1, 1);
        runLimits->setColumnStretch(0, 1);
        runLimits->setColumnStretch(1, 1);
        rulesLayout->addLayout(runLimits);

        auto* rampRow = new QHBoxLayout;
        rampSummaryLabel_ = new QLabel;
        rampSummaryLabel_->setStyleSheet("color:#b9c4d1;font-size:11px;border:0;");
        auto* quickSettings = new QPushButton("Mode & Ramp…");
        quickSettings->setCursor(Qt::PointingHandCursor);
        quickSettings->setStyleSheet("QPushButton{background:transparent;color:#c5f36b;border:0;padding:2px 4px;font-size:11px;font-weight:700;min-height:20px;} QPushButton:hover{text-decoration:underline;}");
        connect(quickSettings, &QPushButton::clicked, this, [this] { openGeneralSettings(); });
        rampRow->addWidget(rampSummaryLabel_, 1);
        rampRow->addWidget(quickSettings);
        rulesLayout->addLayout(rampRow);

        autoAdvanceCheck_ = new QCheckBox("Auto-advance on detected stage clear");
        autoAdvanceCheck_->setChecked(configuredAutoAdvanceEnabled());
        autoAdvanceCheck_->setStyleSheet("color:#dfe7ef;font-size:11px;font-weight:700;border:0;");
        autoAdvanceCheck_->setToolTip(
            "Enabled by default. Uses game-specific RAM signals for supported NES/SNES titles "
            "(Pac-Man, Super Mario Bros., Wario's Woods, Yoshi's Cookie, Dr. Mario, Contra, Castlevania, "
            "Zelda II, Kirby's Adventure, Mega Man 1–6, Mario World, DKC, Yoshi's Island, TMNT IV) "
            "and a large-scene-change detector elsewhere. Uncheck for fully manual advancing.");
        connect(autoAdvanceCheck_, &QCheckBox::toggled, this, [this](bool enabled) {
            QSettings s;
            s.setValue("experimental/autoAdvance", enabled);
            s.setValue("experimental/autoAdvanceDefaultOnMigrated", true);
            if (activeRun_) activeRun_->setAutoAdvanceEnabled(enabled);
        });
        rulesLayout->addWidget(autoAdvanceCheck_);
        right->addWidget(rulesCard);

        // Card 2: Seed & Sharing
        auto* seedCard = new QFrame;
        seedCard->setStyleSheet("QFrame{background:#1b293b;border:1px solid #2b3f57;border-radius:0;}");
        auto* seedLayout = new QVBoxLayout(seedCard);
        seedLayout->setContentsMargins(12, 10, 12, 10);
        seedLayout->setSpacing(8);

        auto* seedLabel = new QLabel("RUN SEED OR SHARE CODE");
        seedLabel->setStyleSheet("color:#9eb0c4;font:9px sans-serif;font-weight:700;letter-spacing:.6px;border:0;");
        auto* seedRow = new QHBoxLayout;
        seedRow->setSpacing(6);
        seedInput_ = new QLineEdit(generatedSeed());
        seedInput_->setPlaceholderText("Seed word or paste RR1-… code");
        styleInput(seedInput_);
        seedInput_->setStyleSheet(seedInput_->styleSheet() + QStringLiteral(" QLineEdit{border:1px solid #c5f36b;font-family:monospace;font-weight:700;}"));
        auto* reroll = new QPushButton(QString::fromUtf8("🎲"));
        reroll->setToolTip("Roll a new random seed (Ctrl+R)");
        reroll->setFixedWidth(40);
        reroll->setStyleSheet("QPushButton{background:#2d4057;border:1px solid #c5f36b;border-radius:0;color:#c5f36b;padding:4px;font-size:16px;min-height:32px;} QPushButton:hover{background:#3a526e;}");
        auto* copySeedBtn = new QPushButton(QString::fromUtf8("📋"));
        copySeedBtn->setToolTip("Copy current seed to clipboard");
        copySeedBtn->setFixedWidth(38);
        copySeedBtn->setStyleSheet("QPushButton{background:#223346;border:1px solid #354b63;border-radius:0;color:#dfe7ef;padding:4px;font-size:14px;min-height:32px;} QPushButton:hover{background:#2d4259;color:#c5f36b;border-color:#c5f36b;}");
        connect(copySeedBtn, &QPushButton::clicked, this, [this] {
            if (!seedInput_) return;
            const QString s = seedInput_->text().trimmed();
            if (s.isEmpty()) return;
            QApplication::clipboard()->setText(s);
            statusBar()->showMessage("Copied seed: " + s, 3000);
        });
        seedRow->addWidget(seedInput_, 1);
        seedRow->addWidget(reroll);
        seedRow->addWidget(copySeedBtn);
        seedLayout->addWidget(seedLabel);
        seedLayout->addLayout(seedRow);

        blindSeedActions_ = new QWidget;
        blindSeedActions_->setStyleSheet("border:0;");
        auto* seedActions = new QVBoxLayout(blindSeedActions_);
        seedActions->setContentsMargins(0, 0, 0, 0);
        seedActions->setSpacing(6);
        auto* seedBtnRow = new QHBoxLayout;
        seedBtnRow->setContentsMargins(0, 0, 0, 0);
        seedBtnRow->setSpacing(6);
        auto* shareSeedBtn = new QPushButton("SHARE SEED…");
        shareSeedBtn->setObjectName("secondary");
        shareSeedBtn->setToolTip("Create a compact copy-paste share code or .rrseed file for friends (supports Blind Mode).");
        auto* loadSeedBtn = new QPushButton("LOAD SEED…");
        loadSeedBtn->setObjectName("secondary");
        loadSeedBtn->setToolTip("Paste a friend's RR1-… share code or open a .rrseed file.");
        seedBtnRow->addWidget(shareSeedBtn, 1);
        seedBtnRow->addWidget(loadSeedBtn, 1);
        auto* previewCourseBtn = new QPushButton("PREVIEW COURSE…");
        previewCourseBtn->setObjectName("secondary");
        previewCourseBtn->setToolTip("Preview the exact seeded stage sequence, targets, and game distribution before starting.");
        seedActions->addLayout(seedBtnRow);
        seedActions->addWidget(previewCourseBtn);
        seedLayout->addWidget(blindSeedActions_);
        right->addWidget(seedCard);

        // Pool Readiness + Primary Launch Controls
        poolStatusLabel_ = new QLabel;
        poolStatusLabel_->setWordWrap(true);
        poolStatusLabel_->setStyleSheet("background:#182536;border-left:3px solid #c5f36b;color:#c5d0dc;padding:8px 10px;font-size:11px;line-height:1.35;");
        right->addWidget(poolStatusLabel_);

        auto* start = new QPushButton("SPIN UP A RUN   ↗");
        start->setObjectName("primary");
        start->setMinimumHeight(48);
        start->setCursor(Qt::PointingHandCursor);
        start->setToolTip("Launch a seeded run with your selected games (Ctrl+Enter).");
        right->addWidget(start);

        resumeButton_ = new QPushButton("RESUME SAVED LEVEL   ↻");
        resumeButton_->setObjectName("secondary");
        resumeButton_->setMinimumHeight(40);
        resumeButton_->setToolTip("Restore the latest automatically saved Classic Hearts level and run settings.");
        right->addWidget(resumeButton_);
        right->addStretch();

        columns->addWidget(setup);
        outer->addLayout(columns, 1);

        setCentralWidget(page);
        setStyleSheet("QMainWindow,#page{background:#101827;color:#f4f1e9;} QPushButton{font-size:12px;font-weight:700;letter-spacing:.4px;min-height:34px;}");
        connect(import, &QToolButton::clicked, this, [this] { importRoms(); });
        connect(reroll, &QPushButton::clicked, this, [this] { seedInput_->setText(generatedSeed()); });
        connect(previewCourseBtn, &QPushButton::clicked, this, [this] { previewCourseDialog(); });
        auto* startShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
        connect(startShortcut, &QShortcut::activated, this, [this] { startRun(); });
        auto* findShortcut = new QShortcut(QKeySequence::Find, this);
        connect(findShortcut, &QShortcut::activated, this, [this] {
            if (searchInput_) {
                searchInput_->setFocus();
                searchInput_->selectAll();
            }
        });
        auto* rerollShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
        connect(rerollShortcut, &QShortcut::activated, this, [this] {
            if (seedInput_) seedInput_->setText(generatedSeed());
        });
        auto* secretInvincibilityShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), this);
        connect(secretInvincibilityShortcut, &QShortcut::activated, this, [this] {
            openSecretInvincibilityDialog();
        });
        connect(seedInput_, &QLineEdit::returnPressed, this, [this] {
            if (rr::looksLikeShareCode(ss(seedInput_->text()))) {
                loadSeedDialog(seedInput_->text().trimmed());
            }
        });
        connect(seedInput_, &QLineEdit::textEdited, this, [this](const QString& text) {
            if (rr::looksLikeShareCode(ss(text))) {
                const QString pasted = text.trimmed();
                seedInput_->setText(generatedSeed());
                loadSeedDialog(pasted);
            }
        });
        connect(shareSeedBtn, &QPushButton::clicked, this, [this] { shareSeedDialog(); });
        connect(loadSeedBtn, &QPushButton::clicked, this, [this] { loadSeedDialog(); });
        connect(start, &QPushButton::clicked, this, [this] { startRun(); });
        connect(resumeButton_, &QPushButton::clicked, this, [this] { resumeRun(); });
        connect(goalSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
            goal_ = value;
            updateRunSummaryUi();
            scheduleLibrarySave();
        });
        connect(livesSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
            lives_ = value;
            updateRunSummaryUi();
            scheduleLibrarySave();
        });
        connect(searchInput_, &QLineEdit::textChanged, this, [this] { applyFilters(); });
        const QList<QComboBox*> filterControls{genreFilter_, consoleFilter_, publisherFilter_, seriesFilter_,
            yearFromFilter_, yearToFilter_, starFilter_, buildFilter_, runPoolFilter_};
        for (auto* control : filterControls)
            connect(control, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { applyFilters(); });
        selectionHeader_->toggleVisibleSelection = [this] {
            setAllGamesSelected(selectionHeader_->selectionState() != Qt::Checked);
        };
        connect(sortByCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { refreshTable(); });
        connect(sortOrderCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { refreshTable(); });
        connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
            if (!item || item->column() != 0) return;
            const std::string id = ss(item->data(Qt::UserRole).toString());
            if (!findGame(id)) return;
            useSelection_[id] = item->checkState() == Qt::Checked;
            scheduleLibrarySave();
            applyFilters();
        });
        connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
            if (column == GameColumnUse || column == GameColumnWeight || column == GameColumnRemove) return;
            const auto* item = table_->item(row, GameColumnUse);
            if (!item) return;
            const std::string id = ss(item->data(Qt::UserRole).toString());
            if (findGame(id)) openGameOptionsDialog(id);
        });
        table_->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(table_, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
            const int row = table_->rowAt(pos.y());
            if (row < 0) return;
            auto* item = table_->item(row, GameColumnUse);
            if (!item) return;
            const std::string id = ss(item->data(Qt::UserRole).toString());
            const auto* game = findGame(id);
            if (!game) return;
            const bool hasExec = !game->executablePath.empty() && QFileInfo::exists(qs(game->executablePath));
            const bool built = nativeBuildIsCurrent(*game) && hasExec;
            const bool selected = useSelection_.find(id) == useSelection_.end() || useSelection_.at(id);

            QMenu menu(table_);
            auto* togglePoolAct = menu.addAction(selected ? QStringLiteral("Exclude from Run Pool")
                                                          : QStringLiteral("Include in Run Pool"));
            connect(togglePoolAct, &QAction::triggered, this, [this, id, selected] {
                useSelection_[id] = !selected;
                saveLibrary();
                refreshTable();
            });
            auto* practiceAct = menu.addAction(QStringLiteral("Practice This Game (1 Stage)"));
            practiceAct->setEnabled(built);
            connect(practiceAct, &QAction::triggered, this, [this, id] { practiceGame(id); });
            menu.addSeparator();
            auto* buildAct = menu.addAction(built ? QStringLiteral("Rebuild Native Runner")
                                                  : (hasExec ? QStringLiteral("Update Native Runner")
                                                             : QStringLiteral("Build Native Runner")));
            connect(buildAct, &QAction::triggered, this, [this, id] { enqueueBuild(id, false); });
            auto* optionsAct = menu.addAction(QStringLiteral("Game Options…"));
            connect(optionsAct, &QAction::triggered, this, [this, id] { openGameOptionsDialog(id); });
            menu.addSeparator();
            auto* removeAct = menu.addAction(QStringLiteral("Remove from Library"));
            connect(removeAct, &QAction::triggered, this, [this, id] { removeGame(id); });
            menu.exec(table_->viewport()->mapToGlobal(pos));
        });
        updateRunSummaryUi();
        refreshFilterOptions();
    }
    static QString rampStyleName(rr::RampStyle style, bool longLabel) {
        switch (style) {
        case rr::RampStyle::Steady: return longLabel ? QStringLiteral("Steady ramp") : QStringLiteral("Steady");
        case rr::RampStyle::Gentle: return longLabel ? QStringLiteral("Gentle ramp") : QStringLiteral("Gentle");
        case rr::RampStyle::Fast: return longLabel ? QStringLiteral("Fast ramp") : QStringLiteral("Fast");
        case rr::RampStyle::None: return longLabel ? QStringLiteral("No ramp") : QStringLiteral("No ramp");
        }
        return longLabel ? QStringLiteral("Steady ramp") : QStringLiteral("Steady");
    }
    void updateRunSummaryUi() {
        const QString rampName = rampStyleName(static_cast<rr::RampStyle>(rampStyle_), true);
        if (modePillLabel_) {
            modePillLabel_->setText(softcoreEnabled_
                ? QString("SOFTCORE MEDALS · %1 MIN TARGET").arg(survivalMinutes_)
                : QString("CLASSIC HEARTS · %1 LEVELS · %2 HEARTS").arg(goal_).arg(lives_));
        }
        if (softcoreStatusLabel_) {
            softcoreStatusLabel_->setVisible(softcoreEnabled_);
            softcoreStatusLabel_->setText(QString("SOFTCORE MEDALS · %1 MIN TARGET").arg(survivalMinutes_));
        }
        if (courseGoalLabel_) courseGoalLabel_->setVisible(!softcoreEnabled_);
        if (goalSpin_) goalSpin_->setVisible(!softcoreEnabled_);
        if (blindSeedActions_) blindSeedActions_->setVisible(!softcoreEnabled_);
        if (rampSummaryLabel_) rampSummaryLabel_->setText(QStringLiteral("Difficulty: ") + rampName);
        if (resumeButton_) {
            resumeButton_->setVisible(!softcoreEnabled_);
            resumeButton_->setEnabled(!softcoreEnabled_ && QFileInfo::exists(checkpointMetadataPath()));
        }
    }
    void populateTextFilter(QComboBox* combo, const QString& label, QStringList values) {
        const QString previous = combo->currentData().toString();
        values.removeDuplicates();
        values.sort(Qt::CaseInsensitive);
        combo->blockSignals(true);
        combo->clear();
        combo->addItem(label, QString());
        for (const auto& value : values) combo->addItem(value, value);
        const int selected = combo->findData(previous);
        combo->setCurrentIndex(selected >= 0 ? selected : 0);
        combo->blockSignals(false);
    }
    void populateYearFilter(QComboBox* combo) {
        const int previous = combo->currentData().toInt();
        std::vector<int> years;
        for (const auto& game : games_) if (game.releaseYear > 0) years.push_back(game.releaseYear);
        for (const auto& rom : rr::supportedRoms()) if (rom.releaseYear > 0) years.push_back(rom.releaseYear);
        std::sort(years.begin(), years.end());
        years.erase(std::unique(years.begin(), years.end()), years.end());
        combo->blockSignals(true);
        combo->clear();
        combo->addItem("Any year", 0);
        for (int year : years) combo->addItem(QString::number(year), year);
        const int selected = combo->findData(previous);
        combo->setCurrentIndex(selected >= 0 ? selected : 0);
        combo->blockSignals(false);
    }
    void refreshFilterOptions() {
        if (!consoleFilter_) return;
        QStringList consoles, publishers, series;
        for (const auto& game : games_) {
            consoles << qs(game.console);
            publishers << qs(game.publisher);
            series << qs(game.series);
        }
        for (const auto& rom : rr::supportedRoms()) {
            consoles << qs(rom.console);
            publishers << qs(rom.publisher);
            series << qs(rom.series);
        }
        populateTextFilter(consoleFilter_, "All consoles", consoles);
        populateTextFilter(publisherFilter_, "Any publisher", publishers);
        populateTextFilter(seriesFilter_, "Any series", series);
        populateYearFilter(yearFromFilter_);
        populateYearFilter(yearToFilter_);
        applyFilters();
    }
    void refreshTable() {
        QElapsedTimer refreshTimer;
        refreshTimer.start();
        QElapsedTimer phaseTimer;
        phaseTimer.start();
        qint64 phaseClear = 0, phaseInstalled = 0, phaseSort = 0, phaseRows = 0;
        updateBuildButtonsState();
        table_->setSortingEnabled(false);
        table_->blockSignals(true);
        // Rows can switch from catalog-only to installed after a ROM import.
        // Remove old index widgets as well as items before reusing row indices;
        // otherwise a transparent QLabel can reveal stale star text underneath.
        for (int row = 0; row < table_->rowCount(); ++row)
            for (int column = 0; column < table_->columnCount(); ++column)
                if (table_->cellWidget(row, column)) table_->removeCellWidget(row, column);
        table_->clearContents();
        phaseClear = phaseTimer.elapsed();
        struct LibraryRow { const rr::Game* game; const rr::SupportedRom* missing; };
        std::vector<LibraryRow> order;
        order.reserve(games_.size() + rr::supportedRoms().size());
        for (const auto& game : games_) order.push_back({&game, nullptr});
        if (!hideMissingGames_) {
            /* Which catalog entries are installed, answered with one set lookup
             * each. This used to be std::any_of over the library per catalog
             * entry, and for every CRC-only entry it hashed each same-console
             * cartridge again: four Genesis rows times several 2-4 MiB files on
             * every refresh, for a table that was already built from the same
             * library. Build the index once per refresh instead. */
            QSet<QString> installedSha1;
            QSet<QString> installedCrc;
            QSet<QString> unreadableTitles;
            QSet<QString> crcCatalogConsoles;
            for (const auto& catalog : rr::supportedRoms())
                if (catalog.sha1.empty()) crcCatalogConsoles.insert(qs(catalog.console));
            for (const auto& game : games_) {
                /* The SHA-1 cached on the game covers every catalog entry that
                 * has one, so only consoles with CRC-only entries (Genesis
                 * lock-on images) need the file looked at again. */
                if (!game.romSha1.empty()) installedSha1.insert(qs(game.romSha1));
                const bool needsCrc = crcCatalogConsoles.contains(qs(game.console));
                if (!game.romSha1.empty() && !needsCrc) continue;
                const auto hashes = hashRomFile(qs(game.romPath));
                if (!hashes) {
                    /* A file that cannot be read still belonged to the library
                     * before this index existed; keep the old title fallback so
                     * a locked cartridge does not turn into a duplicate row. */
                    unreadableTitles.insert(qs(game.console) + QLatin1Char('|') + qs(game.title));
                    continue;
                }
                installedSha1.insert(hashes->sha1);
                if (needsCrc) {
                    installedCrc.insert(QString("%1|%2|%3")
                        .arg(qs(game.console))
                        .arg(static_cast<qulonglong>(hashes->bytes))
                        .arg(hashes->crc32));
                }
            }
            auto installedCatalogEntry = [&](const rr::SupportedRom& catalog) {
                if (!catalog.sha1.empty()) return installedSha1.contains(qs(catalog.sha1));
                if (installedCrc.contains(QString("%1|%2|%3")
                    .arg(qs(catalog.console))
                    .arg(static_cast<qulonglong>(catalog.fileSize))
                    .arg(catalog.crc32))) return true;
                return unreadableTitles.contains(qs(catalog.console) + QLatin1Char('|') + qs(catalog.gameTitle));
            };
            for (const auto& catalog : rr::supportedRoms()) {
                const bool installed = installedCatalogEntry(catalog);
                if (!installed) order.push_back({nullptr, &catalog});
            }
        }
        phaseInstalled = phaseTimer.elapsed();
        const QString key = sortByCombo_ ? sortByCombo_->currentData().toString() : QStringLiteral("title");
        const bool descending = sortOrderCombo_ && sortOrderCombo_->currentData().toBool();
        auto compare = [&key, descending](const LibraryRow& left, const LibraryRow& right) {
            // Installed cartridges are always grouped before catalog-only
            // entries, regardless of which secondary sort the user chooses.
            if ((left.game != nullptr) != (right.game != nullptr)) return left.game != nullptr;
            auto text = [](const LibraryRow& row, const QString& field) {
                if (row.game) {
                    if (field == "publisher") return qs(row.game->publisher);
                    if (field == "console") return qs(row.game->console);
                    if (field == "series") return qs(row.game->series);
                    return qs(row.game->title);
                }
                if (field == "publisher") return qs(row.missing->publisher);
                if (field == "console") return qs(row.missing->console);
                if (field == "series") return qs(row.missing->series);
                return qs(row.missing->gameTitle);
            };
            int cmp = 0;
            if (key == "year") {
                const int a = left.game ? left.game->releaseYear : left.missing->releaseYear;
                const int b = right.game ? right.game->releaseYear : right.missing->releaseYear;
                cmp = (a > b) - (a < b);
            } else if (key == "stars") {
                const int a = left.game ? left.game->difficulty : left.missing->difficulty;
                const int b = right.game ? right.game->difficulty : right.missing->difficulty;
                cmp = (a > b) - (a < b);
            } else if (key == "weight") {
                const int a = left.game ? left.game->selectionWeight : 0;
                const int b = right.game ? right.game->selectionWeight : 0;
                cmp = (a > b) - (a < b);
            } else if (key == "build") {
                auto built = [](const rr::Game* game) {
                    return game && nativeBuildIsCurrent(*game) &&
                        !game->executablePath.empty() && QFileInfo::exists(qs(game->executablePath));
                };
                cmp = static_cast<int>(built(left.game)) - static_cast<int>(built(right.game));
            } else {
                cmp = QString::localeAwareCompare(text(left, key), text(right, key));
            }
            if (cmp == 0) cmp = QString::localeAwareCompare(text(left, QStringLiteral("title")), text(right, QStringLiteral("title")));
            return descending ? cmp > 0 : cmp < 0;
        };
        std::stable_sort(order.begin(), order.end(), compare);
        phaseSort = phaseTimer.elapsed();
        table_->setRowCount(static_cast<int>(order.size()));
        auto makeGameCell = [this](const QString& title, const QString& console, const QString& publisher,
                                   int year, int stars, const QString& tip, bool installed,
                                   const std::string& gameId = std::string()) {
            auto* cell = new QWidget;
            auto* rowBox = new QHBoxLayout(cell);
            rowBox->setContentsMargins(6, 5, 6, 5);
            rowBox->setSpacing(8);
            if (installed && !gameId.empty()) {
                auto* optionsBtn = new QPushButton(QStringLiteral("⚙"));
                optionsBtn->setFixedSize(28, 28);
                optionsBtn->setToolTip(QString("Configure options for %1").arg(title));
                optionsBtn->setStyleSheet(
                    "QPushButton{background:#223346;border:1px solid #354b63;color:#c5f36b;"
                    "font-size:14px;font-weight:800;padding:0;min-height:0;}"
                    "QPushButton:hover{background:#304760;border-color:#c5f36b;}");
                connect(optionsBtn, &QPushButton::clicked, this, [this, gameId] { openGameOptionsDialog(gameId); });
                rowBox->addWidget(optionsBtn, 0, Qt::AlignVCenter);
            }
            auto* vbox = new QVBoxLayout;
            vbox->setContentsMargins(0, 0, 0, 0);
            vbox->setSpacing(2);
            auto* titleLbl = new QLabel(installed ? title : (title + QStringLiteral("  ·  Not Imported")));
            titleLbl->setStyleSheet(installed
                ? QStringLiteral("color:#f4f1e9;font-size:14px;font-weight:700;")
                : QStringLiteral("color:#8b95a3;font-size:13px;font-weight:600;"));
            const QString yearStr = year > 0 ? QString::number(year) : QStringLiteral("—");
            const QString starStr = QString(stars, QChar(0x2605)) + QString(std::max(0, 5 - stars), QChar(0x2606));
            auto* metaLbl = new QLabel(QString("%1  ·  %2  ·  %3  ·  <span style='color:%4'>%5</span>")
                .arg(console.toHtmlEscaped(), publisher.toHtmlEscaped(), yearStr,
                     installed ? QStringLiteral("#e5c15b") : QStringLiteral("#7a8491"), starStr));
            metaLbl->setTextFormat(Qt::RichText);
            metaLbl->setStyleSheet("color:#8f9aa8;font-size:11px;");
            cell->setToolTip(tip);
            vbox->addWidget(titleLbl);
            vbox->addWidget(metaLbl);
            rowBox->addLayout(vbox, 1);
            return cell;
        };
        auto makeStatusPill = [](const QString& text, const QString& bg, const QString& fg, const QString& border, const QString& tip) {
            auto* wrap = new QWidget;
            auto* hbox = new QHBoxLayout(wrap);
            hbox->setContentsMargins(4, 0, 4, 0);
            auto* pill = new QLabel(text);
            pill->setAlignment(Qt::AlignCenter);
            pill->setFixedHeight(24);
            pill->setStyleSheet(QString("background:%1;color:%2;border:1px solid %3;padding:2px 8px;font:10px sans-serif;font-weight:800;letter-spacing:.6px;").arg(bg, fg, border));
            pill->setToolTip(tip);
            hbox->addWidget(pill);
            return wrap;
        };
        for (int row = 0; row < static_cast<int>(order.size()); ++row) {
            const auto& entry = order[static_cast<std::size_t>(row)];
            if (!entry.game) {
                const auto& catalog = *entry.missing;
                const QString catalogKey = !catalog.sha1.empty()
                    ? qs(catalog.sha1)
                    : QString("crc32:%1:%2")
                          .arg(static_cast<qulonglong>(catalog.fileSize))
                          .arg(catalog.crc32, 8, 16, QChar('0'));
                const QString rowId = QStringLiteral("catalog:") + catalogKey;
                const QString hashLine = !catalog.sha1.empty()
                    ? QString("SHA-1: %1").arg(qs(catalog.sha1))
                    : QString("CRC-32: %1").arg(QString("%1").arg(catalog.crc32, 8, 16, QChar('0')).toUpper());
                const QString tip = QString("Import the exact supported %1 ROM (%2) to enable this game.\nExpected size: %3 bytes\n%4")
                    .arg(qs(catalog.gameTitle), qs(catalog.revision))
                    .arg(static_cast<qulonglong>(catalog.fileSize)).arg(hashLine);
                auto disabledItem = [&](const QString& text) {
                    auto* item = new QTableWidgetItem(text);
                    item->setFlags(Qt::NoItemFlags);
                    item->setForeground(QColor("#697380"));
                    item->setTextAlignment(Qt::AlignCenter);
                    item->setData(Qt::UserRole, rowId);
                    item->setToolTip(tip);
                    return item;
                };
                table_->setItem(row, GameColumnUse, disabledItem(QStringLiteral("—")));
                auto* nameAnchor = disabledItem(QString());
                table_->setItem(row, GameColumnName, nameAnchor);
                table_->setCellWidget(row, GameColumnName, makeGameCell(
                    qs(catalog.gameTitle), qs(catalog.console), qs(catalog.publisher),
                    catalog.releaseYear, catalog.difficulty, tip, false));
                table_->setCellWidget(row, GameColumnStatus, makeStatusPill(
                    "MISSING ROM", "#1c2737", "#7f8b99", "#2a394c", tip));
                table_->setItem(row, GameColumnWeight, disabledItem(QStringLiteral("—")));
                auto* unavailable = new QLabel("Import ROM to play");
                unavailable->setAlignment(Qt::AlignCenter);
                unavailable->setStyleSheet("color:#6f7b89;font-size:11px;font-weight:600;");
                table_->setCellWidget(row, GameColumnBuild, unavailable);
                table_->setItem(row, GameColumnMedal, disabledItem(QStringLiteral("—")));
                table_->setItem(row, GameColumnRemove, disabledItem(QStringLiteral("—")));
                table_->setRowHeight(row, 58);
                continue;
            }
            const auto& game = *entry.game;
            auto* use = new QTableWidgetItem;
            use->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
            const auto selected = useSelection_.find(game.id);
            use->setCheckState(selected == useSelection_.end() || selected->second ? Qt::Checked : Qt::Unchecked);
            use->setTextAlignment(Qt::AlignCenter);
            use->setData(Qt::UserRole, qs(game.id));
            table_->setItem(row, GameColumnUse, use);
            QStringList tags;
            for (const auto& genre : game.genres) tags << qs(genre);
            const QString year = game.releaseYear > 0 ? QString::number(game.releaseYear) : QStringLiteral("—");
            const QString tip = QString("%1\nConsole: %2\nPublisher: %3\nSeries: %4\nRelease: %5\nGenres: %6")
                .arg(qs(game.title), qs(game.console), qs(game.publisher), qs(game.series), year, tags.join(", "));
            auto* name = new QTableWidgetItem;
            name->setData(Qt::UserRole, qs(game.id));
            name->setFlags(Qt::ItemIsEnabled);
            table_->setItem(row, GameColumnName, name);
            table_->setCellWidget(row, GameColumnName, makeGameCell(
                qs(game.title), qs(game.console), qs(game.publisher),
                game.releaseYear, game.difficulty, tip, true, game.id));

            const bool hasExecutable = !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            const bool built = nativeBuildIsCurrent(game) && hasExecutable;
            const QString reqVersion = requiredRunnerVersionFor(game);
            const QString builtVersion = game.buildVersion.empty() ? QStringLiteral("legacy") : qs(game.buildVersion);
            if (built) {
                table_->setCellWidget(row, GameColumnStatus, makeStatusPill(
                    QString("READY · %1").arg(reqVersion), "#1e372c", "#c5f36b", "#37654a",
                    QString("Native runner is current (%1).").arg(reqVersion)));
            } else if (hasExecutable) {
                table_->setCellWidget(row, GameColumnStatus, makeStatusPill(
                    QString("UPDATE · %1").arg(reqVersion), "#332a1b", "#e5c15b", "#644f27",
                    QString("Outdated native runner (built %1; requires %2). Click UPDATE or UPDATE OUTDATED to rebuild.")
                        .arg(builtVersion, reqVersion)));
            } else {
                table_->setCellWidget(row, GameColumnStatus, makeStatusPill(
                    "NEEDS BUILD", "#2a2822", "#d9b466", "#4f4733",
                    QString("Not built yet (requires %1). Click BUILD to compile the native runner.").arg(reqVersion)));
            }

            auto* weightWrap = new QWidget;
            auto* weightLayout = new QHBoxLayout(weightWrap);
            weightLayout->setContentsMargins(2, 0, 2, 0);
            weightLayout->setAlignment(Qt::AlignCenter);
            auto* weightControl = new WheelSafeSpinBox;
            weightControl->setRange(0, 500);
            weightControl->setValue(std::clamp(game.selectionWeight, 0, 500));
            weightControl->setSuffix("%");
            weightControl->setToolTip("Relative selection weight: 100% is baseline; 0% excludes this game from roulette.");
            styleCompactNumber(weightControl, 66, 11);
            connect(weightControl, qOverload<int>(&QSpinBox::valueChanged), this, [this, id = game.id](int value) {
                if (auto* selectedGame = findGame(id)) selectedGame->selectionWeight = value;
                scheduleLibrarySave();
                applyFilters();
            });
            weightLayout->addWidget(weightControl);
            table_->setCellWidget(row, GameColumnWeight, weightWrap);

            auto* buildActions = new QWidget;
            auto* buildLayout = new QHBoxLayout(buildActions);
            buildLayout->setContentsMargins(4, 0, 4, 0);
            buildLayout->setSpacing(6);
            buildLayout->setAlignment(Qt::AlignVCenter);
            auto* native = new QPushButton(built ? "REBUILD" : (hasExecutable ? "UPDATE" : "BUILD"));
            native->setObjectName(built ? "secondary" : "primary");
            native->setFixedHeight(34);
            native->setMinimumWidth(92);
            native->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            native->setStyleSheet(built
                ? QStringLiteral(
                    "QPushButton{background:#344960;border:0;border-radius:0;color:#c5f36b;"
                    "padding:0 12px;font-size:12px;font-weight:700;min-height:0;}"
                    "QPushButton:hover{background:#405c73;}")
                : QStringLiteral(
                    "QPushButton{background:#c5f36b;border:0;border-radius:0;color:#171a14;"
                    "padding:0 12px;font-size:12px;font-weight:800;letter-spacing:.6px;min-height:0;}"
                    "QPushButton:hover{background:#d9ff83;}"));
            native->setEnabled(true);
            native->setToolTip(game.console == "SNES"
                ? "Scaffold a ROM-specific SNESRecomp project in app data, generate C, and compile its native game host."
                : "Generate C with NESRecomp and compile a native SDL game executable.");
            connect(native, &QPushButton::clicked, this, [this, id = game.id] { enqueueBuild(id, false); });
            auto* more = new QToolButton;
            more->setText("⋯");
            more->setToolTip("More build & test actions");
            more->setFixedSize(34, 34);
            more->setPopupMode(QToolButton::InstantPopup);
            more->setStyleSheet("QToolButton{background:#2a3c52;border:1px solid #3c526b;color:#c5f36b;font-size:15px;font-weight:800;} QToolButton:hover{background:#374d67;}");
            auto* buildMenu = new QMenu(more);
            auto* optionsAction = buildMenu->addAction("GAME OPTIONS…");
            optionsAction->setToolTip(QString("Configure options for %1").arg(qs(game.title)));
            connect(optionsAction, &QAction::triggered, this, [this, id = game.id] { openGameOptionsDialog(id); });
            buildMenu->addSeparator();
            auto* practiceAction = buildMenu->addAction("PRACTICE THIS GAME (1 STAGE)");
            practiceAction->setEnabled(built);
            practiceAction->setToolTip(built
                ? "Launch a 1-stage solo practice session for this game without altering your run pool."
                : "Build or update this game first to practice it.");
            connect(practiceAction, &QAction::triggered, this, [this, id = game.id] { practiceGame(id); });
            buildMenu->addSeparator();
            auto* reportIssue = buildMenu->addAction("REPORT GAME ISSUE…");
            reportIssue->setToolTip("Manually check problem areas, describe what you observed, and generate a shareable text report. Does not run or test the game.");
            connect(reportIssue, &QAction::triggered, this, [this, id = game.id] { reportGameIssue(id); });
            auto* selfTest = buildMenu->addAction("SELF-TEST 30 S…");
            selfTest->setToolTip("Run the compiled game for thirty seconds with the runner's diagnostics on, show what it did, and write the same verdict to the support log. Needs a current build.");
            connect(selfTest, &QAction::triggered, this, [this, id = game.id] { selfTestGame(id); });
            buildMenu->addSeparator();
            auto* decompile = buildMenu->addAction("DECOMPILE ONLY");
            decompile->setToolTip(game.console == "SNES"
                ? "Generate ROM-specific C with SNESRecomp in app data without compiling an executable."
                : "Generate the game-specific C source with NESRecomp, without compiling an executable.");
            connect(decompile, &QAction::triggered, this, [this, id = game.id] { enqueueBuild(id, true); });
            more->setMenu(buildMenu);
            buildLayout->addWidget(native);
            buildLayout->addWidget(more);
            table_->setCellWidget(row, GameColumnBuild, buildActions);

            const int medalTier = bestSoftcoreMedal(qs(game.id));
            auto* medal = new QTableWidgetItem(medalTierName(medalTier));
            medal->setTextAlignment(Qt::AlignCenter);
            medal->setToolTip(medalTier == 0
                ? "No Softcore medal earned yet. Survive longer in Softcore Medals mode."
                : QString("Best Softcore medal for this game: %1").arg(medalTierName(medalTier)));
            medal->setForeground(QColor(medalTier == 3 ? "#e5c15b" : medalTier == 2 ? "#c6d0d8" : medalTier == 1 ? "#d89b68" : "#727e8c"));
            medal->setFlags(medal->flags() & ~Qt::ItemIsEditable);
            table_->setItem(row, GameColumnMedal, medal);
            auto* remove = new QPushButton("×");
            remove->setFixedSize(32, 32);
            remove->setToolTip("Remove this game from the library");
            remove->setStyleSheet("QPushButton{background:transparent;border:0;color:#8e99a8;font-size:20px;font-weight:700;padding:0;} QPushButton:hover{color:#ff7886;}");
            connect(remove, &QPushButton::clicked, this, [this, id = game.id] { removeGame(id); });
            table_->setCellWidget(row, GameColumnRemove, remove);
            table_->setRowHeight(row, 58);
        }
        table_->blockSignals(false);
        phaseRows = phaseTimer.elapsed();
        emptyState();
        applyFilters();
        updateSelectAllGamesCheck();
        /* A full rebuild is the launcher's heaviest routine and it runs after
         * every import, weight change and finished run. Only report the slow
         * ones so the support log stays readable. */
        const qint64 refreshMs = refreshTimer.elapsed();
        if (refreshMs >= 25 && performanceDiagnosticsEnabled()) {
            writeDiagnosticMessage(
                QString("Library table refreshed in %1 ms (%2 row(s)); clear=%3 installed=%4 sort=%5 rows=%6")
                    .arg(refreshMs)
                    .arg(table_->rowCount())
                    .arg(phaseClear).arg(phaseInstalled - phaseClear)
                    .arg(phaseSort - phaseInstalled).arg(phaseRows - phaseSort),
                "performance");
        }
    }
    void updateSelectAllGamesCheck() {
        if (!table_ || !selectionHeader_) return;
        int visibleInstalled = 0;
        int selectedVisible = 0;
        for (int row = 0; row < table_->rowCount(); ++row) {
            if (table_->isRowHidden(row)) continue;
            const auto* item = table_->item(row, 0);
            if (!item) continue;
            const std::string id = ss(item->data(Qt::UserRole).toString());
            if (!findGame(id)) continue;
            ++visibleInstalled;
            const auto found = useSelection_.find(id);
            if (found == useSelection_.end() || found->second) ++selectedVisible;
        }
        const Qt::CheckState state = visibleInstalled == 0 || selectedVisible == 0 ? Qt::Unchecked
            : selectedVisible == visibleInstalled ? Qt::Checked : Qt::PartiallyChecked;
        selectionHeader_->setSelectionState(state);
        selectionHeader_->setToolTip(visibleInstalled == 0
            ? QStringLiteral("No installed games match the current filters.")
            : QStringLiteral("Select or deselect all %1 visible installed games.").arg(visibleInstalled));
    }
    void setAllGamesSelected(bool selected) {
        table_->blockSignals(true);
        for (int row = 0; row < table_->rowCount(); ++row) {
            if (table_->isRowHidden(row)) continue;
            auto* item = table_->item(row, 0);
            if (!item) continue;
            const std::string id = ss(item->data(Qt::UserRole).toString());
            if (!findGame(id)) continue;
            useSelection_[id] = selected;
            item->setCheckState(selected ? Qt::Checked : Qt::Unchecked);
        }
        table_->blockSignals(false);
        saveLibrary();
        updateSelectAllGamesCheck();
        applyFilters();
    }
    void updateFilterButton() {
        if (!filterButton_) return;
        const QList<QComboBox*> controls{genreFilter_, publisherFilter_, seriesFilter_,
            yearFromFilter_, yearToFilter_, starFilter_, buildFilter_, runPoolFilter_};
        int active = 0;
        for (const auto* control : controls) if (control && control->currentIndex() > 0) ++active;
        filterButton_->setText(active > 0 ? QString("FILTERS · %1  ▾").arg(active) : QStringLiteral("FILTERS  ▾"));
        const bool anyFilter = active > 0 ||
            (searchInput_ && !searchInput_->text().trimmed().isEmpty()) ||
            (consoleFilter_ && consoleFilter_->currentIndex() > 0);
        if (clearFiltersInlineButton_) clearFiltersInlineButton_->setVisible(anyFilter);
    }
    void updatePoolReadinessLabels() {
        int readyInstalled = 0;
        int selectedReady = 0;
        int selectedNeedsBuild = 0;
        for (const auto& game : games_) {
            const bool built = nativeBuildIsCurrent(game) &&
                !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            if (built) ++readyInstalled;
            const auto found = useSelection_.find(game.id);
            const bool selected = (found == useSelection_.end() || found->second) && game.selectionWeight > 0;
            if (selected) {
                if (built) ++selectedReady;
                else ++selectedNeedsBuild;
            }
        }
        if (librarySummaryLabel_) {
            librarySummaryLabel_->setText(games_.empty()
                ? QStringLiteral("No ROMs imported yet — click Add ROMs to begin.")
                : QString("%1 installed (%2 ready) · %3 in active run pool")
                    .arg(games_.size()).arg(readyInstalled).arg(selectedReady));
        }
        if (poolStatusLabel_) {
            if (games_.empty()) {
                poolStatusLabel_->setText("Import at least one supported NES or SNES ROM, then click Build to prepare it.");
            } else if (selectedReady == 0 && selectedNeedsBuild == 0) {
                poolStatusLabel_->setText("Check at least one game with weight above 0% to include it in your run.");
            } else if (selectedNeedsBuild > 0) {
                poolStatusLabel_->setText(QString("%1 ready in pool · %2 selected %3 still need%4 a native build.")
                    .arg(selectedReady).arg(selectedNeedsBuild)
                    .arg(selectedNeedsBuild == 1 ? QStringLiteral("game") : QStringLiteral("games"))
                    .arg(selectedNeedsBuild == 1 ? QStringLiteral("s") : QString()));
            } else {
                poolStatusLabel_->setText(QString("%1 %2 ready in your run pool.")
                    .arg(selectedReady)
                    .arg(selectedReady == 1 ? QStringLiteral("game is") : QStringLiteral("games are")));
            }
        }
    }
    void applyFilters() {
        if (!table_ || !filterResultsLabel_) return;
        updateFilterButton();
        const QString search = searchInput_ ? searchInput_->text().trimmed() : QString();
        const QString genre = genreFilter_->currentData().toString();
        const QString console = consoleFilter_->currentData().toString();
        const QString publisher = publisherFilter_->currentData().toString();
        const QString series = seriesFilter_->currentData().toString();
        const int fromYear = yearFromFilter_->currentData().toInt();
        const int toYear = yearToFilter_->currentData().toInt();
        const int minimumStars = starFilter_->currentData().toInt();
        const int buildMode = buildFilter_->currentData().toInt();
        const int poolMode = runPoolFilter_->currentData().toInt();
        int visible = 0;
        int represented = 0;
        for (int row = 0; row < table_->rowCount(); ++row) {
            auto* item = table_->item(row, 0);
            if (!item || item->data(Qt::UserRole).toString().isEmpty()) continue;
            const QString rowId = item->data(Qt::UserRole).toString();
            const auto* game = findGame(ss(rowId));
            const auto* missing = game ? nullptr : findCatalogRom(rowId);
            if (!game && !missing) continue;
            ++represented;
            const QString rowTitle = game ? qs(game->title) : qs(missing->gameTitle);
            const QString rowConsole = game ? qs(game->console) : qs(missing->console);
            const QString rowPublisher = game ? qs(game->publisher) : qs(missing->publisher);
            const QString rowSeries = game ? qs(game->series) : qs(missing->series);
            const int year = game ? game->releaseYear : missing->releaseYear;
            const int stars = game ? game->difficulty : missing->difficulty;
            const int weight = game ? game->selectionWeight : 0;
            const bool hasExecutable = game && !game->executablePath.empty() && QFileInfo::exists(qs(game->executablePath));
            const bool built = game && nativeBuildIsCurrent(*game) && hasExecutable;
            const bool selected = game && (useSelection_.find(game->id) == useSelection_.end() || useSelection_.at(game->id));
            const auto& genres = game ? game->genres : missing->genres;
            bool searchMatch = search.isEmpty() ||
                rowTitle.contains(search, Qt::CaseInsensitive) ||
                rowPublisher.contains(search, Qt::CaseInsensitive) ||
                rowSeries.contains(search, Qt::CaseInsensitive) ||
                rowConsole.contains(search, Qt::CaseInsensitive);
            if (!searchMatch) {
                for (const auto& g : genres) {
                    if (qs(g).contains(search, Qt::CaseInsensitive)) {
                        searchMatch = true;
                        break;
                    }
                }
            }
            const bool buildMatches =
                buildMode == 0 ||
                (buildMode == 1 && built) ||
                (buildMode == 2 && hasExecutable && !built) ||
                (buildMode == 3 && !hasExecutable) ||
                (buildMode == 4 && !built);
            const bool match = searchMatch &&
                (genre.isEmpty() || std::find(genres.begin(), genres.end(), ss(genre)) != genres.end()) &&
                (console.isEmpty() || rowConsole == console) &&
                (publisher.isEmpty() || rowPublisher == publisher) &&
                (series.isEmpty() || rowSeries == series) &&
                (!fromYear || year >= fromYear) && (!toYear || year <= toYear) &&
                stars >= minimumStars &&
                buildMatches &&
                (poolMode == 0 || (poolMode == 1 && selected) || (poolMode == 2 && !selected) ||
                 (poolMode == 3 && weight > 0) || (poolMode == 4 && weight == 0));
            table_->setRowHidden(row, !match);
            if (match) ++visible;
        }
        filterResultsLabel_->setText(QString("%1 of %2 visible").arg(visible).arg(represented));
        updateSelectAllGamesCheck();
        updatePoolReadinessLabels();
    }
    void emptyState() {
        if (!games_.empty() || !hideMissingGames_) return;
        auto* item = new QTableWidgetItem("No installed games yet — import an exact catalogued ROM dump that you legally own.");
        item->setTextAlignment(Qt::AlignCenter);
        item->setForeground(QColor("#858a93"));
        item->setFlags(Qt::ItemIsEnabled);
        table_->setRowCount(1);
        table_->setItem(0, 1, item);
        table_->setRowHeight(0, 74);
    }
    rr::Game* findGame(const std::string& id) {
        const auto it = std::find_if(games_.begin(), games_.end(), [&](const rr::Game& game) { return game.id == id; });
        return it == games_.end() ? nullptr : &*it;
    }
    const rr::SupportedRom* findCatalogRom(const QString& rowId) const {
        if (!rowId.startsWith(QStringLiteral("catalog:"))) return nullptr;
        const QString key = rowId.mid(8);
        const auto& catalog = rr::supportedRoms();
        const auto it = std::find_if(catalog.begin(), catalog.end(), [&](const rr::SupportedRom& rom) {
            if (!rom.sha1.empty()) return qs(rom.sha1) == key;
            const QString crcKey = QString("crc32:%1:%2")
                .arg(static_cast<qulonglong>(rom.fileSize))
                .arg(rom.crc32, 8, 16, QChar('0'));
            return crcKey == key;
        });
        return it == catalog.end() ? nullptr : &*it;
    }
    static void collectRomFilesInDirectory(const QString& dirPath, QStringList& outPaths) {
        static const QStringList kExtensions{
            QStringLiteral("nes"), QStringLiteral("unf"), QStringLiteral("unif"),
            QStringLiteral("sfc"), QStringLiteral("smc"),
            QStringLiteral("bin"), QStringLiteral("md"), QStringLiteral("gen"), QStringLiteral("smd"),
            QStringLiteral("gb"), QStringLiteral("gbc")
        };
        QDirIterator it(dirPath, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = it.next();
            const QString ext = QFileInfo(file).suffix().toLower();
            if (kExtensions.contains(ext)) outPaths << file;
        }
    }
    void importRoms() {
        const auto paths = QFileDialog::getOpenFileNames(this, "Import supported ROMs", QDir::homePath(),
            "Supported cartridge images (*.nes *.unf *.unif *.sfc *.smc *.bin *.md *.gen *.smd *.gb *.gbc);;NES ROMs (*.nes *.unf *.unif);;SNES ROMs (*.sfc *.smc);;Genesis ROMs (*.bin *.md *.gen *.smd);;Game Boy ROMs (*.gb *.gbc);;All files (*)");
        if (!paths.isEmpty()) importRomPaths(paths, false);
    }
    void scanRomFolder() {
        const QString folder = QFileDialog::getExistingDirectory(this, "Scan folder for supported ROMs", QDir::homePath());
        if (folder.isEmpty()) return;
        QStringList found;
        collectRomFilesInDirectory(folder, found);
        if (found.isEmpty()) {
            QMessageBox::information(this, "No ROM files found",
                "No .nes, .unf, .unif, .sfc, .smc, .bin, .md, .gen, .smd, .gb, or .gbc files were found inside:\n\n" + folder);
            return;
        }
        importRomPaths(found, true);
    }
    void importRomPaths(const QStringList& paths, bool batchSummary) {
        if (paths.isEmpty()) return;
        const QString romDirectory = appDataRoot() + "/roms";
        if (!QDir().mkpath(romDirectory)) {
            QMessageBox::warning(this, "Import failed", "The app-data ROM folder could not be created.");
            return;
        }
        /* Importing a folder used to hash and copy every cartridge on the GUI
         * thread, so the window stopped repainting for as long as the copying
         * took. The files are independent: hash and stage them on the pool,
         * then merge the accepted results here. */
        auto* watcher = new QFutureWatcher<RomImportOutcome>(this);
        auto* progress = new QProgressDialog(
            QString("Checking %1 ROM file%2…").arg(paths.size()).arg(paths.size() == 1 ? QStringLiteral("") : QStringLiteral("s")),
            QString(), 0, paths.size(), this);
        progress->setWindowTitle("Importing ROMs");
        progress->setWindowModality(Qt::WindowModal);
        progress->setCancelButton(nullptr);
        progress->setMinimumDuration(300);
        progress->setAutoClose(false);
        progress->setAutoReset(false);
        connect(watcher, &QFutureWatcher<RomImportOutcome>::progressRangeChanged,
                progress, &QProgressDialog::setRange);
        connect(watcher, &QFutureWatcher<RomImportOutcome>::progressValueChanged,
                progress, &QProgressDialog::setValue);
        connect(watcher, &QFutureWatcher<RomImportOutcome>::finished, this,
                [this, watcher, progress, batchSummary]() {
                    const QList<RomImportOutcome> outcomes = watcher->future().results();
                    progress->close();
                    progress->deleteLater();
                    watcher->deleteLater();
                    mergeImportedRoms(outcomes, batchSummary);
                });
        watcher->setFuture(QtConcurrent::mapped(paths, [romDirectory](const QString& path) {
            return importRomFile(path, romDirectory);
        }));
    }
    void mergeImportedRoms(const QList<RomImportOutcome>& outcomes, bool batchSummary) {
        int importedCount = 0;
        int alreadyPresentCount = 0;
        QStringList failures;
        for (const auto& outcome : outcomes) {
            if (!outcome.ok) {
                if (!batchSummary) failures << outcome.failure;
                else failures << QFileInfo(outcome.sourcePath).fileName();
                continue;
            }
            const std::string gameId = ss(outcome.id);
            if (findGame(gameId)) {
                ++alreadyPresentCount;
                continue;
            }
            const rr::SupportedRom* catalog = outcome.catalog;
            rr::Game game;
            game.id = gameId;
            game.title = catalog->gameTitle;
            game.console = catalog->console;
            game.difficulty = catalog->difficulty;
            game.publisher = catalog->publisher;
            game.series = catalog->series;
            game.releaseYear = catalog->releaseYear;
            game.genres = catalog->genres;
            game.romPath = ss(QFileInfo(outcome.destinationPath).absoluteFilePath());
            game.romSha1 = ss(outcome.hashes.sha1);
            games_.push_back(std::move(game));
            useSelection_[gameId] = true;
            ++importedCount;
        }
        std::sort(games_.begin(), games_.end(), [](const rr::Game& a, const rr::Game& b) { return a.title < b.title; });
        refreshFilterOptions();
        saveLibrary(); refreshTable();
        if (batchSummary) {
            QString summary = QString("Imported %1 new supported ROM%2 (%3 already in library, %4 skipped).")
                .arg(importedCount)
                .arg(importedCount == 1 ? QStringLiteral("") : QStringLiteral("s"))
                .arg(alreadyPresentCount)
                .arg(failures.size());
            statusBar()->showMessage(summary, 8000);
            if (importedCount == 0 && !failures.isEmpty() && alreadyPresentCount == 0) {
                QMessageBox::information(this, "No matching catalog ROMs imported", summary);
            }
        } else if (!failures.isEmpty()) {
            QMessageBox::warning(this, "Some ROMs were not imported", failures.join('\n'));
        }
    }
    void reportGameIssue(const std::string& id) {
        auto* game = findGame(id);
        if (!game) return;
        const rr::Game gameInfo = *game;
        const auto romHashes = hashRomFile(qs(gameInfo.romPath));
        const bool hasExecutable = !gameInfo.executablePath.empty() && QFileInfo::exists(qs(gameInfo.executablePath));
        const bool currentBuild = hasExecutable && nativeBuildIsCurrent(gameInfo);
        std::optional<RomHashes> executableHashes;
        if (hasExecutable) executableHashes = hashRomFile(qs(gameInfo.executablePath));

        auto* dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("Retro Roulette · Report issue · " + qs(gameInfo.title));
        dialog->resize(900, 700);
        auto* outerLayout = new QVBoxLayout(dialog);
        auto* scrollArea = new QScrollArea(dialog);
        scrollArea->setWidgetResizable(true);
        scrollArea->setFrameShape(QFrame::NoFrame);
        auto* content = new QWidget(scrollArea);
        auto* layout = new QVBoxLayout(content);
        auto* intro = new QLabel(
            "Manually try the game and mark the areas you checked and any problems you noticed. "
            "This form does not launch, play, or automatically test the game.");
        intro->setWordWrap(true);
        intro->setStyleSheet("color:#a6aab0;font-size:11px;");
        layout->addWidget(intro);

        const QStringList testAreas{
            "Boots and reaches title/menu", "Menus respond to input", "Correct game/mode starts",
            "Correct level/stage starts", "Backgrounds and tile graphics", "Sprites and animation",
            "Colors, flicker, visual effects", "Music and sound effects", "Keyboard controls",
            "Gamepad/controller controls", "Gameplay / collisions", "Pause and resume",
            "Save/load/continue", "Level progression/clears", "Speed and performance",
            "Crash/freeze stability", "Native build/launcher", "Other"};
        const QStringList symptoms{
            "Won't launch / stuck at boot", "Title/menu graphics corrupted", "Gameplay graphics corrupted",
            "Missing or garbled sprites", "Missing or garbled background/tiles", "Wrong colors / palette / flicker",
            "No sound", "Crackling or audio glitches", "Music/effects wrong or out of sync",
            "Keyboard ignored / wrong actions", "Controller not detected", "Wrong mapping / stuck input",
            "Input lag / unresponsive controls", "Wrong game mode or difficulty", "Wrong/random level or stage",
            "Level progression/clear detection issue", "Gameplay physics/collision issue", "Pause/resume broken",
            "Save/load/continue broken", "Slow, fast, or stuttering", "Game freezes or hangs",
            "Game crashes/closes unexpectedly", "Native build/launch error", "Launcher UI/state issue", "Other"};
        QList<QCheckBox*> testedChecks;
        QList<QCheckBox*> issueChecks;
        const auto addChecklist = [](const QString& title, const QStringList& choices, QList<QCheckBox*>& checks) {
            auto* group = new QGroupBox(title);
            auto* grid = new QGridLayout(group);
            grid->setContentsMargins(10, 12, 10, 8);
            grid->setHorizontalSpacing(12);
            grid->setVerticalSpacing(3);
            for (int i = 0; i < choices.size(); ++i) {
                auto* check = new QCheckBox(choices.at(i));
                check->setToolTip(choices.at(i));
                checks.push_back(check);
                grid->addWidget(check, i / 3, i % 3);
            }
            return group;
        };
        layout->addWidget(addChecklist("Areas you manually tested", testAreas, testedChecks));
        layout->addWidget(addChecklist("Problems you observed", symptoms, issueChecks));

        auto* detailForm = new QFormLayout;
        auto* gameLevel = new QLineEdit;
        gameLevel->setPlaceholderText("e.g. Donkey Kong Jr · Game B · Stage 2");
        styleInput(gameLevel);
        auto* reproducibility = new QComboBox;
        reproducibility->addItems({"Not sure", "Every time", "Sometimes", "Happened once"});
        styleInput(reproducibility);
        detailForm->addRow("Mode / level", gameLevel);
        detailForm->addRow("Reproducibility", reproducibility);
        layout->addLayout(detailForm);
        auto* detailsLabel = new QLabel("Steps to reproduce · expected result vs. what happened · error text");
        layout->addWidget(detailsLabel);
        auto* details = new QPlainTextEdit;
        details->setPlaceholderText("For example: selected Donkey Kong Jr, pressed Start, then the stage background appeared garbled…");
        details->setMaximumHeight(105);
        layout->addWidget(details);

        auto* reportView = new QPlainTextEdit;
        reportView->setReadOnly(true);
        reportView->setPlaceholderText("Your generated report will appear here. Review it before sending.");
        reportView->setStyleSheet("background:#111b29;color:#b5dc83;font:10px monospace;border:1px solid #31465d;");
        layout->addWidget(reportView, 1);
        auto* reportPathLabel = new QLabel("The report is saved in Retro Roulette's app-data diagnostic-reports folder.");
        reportPathLabel->setWordWrap(true);
        reportPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        reportPathLabel->setStyleSheet("color:#9aa7b5;font:10px monospace;");
        layout->addWidget(reportPathLabel);
        scrollArea->setWidget(content);
        outerLayout->addWidget(scrollArea, 1);

        auto* buttons = new QHBoxLayout;
        auto* generate = new QPushButton("GENERATE + COPY REPORT");
        generate->setObjectName("primary");
        auto* copy = new QPushButton("COPY REPORT");
        copy->setObjectName("secondary");
        copy->setEnabled(false);
        auto* saveAs = new QPushButton("SAVE AS…");
        saveAs->setObjectName("secondary");
        saveAs->setEnabled(false);
        auto* close = new QPushButton("CLOSE");
        close->setObjectName("secondary");
        buttons->addWidget(generate);
        buttons->addWidget(copy);
        buttons->addWidget(saveAs);
        buttons->addStretch();
        buttons->addWidget(close);
        outerLayout->addLayout(buttons);

        connect(generate, &QPushButton::clicked, dialog, [dialog, reportView, reportPathLabel,
                testedChecks, issueChecks, testAreas, gameLevel, reproducibility, details, copy, saveAs,
                gameInfo, romHashes, currentBuild, hasExecutable, executableHashes] {
            const auto checkedNames = [](const QList<QCheckBox*>& checks) {
                QStringList selected;
                for (const auto* check : checks) if (check->isChecked()) selected << check->text();
                return selected.isEmpty() ? QStringLiteral("(none selected)") : selected.join(", ");
            };
            QStringList notTested;
            for (int i = 0; i < testAreas.size(); ++i)
                if (!testedChecks.at(i)->isChecked()) notTested << testAreas.at(i);
            QStringList lines{
                "RETRO ROULETTE — MANUAL GAME ISSUE REPORT",
                QString("Generated (UTC): %1").arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate)),
                QString("Retro Roulette version: %1").arg(QStringLiteral(RR_VERSION)),
                QString("Operating system: %1 (%2)").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture()),
                QString("Game: %1").arg(qs(gameInfo.title)),
                QString("ROM fingerprint: %1 bytes; SHA-1 %2")
                    .arg(romHashes ? QString::number(romHashes->bytes) : QStringLiteral("unknown"),
                         romHashes ? romHashes->sha1 : QStringLiteral("unavailable")),
                QString("Native runner: %1").arg(!hasExecutable ? QStringLiteral("not built or missing")
                    : currentBuild ? QStringLiteral("available; current build") : QStringLiteral("available; build may be outdated")),
                QString("Runner build version: %1 (required %2)")
                    .arg(gameInfo.buildVersion.empty() ? QStringLiteral("legacy/untracked") : qs(gameInfo.buildVersion),
                         requiredRunnerVersionFor(gameInfo)),
                QString("Runner SHA-256: %1").arg(executableHashes ? executableHashes->sha256 : QStringLiteral("unavailable")),
                QString("Mode / level tested: %1").arg(gameLevel->text().trimmed().isEmpty() ? QStringLiteral("not specified") : gameLevel->text().trimmed()),
                QString("Reproducibility: %1").arg(reproducibility->currentText()),
                QString("Areas manually tested: %1").arg(checkedNames(testedChecks)),
                QString("Areas not marked tested: %1").arg(notTested.isEmpty() ? QStringLiteral("(all listed areas marked tested)") : notTested.join(", ")),
                QString("Problems observed: %1").arg(checkedNames(issueChecks)),
                "",
                "Reproduction notes / expected vs. actual / error messages:",
                details->toPlainText().trimmed().isEmpty() ? QStringLiteral("(none provided)") : details->toPlainText().trimmed(),
                "",
                "Privacy: this report contains selected checkboxes, notes, app/system metadata, and ROM/build fingerprints only.",
                "It does not include the ROM image, game executable, screenshots, or save data. Review the notes before sharing."
            };
            const QString report = lines.join('\n') + '\n';
            const QString reportDir = appDataRoot() + "/diagnostic-reports";
            const QString reportPath = reportDir + "/manual-" + QString::fromStdString(gameInfo.id) + "-" +
                QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz") + ".txt";
            bool saved = QDir().mkpath(reportDir);
            if (saved) {
                QSaveFile file(reportPath);
                const QByteArray bytes = report.toUtf8();
                saved = file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
            }
            reportView->setPlainText(report);
            QApplication::clipboard()->setText(report);
            reportPathLabel->setText(saved
                ? QStringLiteral("Saved: ") + reportPath + QStringLiteral("  ·  Report copied to clipboard; paste it into your message.")
                : QStringLiteral("Report copied to clipboard, but saving to app data failed. Paste it into your message."));
            copy->setEnabled(true);
            saveAs->setEnabled(true);
            if (!saved) QMessageBox::warning(dialog, "Report not saved", "The report is copied to your clipboard, but its automatic file save failed.");
        });
        connect(copy, &QPushButton::clicked, dialog, [reportView, reportPathLabel] {
            QApplication::clipboard()->setText(reportView->toPlainText());
            reportPathLabel->setText(reportPathLabel->text() + "  ·  Copied to clipboard.");
        });
        connect(saveAs, &QPushButton::clicked, dialog, [dialog, reportView, reportPathLabel, gameInfo] {
            const QString suggested = QDir::homePath() + "/" + QString::fromStdString(gameInfo.id) + "-game-issue.txt";
            const QString path = QFileDialog::getSaveFileName(dialog, "Save game issue report", suggested, "Text report (*.txt);;All files (*)");
            if (path.isEmpty()) return;
            QSaveFile file(path);
            const QByteArray bytes = reportView->toPlainText().toUtf8();
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
                QMessageBox::warning(dialog, "Could not save report", "The report could not be written to that location.");
                return;
            }
            reportPathLabel->setText("Saved: " + path + "  ·  Copy the report text or attach this file when asking for help.");
        });
        connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
        dialog->show();
    }

    static bool isCMake321Executable(const QString& cmake) {
        if (cmake.isEmpty() || !QFileInfo::exists(cmake)) return false;
        QProcess process;
        process.start(cmake, {"--version"});
        if (!process.waitForStarted(2000) || !process.waitForFinished(5000)) {
            process.kill();
            process.waitForFinished();
            return false;
        }
        const QString output = QString::fromLocal8Bit(process.readAllStandardOutput());
        const auto match = QRegularExpression(QStringLiteral("cmake version (\\d+)\\.(\\d+)"), QRegularExpression::CaseInsensitiveOption).match(output);
        if (!match.hasMatch()) return false;
        const int major = match.captured(1).toInt();
        const int minor = match.captured(2).toInt();
        return major > 3 || (major == 3 && minor >= 21);
    }
    QString findCMakeExecutable() const {
        QStringList candidates;
        const QString onPath = QStandardPaths::findExecutable("cmake");
        if (!onPath.isEmpty()) candidates << onPath;
#ifdef Q_OS_WIN
        const QString programFiles = qEnvironmentVariable("ProgramFiles");
        const QString programFilesX86 = qEnvironmentVariable("ProgramFiles(x86)");
        const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
        if (!programFiles.isEmpty()) candidates << QDir(programFiles).filePath("CMake/bin/cmake.exe");
        if (!programFilesX86.isEmpty()) candidates << QDir(programFilesX86).filePath("CMake/bin/cmake.exe");
        if (!localAppData.isEmpty()) {
            candidates << QDir(localAppData).filePath("Programs/CMake/bin/cmake.exe");
            candidates << QDir(localAppData).filePath("Microsoft/WinGet/Links/cmake.exe");
            const QDir wingetPkgs(QDir(localAppData).filePath("Microsoft/WinGet/Packages"));
            if (wingetPkgs.exists()) {
                for (const QString& pkg : wingetPkgs.entryList({"Kitware.CMake*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
                    const QString pkgRoot = wingetPkgs.filePath(pkg);
                    candidates << QDir(pkgRoot).filePath("bin/cmake.exe");
                    for (const QString& sub : QDir(pkgRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                        candidates << QDir(pkgRoot).filePath(sub + "/bin/cmake.exe");
                }
            }
        }
#endif
        for (const auto& candidate : candidates) {
            if (isCMake321Executable(candidate)) return QFileInfo(candidate).absoluteFilePath();
        }
        return {};
    }
    bool hasCMake321() const {
        return !findCMakeExecutable().isEmpty();
    }
    static bool isPython311Executable(const QString& python) {
        if (python.isEmpty() || !QFileInfo::exists(python)) return false;
        QProcess process;
        process.start(python, {"--version"});
        if (!process.waitForStarted(2000) || !process.waitForFinished(5000)) {
            process.kill();
            process.waitForFinished();
            return false;
        }
        const QString output = QString::fromLocal8Bit(process.readAllStandardOutput() + process.readAllStandardError());
        const auto match = QRegularExpression(QStringLiteral("Python\\s+(\\d+)\\.(\\d+)")).match(output);
        if (!match.hasMatch()) return false;
        const int major = match.captured(1).toInt();
        const int minor = match.captured(2).toInt();
        return major > 3 || (major == 3 && minor >= 11);
    }
    QString findPythonExecutable() const {
        QStringList candidates;
#ifdef Q_OS_WIN
        const QStringList names{"python.exe", "python3.exe", "python", "python3"};
#else
        const QStringList names{"python3", "python"};
#endif
        for (const auto& name : names) {
            const QString python = QStandardPaths::findExecutable(name);
            if (python.isEmpty()) continue;
#ifdef Q_OS_WIN
            if (python.contains(QStringLiteral("/WindowsApps/"), Qt::CaseInsensitive) ||
                python.contains(QStringLiteral("\\WindowsApps\\"), Qt::CaseInsensitive)) {
                writeDiagnosticMessage(QString("Ignoring Microsoft Store Python alias: %1").arg(python), "native-build");
                continue;
            }
#endif
            candidates << python;
        }
#ifdef Q_OS_WIN
        QStringList pythonBases;
        const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
        const QString programFiles = qEnvironmentVariable("ProgramFiles");
        const QString programFilesX86 = qEnvironmentVariable("ProgramFiles(x86)");
        if (!localAppData.isEmpty()) pythonBases << QDir(localAppData).filePath("Programs/Python");
        if (!programFiles.isEmpty()) pythonBases << programFiles;
        if (!programFilesX86.isEmpty()) pythonBases << programFilesX86;
        for (const auto& base : pythonBases) {
            const QDir dir(base);
            if (!dir.exists()) continue;
            QStringList pythonDirs = dir.entryList({"Python3*"}, QDir::Dirs | QDir::NoDotAndDotDot);
            std::sort(pythonDirs.begin(), pythonDirs.end(), std::greater<QString>());
            for (const auto& sub : pythonDirs)
                candidates << dir.filePath(sub + "/python.exe");
        }
#endif
        for (const auto& candidate : candidates) {
            if (isPython311Executable(candidate)) return QFileInfo(candidate).absoluteFilePath();
        }
        return {};
    }
    bool hasPython311() const {
        return !findPythonExecutable().isEmpty();
    }
    QString findVisualStudioDevCmd() const {
#ifdef Q_OS_WIN
        QStringList candidates;
        const QString programFilesX86 = qEnvironmentVariable("ProgramFiles(x86)");
        const QString programFiles = qEnvironmentVariable("ProgramFiles");
        if (!programFilesX86.isEmpty()) candidates << QDir(programFilesX86).filePath("Microsoft Visual Studio/Installer/vswhere.exe");
        if (!programFiles.isEmpty()) candidates << QDir(programFiles).filePath("Microsoft Visual Studio/Installer/vswhere.exe");
        const QString onPath = QStandardPaths::findExecutable("vswhere.exe");
        if (!onPath.isEmpty()) candidates.prepend(onPath);
        for (const auto& vswhere : candidates) {
            if (!QFileInfo::exists(vswhere)) continue;
            QProcess process;
            process.start(vswhere, {"-latest", "-products", "*", "-requires",
                                    "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"});
            if (process.waitForStarted(2000) && process.waitForFinished(5000) && process.exitCode() == 0) {
                const QString installPath = QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
                if (!installPath.isEmpty()) {
                    const QString devCmd = QDir(installPath).filePath("Common7/Tools/VsDevCmd.bat");
                    if (QFileInfo::exists(devCmd)) return QFileInfo(devCmd).absoluteFilePath();
                }
            }
        }
#endif
        return {};
    }
    bool hasVisualStudioCppToolchain() const {
#ifdef Q_OS_WIN
        if (!QStandardPaths::findExecutable("cl.exe").isEmpty()) return true;
        return !findVisualStudioDevCmd().isEmpty();
#else
        return true;
#endif
    }
    QString findGitExecutable() const {
        QString onPath = QStandardPaths::findExecutable("git.exe");
        if (onPath.isEmpty()) onPath = QStandardPaths::findExecutable("git");
        if (!onPath.isEmpty()) return onPath;
#ifdef Q_OS_WIN
        QStringList roots{qEnvironmentVariable("ProgramFiles"), qEnvironmentVariable("ProgramFiles(x86)")};
        const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
        if (!localAppData.isEmpty()) roots << QDir(localAppData).filePath("Programs");
        for (const auto& root : roots) {
            if (root.isEmpty()) continue;
            const QString candidate = QDir(root).filePath("Git/cmd/git.exe");
            if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
        }
#endif
        return {};
    }
    QString findGitBashExecutable() const {
#ifdef Q_OS_WIN
        const QString explicitBash = qEnvironmentVariable("BASH");
        if (!explicitBash.isEmpty() && QFileInfo::exists(explicitBash)) return explicitBash;
        QString onPath = QStandardPaths::findExecutable("bash.exe");
        if (onPath.isEmpty()) onPath = QStandardPaths::findExecutable("bash");
        if (!onPath.isEmpty()) return onPath;
        QStringList roots{qEnvironmentVariable("ProgramFiles"), qEnvironmentVariable("ProgramFiles(x86)")};
        const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
        if (!localAppData.isEmpty()) roots << QDir(localAppData).filePath("Programs");
        for (const auto& root : roots) {
            if (root.isEmpty()) continue;
            for (const char* rel : {"Git/bin/bash.exe", "Git/usr/bin/bash.exe"}) {
                const QString candidate = QDir(root).filePath(QLatin1String(rel));
                if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
            }
        }
        return {};
#else
        return QStandardPaths::findExecutable("bash");
#endif
    }
    bool hasGitBash() const {
        return !findGitBashExecutable().isEmpty();
    }
    QString findCargoToolExecutable(const QString& toolName) const {
        QString onPath = QStandardPaths::findExecutable(toolName + ".exe");
        if (onPath.isEmpty()) onPath = QStandardPaths::findExecutable(toolName);
        if (!onPath.isEmpty()) return onPath;
#ifdef Q_OS_WIN
        QStringList homes;
        const QString cargoHome = qEnvironmentVariable("CARGO_HOME");
        if (!cargoHome.isEmpty()) homes << cargoHome;
        const QString userProfile = qEnvironmentVariable("USERPROFILE");
        if (!userProfile.isEmpty()) homes << QDir(userProfile).filePath(".cargo");
        if (!QDir::homePath().isEmpty()) homes << QDir::home().filePath(".cargo");
        for (const auto& home : homes) {
            const QString candidate = QDir(home).filePath("bin/" + toolName + ".exe");
            if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
        }
#endif
        return {};
    }
    QStringList missingWindowsBuildToolLinks(bool includeSnes, bool includeGenesis = false) const {
        QStringList missing;
        if (!hasCMake321())
            missing << "<li><a href=\"https://cmake.org/download/\">CMake 3.21 or newer</a> (add it to PATH during setup).</li>";
        if (!hasVisualStudioCppToolchain())
            missing << "<li><a href=\"https://visualstudio.microsoft.com/visual-cpp-build-tools/\">Visual Studio 2022 Build Tools</a> (select <b>Desktop development with C++</b> and a Windows SDK).</li>";
        if (includeSnes || includeGenesis) {
            if (!hasPython311())
                missing << "<li><a href=\"https://www.python.org/downloads/windows/\">Python 3.11 or newer</a> (enable PATH in its installer).</li>";
            if (findGitExecutable().isEmpty())
                missing << "<li><a href=\"https://git-scm.com/download/win\">Git for Windows</a> (includes Git Bash).</li>";
            else if (includeSnes && !hasGitBash())
                missing << "<li><a href=\"https://git-scm.com/download/win\">Git Bash</a> (included with Git for Windows).</li>";
        }
        if (includeSnes) {
            if (findCargoToolExecutable("cargo").isEmpty() || findCargoToolExecutable("rustc").isEmpty())
                missing << "<li><a href=\"https://rustup.rs/\">Rustup</a> (install the stable Rust toolchain, including Cargo and rustc).</li>";
        }
        return missing;
    }
    QProcessEnvironment windowsNativeBuildEnvironment(QString& errorOut) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
#ifdef Q_OS_WIN
        if (QStandardPaths::findExecutable("cl.exe").isEmpty()) {
            const QString devCmd = findVisualStudioDevCmd();
            if (devCmd.isEmpty()) {
                errorOut = QStringLiteral("Visual Studio C++ x64 build tools (VsDevCmd.bat) could not be located.");
                return env;
            }
            if (!cachedVsBuildEnvReady_ || cachedVsDevCmdPath_ != devCmd) {
                QProcess proc;
                const QString comspec = qEnvironmentVariable("ComSpec", QStringLiteral("cmd.exe"));
                const QString nativeDevCmd = QDir::toNativeSeparators(devCmd);
                proc.setProgram(comspec);
                proc.setNativeArguments(
                    QStringLiteral("/d /s /c \"call \"%1\" -no_logo -arch=amd64 -host_arch=amd64 && set\"")
                        .arg(nativeDevCmd));
                proc.start();
                if (!proc.waitForStarted(5000) || !proc.waitForFinished(30000) || proc.exitCode() != 0) {
                    errorOut = QStringLiteral("Failed to load Visual Studio compiler environment from %1 (exit %2).")
                        .arg(nativeDevCmd).arg(proc.exitCode());
                    return env;
                }
                QProcessEnvironment parsed;
                const QStringList lines = QString::fromLocal8Bit(proc.readAllStandardOutput()).split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
                for (const QString& line : lines) {
                    const int eq = line.indexOf(QLatin1Char('='));
                    if (eq <= 0) continue;
                    parsed.insert(line.left(eq), line.mid(eq + 1));
                }
                if (parsed.value(QStringLiteral("PATH")).isEmpty() && parsed.value(QStringLiteral("Path")).isEmpty()) {
                    errorOut = QStringLiteral("Visual Studio compiler environment did not report PATH.");
                    return env;
                }
                cachedVsBuildEnv_ = parsed;
                cachedVsDevCmdPath_ = devCmd;
                cachedVsBuildEnvReady_ = true;
                writeDiagnosticMessage(QString("Loaded Visual Studio x64 build environment from %1").arg(devCmd), "native-build");
            }
            env = cachedVsBuildEnv_;
        }

        // Preserve Visual Studio's link.exe ahead of Git's usr/bin/link.exe, and
        // ensure CMake, Python, Git, and Cargo are reachable even when launched from Explorer.
        QStringList leadingPaths;
        const QString python = findPythonExecutable();
        if (!python.isEmpty()) leadingPaths << QDir::toNativeSeparators(QFileInfo(python).absolutePath());
        QStringList trailingPaths;
        const QString cmake = findCMakeExecutable();
        if (!cmake.isEmpty()) trailingPaths << QDir::toNativeSeparators(QFileInfo(cmake).absolutePath());
        const QString git = findGitExecutable();
        if (!git.isEmpty()) {
            const QDir gitCmdDir(QFileInfo(git).absolutePath());
            trailingPaths << QDir::toNativeSeparators(gitCmdDir.absolutePath());
            if (gitCmdDir.dirName().compare(QStringLiteral("cmd"), Qt::CaseInsensitive) == 0) {
                QDir gitRoot = gitCmdDir;
                if (gitRoot.cdUp() && gitRoot.exists(QStringLiteral("bin")))
                    trailingPaths << QDir::toNativeSeparators(gitRoot.filePath(QStringLiteral("bin")));
            }
        }
        const QString cargo = findCargoToolExecutable(QStringLiteral("cargo"));
        if (!cargo.isEmpty()) trailingPaths << QDir::toNativeSeparators(QFileInfo(cargo).absolutePath());

        const QString existingPath = env.contains(QStringLiteral("Path"))
            ? env.value(QStringLiteral("Path"))
            : env.value(QStringLiteral("PATH"));
        QStringList combined;
        combined << leadingPaths;
        for (const QString& raw : existingPath.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            QString clean = raw.trimmed();
            if (clean.startsWith(QLatin1Char('"')) && clean.endsWith(QLatin1Char('"')) && clean.size() >= 2)
                clean = clean.mid(1, clean.size() - 2);
            while (clean.endsWith(QLatin1Char('\\')) || clean.endsWith(QLatin1Char('/'))) clean.chop(1);
            if (clean.isEmpty()) continue;
            if (clean.endsWith(QStringLiteral("\\Git\\usr\\bin"), Qt::CaseInsensitive) ||
                clean.endsWith(QStringLiteral("/Git/usr/bin"), Qt::CaseInsensitive))
                continue;
            combined << clean;
        }
        combined << trailingPaths;
        QStringList deduped;
        QSet<QString> seen;
        for (QString entry : combined) {
            while (entry.endsWith(QLatin1Char('\\')) || entry.endsWith(QLatin1Char('/'))) entry.chop(1);
            if (entry.isEmpty()) continue;
            const QString key = entry.toLower();
            if (!seen.contains(key)) {
                seen.insert(key);
                deduped << entry;
            }
        }
        const QString joined = deduped.join(QLatin1Char(';'));
        env.remove(QStringLiteral("PATH"));
        env.insert(QStringLiteral("Path"), joined);
        env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
#else
        Q_UNUSED(errorOut);
#endif
        return env;
    }
    bool launchWindowsNativeBuildSetup(const QString& gameId, bool buildAll,
                                       bool includeSnes, bool decompileOnly,
                                       bool includeGenesis = false) {
#ifdef Q_OS_WIN
        const QString support = supportRoot();
        const QString script = support.isEmpty() ? QString() : support + "/scripts/windows-build-native.ps1";
        QString powershell = QStandardPaths::findExecutable("powershell.exe");
        if (powershell.isEmpty()) {
            const QString systemPowerShell = QDir(qEnvironmentVariable("SystemRoot"))
                .filePath("System32/WindowsPowerShell/v1.0/powershell.exe");
            if (QFileInfo::exists(systemPowerShell)) powershell = systemPowerShell;
        }
        if (support.isEmpty() || !QFileInfo::exists(script)) {
            QMessageBox::critical(this, "Windows build helper unavailable",
                "The installed Windows build helper is missing from the Retro Roulette support files. Rebuild or reinstall the complete Windows package; the standalone executable alone is not sufficient.");
            return false;
        }
        if (powershell.isEmpty()) {
            QMessageBox::critical(this, "Windows PowerShell unavailable",
                "Windows PowerShell could not be found on PATH or under the Windows system directory.");
            return false;
        }
        if (nativeBuildSetupProcess_ && nativeBuildSetupProcess_->state() != QProcess::NotRunning) {
            statusBar()->showMessage("A native build is already running in its separate build window.", 10000);
            return true;
        }
        QStringList arguments{"-NoLogo", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script,
                              "-Launcher", QCoreApplication::applicationFilePath()};
        if (buildAll) arguments << "-BuildAll";
        else arguments << "-GameId" << gameId;
        if (includeSnes) arguments << "-IncludeSnes";
        if (includeGenesis) arguments << "-IncludeGenesis";
        if (decompileOnly) arguments << "-DecompileOnly";
        auto* setupProcess = new QProcess(this);
        nativeBuildSetupProcess_ = setupProcess;
        setupProcess->setProgram(powershell);
        setupProcess->setArguments(arguments);
        setupProcess->setProcessChannelMode(QProcess::ForwardedChannels);
        setupProcess->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* createArgs) {
            // Give PowerShell the new console's standard handles, rather than QProcess pipes.
            createArgs->flags &= ~CREATE_NO_WINDOW;
            createArgs->flags |= CREATE_NEW_CONSOLE;
            createArgs->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
        });
        connect(setupProcess, &QProcess::started, this, [this, setupProcess, powershell, script] {
            writeDiagnosticMessage(QString("Native-build setup started (pid %1); PowerShell: %2; helper: %3")
                .arg(setupProcess->processId()).arg(powershell, script), "native-build");
        });
        connect(setupProcess, &QProcess::errorOccurred, this, [this, setupProcess](QProcess::ProcessError error) {
            writeDiagnosticMessage(QString("PowerShell setup process error %1: %2")
                .arg(static_cast<int>(error)).arg(setupProcess->errorString()), "native-build", true);
            if (error != QProcess::FailedToStart) return;
            if (nativeBuildSetupProcess_ == setupProcess) nativeBuildSetupProcess_.clear();
            QMessageBox::critical(this, "Could not open PowerShell",
                "Retro Roulette could not open the Windows build window. Check that Windows PowerShell is available and retry.");
            setupProcess->deleteLater();
        });
        connect(setupProcess, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this, setupProcess](int exitCode, QProcess::ExitStatus exitStatus) {
            writeDiagnosticMessage(QString("PowerShell native-build workflow finished: %1, exit code %2")
                .arg(exitStatus == QProcess::NormalExit ? QStringLiteral("normal exit") : QStringLiteral("crashed"))
                .arg(exitCode), "native-build", exitStatus != QProcess::NormalExit || exitCode != 0);
            if (nativeBuildSetupProcess_ == setupProcess) nativeBuildSetupProcess_.clear();
            games_.clear();
            useSelection_.clear();
            loadLibrary();
            refreshTable();
            statusBar()->showMessage(exitStatus == QProcess::NormalExit && exitCode == 0
                ? "Native build workflow finished. The library has been refreshed."
                : "Native build workflow failed. See the native-build transcript in AppData.", 15000);
            setupProcess->deleteLater();
        });
        writeDiagnosticMessage(QString("Launching native build: %1")
            .arg(buildAll ? QStringLiteral("all games") : gameId), "native-build");
        setupProcess->start();
        statusBar()->showMessage("Native build setup is opening in a separate PowerShell window. Retro Roulette will remain open.", 10000);
        return true;
#else
        Q_UNUSED(gameId);
        Q_UNUSED(buildAll);
        Q_UNUSED(includeSnes);
        Q_UNUSED(decompileOnly);
        Q_UNUSED(includeGenesis);
        return false;
#endif
    }
    void showWindowsBuildToolsDialog(const QStringList& missing) {
        QDialog dialog(this);
        dialog.setWindowTitle("Build tools required");
        dialog.resize(560, 330);
        auto* layout = new QVBoxLayout(&dialog);
        auto* explanation = new QLabel(
            "The launcher is ready, but native game builds compile ROM-specific code locally. The compiler toolchain is a separate, large Windows installation and is not bundled in the portable ZIP.");
        explanation->setWordWrap(true);
        layout->addWidget(explanation);
        auto* list = new QLabel("<b>Install the missing tools:</b><ul>" + missing.join(QString()) + "</ul>");
        list->setTextFormat(Qt::RichText);
        list->setTextInteractionFlags(Qt::TextBrowserInteraction);
        list->setOpenExternalLinks(true);
        list->setWordWrap(true);
        layout->addWidget(list);
        auto* next = new QLabel("After installing them, click BUILD NATIVE again.");
        next->setWordWrap(true);
        layout->addWidget(next);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        layout->addWidget(buttons);
        dialog.exec();
    }

    struct QueuedBuild {
        std::string id;
        bool decompileOnly = false;
    };

    CompileManagerWindow* ensureCompileManager() {
        if (!compileManager_) {
            compileManager_ = new CompileManagerWindow(this);
            compileManager_->setMaxSimultaneous(maxSimultaneousBuilds_);
            compileManager_->onConcurrencyChanged = [this](int count) {
                maxSimultaneousBuilds_ = std::clamp(count, 1, kMaxSimultaneousBuilds);
                QSettings settings;
                settings.setValue("library/maxSimultaneousBuilds", maxSimultaneousBuilds_);
                settings.sync();
                pumpBuildQueue();
                updateBuildButtonsState();
            };
            compileManager_->onStateChanged = [this] {
                updateBuildButtonsState();
            };
        }
        return compileManager_;
    }

    int countOutdatedBuilds() const {
        int outdated = 0;
        for (const auto& game : games_) {
            const bool hasExecutable = !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            if (hasExecutable && !nativeBuildIsCurrent(game)) ++outdated;
        }
        return outdated;
    }

    int countMissingBuilds() const {
        int missing = 0;
        for (const auto& game : games_) {
            const bool hasExecutable = !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            if (!hasExecutable) ++missing;
        }
        return missing;
    }

    void updateBuildButtonsState() {
        if (shuttingDown_ || updatingBuildButtons_) return;
        updatingBuildButtons_ = true;
        const int outdated = countOutdatedBuilds();
        const int missing = countMissingBuilds();
        const int active = compileManager_ ? compileManager_->activeCount() : static_cast<int>(buildAllActive_);
        const int queued = static_cast<int>(buildQueue_.size());
        const int totalBusy = active + queued;
        if (compileManager_) compileManager_->setQueuedCount(queued);
        if (compileWindowButton_) {
            compileWindowButton_->setText(totalBusy > 0
                ? QString("COMPILES (%1)").arg(totalBusy)
                : QStringLiteral("COMPILES"));
        }
        if (updateOutdatedButton_) {
            updateOutdatedButton_->setText(outdated > 0
                ? QString("UPDATE OUTDATED (%1)").arg(outdated)
                : QStringLiteral("UPDATE OUTDATED"));
            updateOutdatedButton_->setEnabled(outdated > 0);
        }
        if (buildAllNativeButton_) {
            buildAllNativeButton_->setEnabled(!games_.empty());
        }
        if (buildAllAction_) {
            buildAllAction_->setEnabled(!games_.empty());
        }
        if (buildMissingAction_) {
            buildMissingAction_->setText(missing > 0
                ? QString("Build Missing (%1)").arg(missing)
                : QStringLiteral("Build Missing"));
            buildMissingAction_->setEnabled(missing > 0);
        }
        updatingBuildButtons_ = false;
    }

    bool isGameQueuedForBuild(const std::string& id) const {
        return std::any_of(buildQueue_.begin(), buildQueue_.end(), [&](const QueuedBuild& item) {
            return item.id == id;
        });
    }

    void enqueueBuild(const std::string& id, bool decompileOnly) {
        auto* game = findGame(id);
        if (!game) return;
        if (compileManager_ && compileManager_->isGameBuilding(id)) {
            compileManager_->focusRunningOrFinishedGame(id);
            statusBar()->showMessage(qs(game->title) + " is already compiling.", 4000);
            return;
        }
        if (isGameQueuedForBuild(id)) {
            if (compileManager_) compileManager_->showAndRaise();
            statusBar()->showMessage(qs(game->title) + " is already queued for compilation.", 4000);
            return;
        }
        buildQueue_.push_back({id, decompileOnly});
        if (!nativeBuildWorkerMode_) ensureCompileManager()->showAndRaise();
        pumpBuildQueue();
    }

    void buildNativeSnes(const std::string& id, bool decompileOnly,
                         std::function<void(bool, const QString&)> onJobFinished) {
        auto* game = findGame(id);
        if (!game) {
            if (onJobFinished) onJobFinished(false, QStringLiteral("Game is no longer in library."));
            return;
        }
        const QString gameTitle = qs(game->title);
        const QString appSupport = supportRoot();
        const QString framework = snesrecompRoot();
        const QString helper = appSupport + "/scripts/build_snes.py";
        auto failBeforeStart = [this, &onJobFinished](const QString& title, const QString& message) {
            if (!batchSummaryPending_ && !nativeBuildWorkerMode_) QMessageBox::critical(this, title, message);
            if (onJobFinished) onJobFinished(false, message);
        };
        if (appSupport.isEmpty() || !QFileInfo::exists(helper) || framework.isEmpty()) {
            failBeforeStart("SNES build support missing",
                "The pinned SNESRecomp sources or build helper could not be found. If building from source, run `git submodule update --init --recursive third_party/snesrecomp`, then reconfigure and rebuild. For an installed app, reinstall a package that includes SNESRecomp.");
            return;
        }
        const QString python = findPythonExecutable();
        if (python.isEmpty()) {
            failBeforeStart("Python 3 is required",
                "SNESRecomp needs Python 3 to generate native code from this ROM.");
            return;
        }
        const QString buildFlavor = buildFlavorFor(*game);
        const QString buildDirKey = buildFlavorDirectoryKey(buildFlavor);
        const QString buildDir = appDataRoot() + "/native-builds/" + qs(game->id) + "/" + buildDirKey;
        writeDiagnosticMessage(QString("SNES native build directory: %1").arg(buildDir), "native-build");
        pruneStaleNativeBuilds(qs(game->id), buildDirKey);
        if (!QDir().mkpath(buildDir)) {
            failBeforeStart("Could not prepare SNES build", "The private native-build directory could not be created.");
            return;
        }
        const QString resultPath = buildDir + "/retro-roulette-build-result.json";
        QFile::remove(resultPath);
        QString envError;
        const QProcessEnvironment buildEnv = windowsNativeBuildEnvironment(envError);
        if (!envError.isEmpty()) {
            writeDiagnosticMessage(envError, "native-build", true);
            failBeforeStart("Windows build environment error", envError);
            return;
        }

        auto* manager = ensureCompileManager();
        const QString explanation =
            "SNESRecomp creates a ROM-specific project under application data and generates code from your exact catalogued image. "
            "The first build needs Python 3, Git, Bash (Git Bash on Windows), CMake, a C/C++ toolchain, Rust/Cargo, and SDL build dependencies. "
            "On Linux, if Rust/Cargo is missing, Retro Roulette downloads and installs Rustup's minimal stable toolchain for your user; an internet connection is required.";
        const int tabId = manager->createTab(id, gameTitle, decompileOnly, explanation, !nativeBuildWorkerMode_);
        auto* process = new QProcess;
        manager->attachProcess(tabId, process);
        auto completionSent = std::make_shared<bool>(false);
        auto completeOnce = [completionSent, onJobFinished](bool ok, const QString& err) {
            if (*completionSent) return;
            *completionSent = true;
            if (onJobFinished) onJobFinished(ok, err);
        };
        connect(process, &QObject::destroyed, this, [completeOnce] {
            completeOnce(false, QStringLiteral("Build canceled."));
        });
        connect(process, &QProcess::readyReadStandardOutput, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardOutput();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "SNES build stdout");
        });
        connect(process, &QProcess::readyReadStandardError, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardError();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "SNES build stderr", true);
        });
        connect(process, &QProcess::errorOccurred, process, [manager, tabId, completeOnce](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            const QString message = "Could not start Python 3 for the SNESRecomp build.";
            writeDiagnosticMessage(message, "build", true);
            manager->finishTab(tabId, false, message);
            completeOnce(false, message);
        });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), process,
            [this, process, manager, tabId, completeOnce, gameId = id, resultPath, decompileOnly](int code, QProcess::ExitStatus status) {
                const QByteArray stdoutTail = process->readAllStandardOutput();
                const QByteArray stderrTail = process->readAllStandardError();
                manager->appendOutput(tabId, QString::fromLocal8Bit(stdoutTail));
                manager->appendOutput(tabId, QString::fromLocal8Bit(stderrTail));
                writeDiagnosticOutput(stdoutTail, "SNES build stdout");
                writeDiagnosticOutput(stderrTail, "SNES build stderr", true);
                const bool ok = status == QProcess::NormalExit && code == 0;
                writeDiagnosticMessage(QString("SNES build process finished: %1, exit code %2")
                    .arg(status == QProcess::NormalExit ? QStringLiteral("normal exit") : QStringLiteral("crashed"))
                    .arg(code), "build", !ok);
                QFile resultFile(resultPath);
                QJsonObject result;
                if (ok && resultFile.open(QIODevice::ReadOnly))
                    result = QJsonDocument::fromJson(resultFile.readAll()).object();
                if (!ok || result.isEmpty()) {
#ifdef Q_OS_WIN
                    const QString message = code == 9009
                        ? QStringLiteral("SNESRecomp could not find a required Windows command (exit 9009). Check the output above; install CMake, Python 3.11+, Git for Windows/Git Bash, Rust/Cargo, and the Visual Studio C++ workload, then relaunch from Developer PowerShell.")
                        : QString("SNESRecomp failed (exit %1). Check the output above for a missing tool or generation error.").arg(code);
#else
                    const QString message = QString("SNESRecomp failed (exit %1). Check the output above for a missing tool or generation error.").arg(code);
#endif
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                if (decompileOnly) {
                    const QString generated = result.value("generated").toString();
                    manager->finishTab(tabId, true, "Generation complete: " + generated);
                    if (!generated.isEmpty() && !nativeBuildWorkerMode_) QDesktopServices::openUrl(QUrl::fromLocalFile(generated));
                    completeOnce(true, QString());
                    return;
                }
                const QString executable = result.value("executable").toString();
                auto* builtGame = findGame(gameId);
                if (executable.isEmpty() || !QFileInfo::exists(executable) || !builtGame) {
                    const QString message = "Build finished but the SNES game executable could not be found.";
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                /* Never record a build the helper made with a different runtime
                 * patch than this launcher keys its build flavour to: it would
                 * show up as current and run code that predates this release. */
                const QString appliedPatch = result.value("framework_patch").toString();
                const QString appliedFingerprint = result.value("patch_fingerprint").toString();
                const rr::Game* applyingTo = findGame(gameId);
                const QString expectedFingerprint =
                    applyingTo ? patchFingerprintFor(*applyingTo) : QString();
                if (appliedPatch != snesPatchRevision() ||
                    (!appliedFingerprint.isEmpty() && applyingTo &&
                     appliedFingerprint != expectedFingerprint)) {
                    const QString message = QString(
                        "The SNES build helper applied runtime patch %1, but this launcher expects %2. "
                        "Reinstall or update Retro Roulette so its bundled scripts and binary match, then build again.")
                        .arg(appliedPatch.isEmpty() ? QStringLiteral("(unreported)") : appliedPatch,
                             snesPatchRevision()) +
                        (appliedFingerprint.isEmpty() || appliedFingerprint == expectedFingerprint
                             ? QString()
                             : QString(" Its per-title patch fingerprint was %1, this launcher expects %2.")
                                   .arg(appliedFingerprint, expectedFingerprint));
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                builtGame->executablePath = ss(QFileInfo(executable).absoluteFilePath());
                builtGame->buildFlavor = ss(buildFlavorFor(*builtGame));
                builtGame->buildStamp = ss(nativeBuildStampFor(*builtGame));
                builtGame->buildPatchIdentities =
                    ss(patchIdentitiesFor(*builtGame, result));
                builtGame->buildVersion = ss(requiredRunnerVersionFor(*builtGame));
                saveLibrary();
                refreshTable();
                manager->finishTab(tabId, true,
                    QString("Native SNES build complete (%1).").arg(qs(builtGame->buildVersion)));
                completeOnce(true, QString());
            });
        QStringList arguments{
            helper,
            "--rom", qs(game->romPath),
            "--projects-root", buildDir,
            "--framework-root", framework,
            /* One cache for the console, not one per build. The patched
             * framework is identical for every title -- the patches take the
             * framework path and nothing else -- so a per-build cache made each
             * title re-copy 483 files and re-apply thirty-odd patches. That
             * copy was a large share of a full-console rebuild. */
            "--framework-cache", appDataRoot() + "/framework-cache/snes",
#ifdef RR_SNESRECOMP_REF
            "--framework-ref", QStringLiteral(RR_SNESRECOMP_REF),
#else
            "--framework-ref", "80a41241e39bfffd384506fbe7ca65b386e03050",
#endif
            "--display-name", gameTitle,
            "--result", resultPath,
        };
        if (decompileOnly) arguments << "--generate-only";
        process->setProcessEnvironment(buildEnv);
        process->start(python, arguments);
    }

    void buildNativeGenesis(const std::string& id, bool decompileOnly,
                            std::function<void(bool, const QString&)> onJobFinished) {
        auto* game = findGame(id);
        if (!game) {
            if (onJobFinished) onJobFinished(false, QStringLiteral("Game is no longer in library."));
            return;
        }
        const QString gameTitle = qs(game->title);
        const QString appSupport = supportRoot();
        const QString engineRoot = segagenesisrecompRootFor(gameTitle);
        const QString engineRef = genesisEngineRefFor(gameTitle);
        const QString gameSourceRoot = sonicRecompSourceRoot(gameTitle);
        const QString helper = appSupport + "/scripts/build_genesis.py";
        auto failBeforeStart = [this, &onJobFinished](const QString& title, const QString& message) {
            if (!batchSummaryPending_ && !nativeBuildWorkerMode_) QMessageBox::critical(this, title, message);
            if (onJobFinished) onJobFinished(false, message);
        };
        if (appSupport.isEmpty() || !QFileInfo::exists(helper) || engineRoot.isEmpty() || gameSourceRoot.isEmpty()) {
            failBeforeStart("Genesis build support missing",
                "The pinned segagenesisrecomp engine, Sonic adapter sources, or build helper could not be found. Run `python3 scripts/build.py --init-submodules`, then reconfigure and rebuild.");
            return;
        }
        const QString python = findPythonExecutable();
        if (python.isEmpty()) {
            failBeforeStart("Python 3 is required",
                "Genesis recompilation builds need Python 3 to stage and configure this ROM.");
            return;
        }
        const QString buildFlavor = buildFlavorFor(*game);
        const QString buildDirKey = buildFlavorDirectoryKey(buildFlavor);
        const QString buildDir = appDataRoot() + "/native-builds/" + qs(game->id) + "/" + buildDirKey;
        writeDiagnosticMessage(QString("Genesis native build directory: %1").arg(buildDir), "native-build");
        pruneStaleNativeBuilds(qs(game->id), buildDirKey);
        if (!QDir().mkpath(buildDir)) {
            failBeforeStart("Could not prepare Genesis build", "The private native-build directory could not be created.");
            return;
        }
        const QString resultPath = buildDir + "/retro-roulette-build-result.json";
        QFile::remove(resultPath);
        QString envError;
        const QProcessEnvironment buildEnv = windowsNativeBuildEnvironment(envError);
        if (!envError.isEmpty()) {
            writeDiagnosticMessage(envError, "native-build", true);
            failBeforeStart("Windows build environment error", envError);
            return;
        }

        auto* manager = ensureCompileManager();
        const QString explanation =
            "segagenesisrecomp stages a ROM-specific Sonic project under application data from your exact catalogued image. "
            "Builds require Python 3, CMake, a C/C++ toolchain, Git, and SDL2 development libraries on Linux.";
        const int tabId = manager->createTab(id, gameTitle, decompileOnly, explanation, !nativeBuildWorkerMode_);
        auto* process = new QProcess;
        manager->attachProcess(tabId, process);
        auto completionSent = std::make_shared<bool>(false);
        auto completeOnce = [completionSent, onJobFinished](bool ok, const QString& err) {
            if (*completionSent) return;
            *completionSent = true;
            if (onJobFinished) onJobFinished(ok, err);
        };
        connect(process, &QObject::destroyed, this, [completeOnce] {
            completeOnce(false, QStringLiteral("Build canceled."));
        });
        connect(process, &QProcess::readyReadStandardOutput, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardOutput();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "Genesis build stdout");
        });
        connect(process, &QProcess::readyReadStandardError, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardError();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "Genesis build stderr", true);
        });
        connect(process, &QProcess::errorOccurred, process, [manager, tabId, completeOnce](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            const QString message = "Could not start Python 3 for the Genesis build.";
            writeDiagnosticMessage(message, "build", true);
            manager->finishTab(tabId, false, message);
            completeOnce(false, message);
        });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), process,
            [this, process, manager, tabId, completeOnce, gameId = id, resultPath, decompileOnly](int code, QProcess::ExitStatus status) {
                const QByteArray stdoutTail = process->readAllStandardOutput();
                const QByteArray stderrTail = process->readAllStandardError();
                manager->appendOutput(tabId, QString::fromLocal8Bit(stdoutTail));
                manager->appendOutput(tabId, QString::fromLocal8Bit(stderrTail));
                writeDiagnosticOutput(stdoutTail, "Genesis build stdout");
                writeDiagnosticOutput(stderrTail, "Genesis build stderr", true);
                const bool ok = status == QProcess::NormalExit && code == 0;
                writeDiagnosticMessage(QString("Genesis build process finished: %1, exit code %2")
                    .arg(status == QProcess::NormalExit ? QStringLiteral("normal exit") : QStringLiteral("crashed"))
                    .arg(code), "build", !ok);
                QFile resultFile(resultPath);
                QJsonObject result;
                if (ok && resultFile.open(QIODevice::ReadOnly))
                    result = QJsonDocument::fromJson(resultFile.readAll()).object();
                if (!ok || result.isEmpty()) {
                    const QString message = QString("Genesis recompilation build failed (exit %1). Check the output above for a missing tool or build error.").arg(code);
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                if (decompileOnly) {
                    const QString generated = result.value("generated").toString();
                    manager->finishTab(tabId, true, "Configuration complete: " + generated);
                    if (!generated.isEmpty() && !nativeBuildWorkerMode_) QDesktopServices::openUrl(QUrl::fromLocalFile(generated));
                    completeOnce(true, QString());
                    return;
                }
                const QString executable = result.value("executable").toString();
                auto* builtGame = findGame(gameId);
                if (executable.isEmpty() || !QFileInfo::exists(executable) || !builtGame) {
                    const QString message = "Build finished but the Genesis game executable could not be found.";
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                const QString appliedPatch = result.value("genesis_patch").toString();
                if (appliedPatch != genesisPatchRevision()) {
                    const QString message = QString(
                        "The Genesis build helper applied runtime patch %1, but this launcher expects %2. "
                        "Reinstall or update Retro Roulette so its bundled scripts and binary match, then build again.")
                        .arg(appliedPatch.isEmpty() ? QStringLiteral("(unreported)") : appliedPatch, genesisPatchRevision());
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                /* Same guard as SNES, for the same reason: a helper too old to
                 * know this launcher's patch scopes would record a build that
                 * shows as current while running code from before the fix. */
                const QString appliedFingerprint = result.value("patch_fingerprint").toString();
                if (!appliedFingerprint.isEmpty() &&
                    appliedFingerprint != patchFingerprintFor(*builtGame)) {
                    const QString message = QString(
                        "The Genesis build helper reported per-title patch fingerprint %1, but this "
                        "launcher expects %2. Reinstall or update Retro Roulette so its bundled "
                        "scripts and binary match, then build again.")
                        .arg(appliedFingerprint, patchFingerprintFor(*builtGame));
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                builtGame->executablePath = ss(QFileInfo(executable).absoluteFilePath());
                builtGame->buildFlavor = ss(buildFlavorFor(*builtGame));
                builtGame->buildStamp = ss(nativeBuildStampFor(*builtGame));
                builtGame->buildPatchIdentities =
                    ss(patchIdentitiesFor(*builtGame, result));
                builtGame->buildVersion = ss(requiredRunnerVersionFor(*builtGame));
                saveLibrary();
                refreshTable();
                manager->finishTab(tabId, true,
                    QString("Native Genesis build complete (%1).").arg(qs(builtGame->buildVersion)));
                completeOnce(true, QString());
            });
        QStringList arguments{
            helper,
            "--rom", qs(game->romPath),
            "--title", gameTitle,
            "--projects-root", buildDir,
            "--engine-root", engineRoot,
            "--game-source-root", gameSourceRoot,
            "--engine-ref", engineRef,
            "--result", resultPath,
        };
        if (decompileOnly) arguments << "--generate-only";
        process->setProcessEnvironment(buildEnv);
        process->start(python, arguments);
    }

    /* Run a built game for thirty seconds with the runner's diagnostics on and
     * report what it did, without asking the player to play it. Everything this
     * prints comes from the framework's own traces, and the verdict is the same
     * NativeRunTriage the roulette writes at the end of a stage, so a self-test
     * and a real run answer the same question the same way.
     *
     * A game that needs input to get anywhere will sit on its title screen for
     * those thirty seconds; that still separates "boots and runs" from "stuck",
     * "off the rails" and "sound handshake dead", which is what it is for. */
    void selfTestGame(const std::string& id) {
        auto* game = findGame(id);
        if (!game) {
            QMessageBox::information(this, "Self-test", "This game is no longer in the library.");
            return;
        }
        const QString executable = qs(game->executablePath);
        if (executable.isEmpty() || !QFileInfo::exists(executable) || !nativeBuildIsCurrent(*game)) {
            QMessageBox::warning(this, "Self-test",
                "Build this game first: SELF-TEST runs the compiled runner, so it needs a current build.");
            return;
        }
        auto* dialog = new QDialog(this);
        dialog->setWindowTitle("Retro Roulette · Self-test");
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        auto* layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(18, 16, 18, 16);
        auto* caption = new QLabel(QString("Testing %1. Leave it alone; the game window may appear.")
                                       .arg(qs(game->title)), dialog);
        caption->setWordWrap(true);
        auto* view = new QPlainTextEdit(dialog);
        view->setReadOnly(true);
        view->setMinimumSize(660, 300);
        auto* close = new QPushButton("CLOSE", dialog);
        layout->addWidget(caption);
        layout->addWidget(view);
        layout->addWidget(close, 0, Qt::AlignRight);
        connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
        dialog->show();

        /* A build can be healthy and still fail, so the test runs the runner
         * more than once: the default configuration, then the two framework
         * switches that move how the CPU and the sound CPU see each other's
         * ports. A title that uploads a sound driver and then waits for it
         * forever is exactly the shape an ordering fault takes, and one
         * self-test now tells the two apart without touching a build.
         *
         * Each pass is capped and each verdict is printed as it lands, so the
         * log reads as three answers rather than one blob. */
        struct Variant { const char* label; const char* name; const char* value; };
        const Variant variants[] = {
            { "default", nullptr, nullptr },
            { "no access-exact SPC timing", "SNESRECOMP_SPC_ACCESS_CYCLES", "0" },
            { "master-clock SPC timeline", "SNESRECOMP_APU_MASTER_CLOCK", "1" },
        };
        const int variantCount = game->console == "SNES" ? 3 : 1;
        const int passSeconds = 20;

        auto index = std::make_shared<int>(0);
        auto results = std::make_shared<QStringList>();
        auto next = std::make_shared<std::function<void()>>();

        *next = [this, dialog, executable, view, caption, index, results, next,
                 variants, variantCount, passSeconds, romPath = qs(game->romPath)] {
            if (*index >= variantCount) {
                caption->setText("Finished. Every verdict above is in the support log.");
                for (const QString& line : *results)
                    writeDiagnosticMessage(line, "selftest");
                *next = std::function<void()>();
                return;
            }
            const Variant& variant = variants[*index];
            const int pass = *index + 1;
            ++*index;
            caption->setText(QString("Pass %1 of %2: %3. Leave it alone; the game window may appear.")
                                 .arg(pass).arg(variantCount).arg(QLatin1String(variant.label)));

            auto triage = std::make_shared<NativeRunTriage>();
            auto* process = new QProcess(dialog);
            QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
            environment.insert(QStringLiteral("RR_VERBOSE"), QStringLiteral("1"));
            if (variant.name)
                environment.insert(QLatin1String(variant.name), QLatin1String(variant.value));
            process->setProcessEnvironment(environment);
            process->setWorkingDirectory(QFileInfo(executable).absolutePath());
            auto collect = [triage, view](const QByteArray& chunk) {
                for (const QByteArray& raw : chunk.split('\n')) {
                    const QString line = QString::fromUtf8(raw).trimmed();
                    if (line.isEmpty()) continue;
                    triage->feed(line);
                    if (line.contains(QStringLiteral("[apu_hs]")) ||
                        line.contains(QStringLiteral("[heartbeat]")) ||
                        line.contains(QStringLiteral("frame service:")))
                        view->appendPlainText(line.left(200));
                }
            };
            connect(process, &QProcess::readyReadStandardError, dialog,
                    [process, collect] { collect(process->readAllStandardError()); });
            connect(process, &QProcess::readyReadStandardOutput, dialog,
                    [process, collect] { collect(process->readAllStandardOutput()); });
            connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), dialog,
                    [triage, view, results, next, pass, variantCount, label = QString::fromLatin1(variant.label)](
                        int exitCode, QProcess::ExitStatus status) {
                        const QString summary = triage->summary();
                        view->appendPlainText(QStringLiteral("\n--- pass of %1/%2 (%3), exit %4")
                                                  .arg(pass).arg(variantCount).arg(label).arg(exitCode));
                        view->appendPlainText(summary);
                        for (const QString& line : summary.split(QLatin1Char('\n')))
                            results->append(QStringLiteral("[selftest] %1: %2").arg(label, line));
                        results->append(QStringLiteral("[selftest] %1: %2")
                                            .arg(label, status == QProcess::NormalExit
                                                            ? QStringLiteral("exited normally")
                                                            : QStringLiteral("crashed")));
                        (*next)();
                    });
            QTimer::singleShot(passSeconds * 1000, process, [process] {
                if (process->state() != QProcess::NotRunning) process->kill();
            });
            writeDiagnosticMessage(QStringLiteral("Self-test pass %1/%2 for %3: %4")
                                       .arg(pass).arg(variantCount).arg(executable,
                                           QLatin1String(variant.label)),
                                   "selftest");
            process->start(executable, {romPath});
        };
        (*next)();
    }

    /* A Game Boy cartridge is built by scripts/build_gb.py against the pinned
     * gbcllr engine. There is no CMake project of this launcher's own in the
     * path: the helper stages a one-game consumer project under the private
     * build directory, verifies the cartridge by SHA-256, configures with
     * GAME=<slug> and compiles. It then reports the built runner and a short
     * smoke run in a result file, which is what this launcher stores.
     *
     * This is deliberately its own path. Before it existed, a GB title reached
     * the NES branch below -- `console` was never consulted there -- and the
     * NES recompiler was handed a Game Boy image, failed at
     * third_party/nesrecomp/runner/cyc/project.cmake, and the launcher reported
     * it as an unsupported NES mapper. A cartridge must never be described to
     * the player as a mapper problem when the wrong engine was asked to read it.
     */
    void buildNativeGameBoy(const std::string& id, bool decompileOnly,
                            std::function<void(bool, const QString&)> onJobFinished) {
        auto* game = findGame(id);
        if (!game) {
            if (onJobFinished) onJobFinished(false, QStringLiteral("Game is no longer in library."));
            return;
        }
        const QString gameTitle = qs(game->title);
        auto failBeforeStart = [this, &onJobFinished](const QString& title, const QString& message) {
            if (!batchSummaryPending_ && !nativeBuildWorkerMode_) QMessageBox::critical(this, title, message);
            if (onJobFinished) onJobFinished(false, message);
        };
        const QString helper = supportRoot() + "/scripts/build_gb.py";
        if (supportRoot().isEmpty() || !QFileInfo::exists(helper)) {
            failBeforeStart("Game Boy build support missing",
                "scripts/build_gb.py could not be found. Reinstall or update Retro Roulette, then build again.");
            return;
        }
        if (gameboyRoot().isEmpty()) {
            failBeforeStart("Game Boy engine missing",
                "The pinned gbcllr engine was not found. Run `python3 scripts/build.py --init-submodules`, "
                "then reconfigure and rebuild.");
            return;
        }
        const QString python = findPythonExecutable();
        if (python.isEmpty()) {
            failBeforeStart("Python 3 is required",
                "Game Boy recompilation builds need Python 3 to stage and configure this cartridge.");
            return;
        }
        const QString buildFlavor = buildFlavorFor(*game);
        const QString buildDirKey = buildFlavorDirectoryKey(buildFlavor);
        const QString buildDir = appDataRoot() + "/native-builds/" + qs(game->id) + "/" + buildDirKey;
        writeDiagnosticMessage(QString("Game Boy native build directory: %1").arg(buildDir), "native-build");
        pruneStaleNativeBuilds(qs(game->id), buildDirKey);
        /* No resetBuildDirectoryIfCMakeSourceMoved() call here, and that is
         * deliberate. That guard exists for the NES path, where the CMake source
         * is one fixed framework checkout shared by every build directory, so a
         * moved checkout leaves a cache pointing at nothing.
         * The GB CMake source is a consumer project the helper stages *inside*
         * this directory, and the helper re-writes it -- including its engine
         * symlink -- on every run, so it cannot be stale. The flavour already
         * keys the directory to the engine pin and the helper's revision. */
        if (!QDir().mkpath(buildDir)) {
            failBeforeStart("Could not prepare Game Boy build", "The private native-build directory could not be created.");
            return;
        }
        /* One compiled engine serves every Game Boy cartridge of one engine
         * revision: a fresh engine tree is about a minute and a half and each
         * extra cartridge about ten seconds, so six private trees paid that
         * minute and a half six times. The tree therefore lives beside the
         * per-game build directories rather than inside one. The helper keys it
         * by engine revision and configuration, so a title built later joins the
         * tree instead of replacing it; this launcher's --rom argument is what
         * picks the cartridge out of the shared runner.
         *
         * The per-game directory above is still the session boundary: its result
         * file, and the profile in appDataRoot()/gameboy/<id>, are untouched. */
        pruneSupersededGameboyTrees();
        const QString sharedRoot = appDataRoot() + "/gb-engine-cache";
        const QString resultPath = buildDir + "/retro-roulette-build-result.json";
        QFile::remove(resultPath);
        QString envError;
        const QProcessEnvironment buildEnv = windowsNativeBuildEnvironment(envError);
        if (!envError.isEmpty()) {
            writeDiagnosticMessage(envError, "native-build", true);
            failBeforeStart("Build environment error", envError);
            return;
        }

        auto* manager = ensureCompileManager();
        const QString explanation =
            "gbcllr recompiles this cartridge's 8-bit code into a native program, verified against its exact "
            "SHA-256. Builds require Python 3, CMake 3.24+, Ninja, a C/C++ toolchain, and SDL2 and OpenGL "
            "development libraries on Linux.";
        const int tabId = manager->createTab(id, gameTitle, decompileOnly, explanation, !nativeBuildWorkerMode_);
        auto* process = new QProcess;
        manager->attachProcess(tabId, process);
        auto completionSent = std::make_shared<bool>(false);
        auto completeOnce = [completionSent, onJobFinished](bool ok, const QString& err) {
            if (*completionSent) return;
            *completionSent = true;
            if (onJobFinished) onJobFinished(ok, err);
        };
        connect(process, &QObject::destroyed, this, [completeOnce] {
            completeOnce(false, QStringLiteral("Build canceled."));
        });
        connect(process, &QProcess::readyReadStandardOutput, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardOutput();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "GB build stdout");
        });
        connect(process, &QProcess::readyReadStandardError, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardError();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "GB build stderr", true);
        });
        connect(process, &QProcess::errorOccurred, process, [manager, tabId, completeOnce](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            const QString message = "Could not start Python 3 for the Game Boy build.";
            writeDiagnosticMessage(message, "build", true);
            manager->finishTab(tabId, false, message);
            completeOnce(false, message);
        });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), process,
            [this, process, manager, tabId, completeOnce, gameId = id, resultPath, decompileOnly](int code, QProcess::ExitStatus status) {
                const QByteArray stdoutTail = process->readAllStandardOutput();
                const QByteArray stderrTail = process->readAllStandardError();
                manager->appendOutput(tabId, QString::fromLocal8Bit(stdoutTail));
                manager->appendOutput(tabId, QString::fromLocal8Bit(stderrTail));
                writeDiagnosticOutput(stdoutTail, "GB build stdout");
                writeDiagnosticOutput(stderrTail, "GB build stderr", true);
                const bool ok = status == QProcess::NormalExit && code == 0;
                writeDiagnosticMessage(QString("Game Boy build process finished: %1, exit code %2")
                    .arg(status == QProcess::NormalExit ? QStringLiteral("normal exit") : QStringLiteral("crashed"))
                    .arg(code), "build", !ok);
                QFile resultFile(resultPath);
                QJsonObject result;
                if (ok && resultFile.open(QIODevice::ReadOnly))
                    result = QJsonDocument::fromJson(resultFile.readAll()).object();
                if (!ok || result.isEmpty()) {
                    const QString message = QString("Game Boy recompilation build failed (exit %1). Check the output above for a missing tool or build error.").arg(code);
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                if (decompileOnly) {
                    const QString generated = result.value("generated").toString();
                    manager->finishTab(tabId, true, "Configuration complete: " + generated);
                    if (!generated.isEmpty() && !nativeBuildWorkerMode_) QDesktopServices::openUrl(QUrl::fromLocalFile(generated));
                    completeOnce(true, QString());
                    return;
                }
                const QString executable = result.value("executable").toString();
                auto* builtGame = findGame(gameId);
                if (executable.isEmpty() || !QFileInfo::exists(executable) || !builtGame) {
                    const QString message = "Build finished but the Game Boy runner could not be found.";
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                /* The helper reports the engine pin it built against. A
                 * mismatch means the bundled script and this binary disagree,
                 * and a build that silently uses the wrong engine is exactly
                 * the failure this project cannot afford. */
                const QString engineRef = result.value("engine_ref").toString();
                if (!engineRef.isEmpty() && engineRef != gameboyEngineRef()) {
                    const QString message = QString(
                        "The Game Boy build helper used engine %1, but this launcher expects %2. "
                        "Reinstall or update Retro Roulette so its bundled scripts and binary match, then build again.")
                        .arg(engineRef, gameboyEngineRef());
                    manager->finishTab(tabId, false, message);
                    completeOnce(false, message);
                    return;
                }
                builtGame->executablePath = ss(QFileInfo(executable).absoluteFilePath());
                builtGame->buildFlavor = ss(buildFlavorFor(*builtGame));
                builtGame->buildStamp = ss(nativeBuildStampFor(*builtGame));
                builtGame->buildPatchIdentities = ss(patchIdentitiesFor(*builtGame, result));
                builtGame->buildVersion = ss(requiredRunnerVersionFor(*builtGame));
                saveLibrary();
                refreshTable();
                manager->finishTab(tabId, true,
                    QString("Native Game Boy build complete (%1).").arg(qs(builtGame->buildVersion)));
                completeOnce(true, QString());
            });
        QStringList arguments{
            helper,
            "--rom", qs(game->romPath),
            "--title", gameTitle,
            "--projects-root", buildDir,
            "--shared-root", sharedRoot,
            "--result", resultPath,
        };
        if (decompileOnly) arguments << "--generate-only";
        process->setProcessEnvironment(buildEnv);
        process->start(python, arguments);
    }

    void buildNative(const std::string& id, bool decompileOnly,
                     std::function<void(bool, const QString&)> onJobFinished) {
        auto* game = findGame(id);
        if (!game) {
            writeDiagnosticMessage(QString("Native build skipped: game id %1 is absent from the worker library.").arg(qs(id)), "native-build", true);
            if (onJobFinished) onJobFinished(false, QStringLiteral("Game is no longer in library."));
            return;
        }
        const QString gameTitle = qs(game->title);
        writeDiagnosticMessage(QString("Preparing native build for %1 (%2)").arg(gameTitle, qs(game->id)), "native-build");
        auto reportBuildError = [this, &onJobFinished](const QString& title, const QString& message) {
            if (!batchSummaryPending_ && !nativeBuildWorkerMode_) QMessageBox::critical(this, title, message);
            if (onJobFinished) onJobFinished(false, message);
        };
        const auto romHashes = hashRomFile(qs(game->romPath));
        const auto* verifiedRom = romHashes ? rr::findSupportedRom(romHashes->bytes, ss(romHashes->sha1), romHashes->crc32) : nullptr;
        if (!verifiedRom || romHashes->sha256.left(16).toStdString() != game->id) {
            reportBuildError("ROM hash check failed", "This file no longer matches the catalogued ROM revision. Remove it and import an exact supported ROM dump.");
            return;
        }
#ifdef Q_OS_WIN
        const bool isSnes = game->console == "SNES";
        const bool isGenesis = game->console == "Genesis";
        const QStringList missingTools = missingWindowsBuildToolLinks(isSnes, isGenesis);
        if (!missingTools.isEmpty()) {
            if (!nativeBuildWorkerMode_) {
                launchWindowsNativeBuildSetup(qs(game->id), false, isSnes, decompileOnly, isGenesis);
                if (onJobFinished) onJobFinished(true, QString());
                return;
            }
            QStringList missingSummary = missingTools;
            for (auto& item : missingSummary) item.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
            writeDiagnosticMessage(QString("Native worker cannot resolve required tools: %1")
                .arg(missingSummary.join("; ")), "native-build", true);
            showWindowsBuildToolsDialog(missingTools);
            if (onJobFinished) onJobFinished(false, QStringLiteral("Required Windows build tools are still missing."));
            return;
        }
#endif
        if (game->console == "SNES") {
            buildNativeSnes(id, decompileOnly, std::move(onJobFinished));
            return;
        }
        if (game->console == "Genesis") {
            buildNativeGenesis(id, decompileOnly, std::move(onJobFinished));
            return;
        }
        if (game->console == "GB") {
            buildNativeGameBoy(id, decompileOnly, std::move(onJobFinished));
            return;
        }
        const QString project = nesrecompRoot() + "/runner/cyc/project";
        if (nesrecompRoot().isEmpty() || !QFileInfo::exists(project + "/CMakeLists.txt")) {
            reportBuildError("NESRecomp source missing",
                "The bundled NESRecomp source was not found. Re-clone the project with --recurse-submodules.");
            return;
        }
        const QString cmake = findCMakeExecutable();
        if (cmake.isEmpty()) {
#ifdef Q_OS_WIN
            reportBuildError("CMake is required",
                "CMake was not found on PATH. Install CMake and Visual Studio 2022 Build Tools with the C++ workload. SNES builds additionally need Python 3.11+, Git for Windows (including Git Bash), and Rust/Cargo.");
#else
            reportBuildError("CMake is required", "CMake was not found on PATH. Install CMake and a C++ toolchain, then retry the native build.");
#endif
            return;
        }
        QString buildRomPath;
        QString patchError;
        if (!prepareRuntimeRom(*game, buildRomPath, patchError)) {
            reportBuildError("Could not prepare game ROM", patchError);
            return;
        }
        const QString buildFlavor = buildFlavorFor(*game);
        const QString buildDirKey = buildFlavorDirectoryKey(buildFlavor);
        const QString buildDir = appDataRoot() + "/native-builds/" + qs(game->id) + "/" + buildDirKey;
        writeDiagnosticMessage(QString("NES native build directory: %1").arg(buildDir), "native-build");
        QDir().mkpath(QFileInfo(buildDir).absolutePath());
        pruneStaleNativeBuilds(qs(game->id), buildDirKey);
        QString staleCacheError;
        if (!resetBuildDirectoryIfCMakeSourceMoved(buildDir, project, staleCacheError)) {
            reportBuildError("Could not reset native build cache", staleCacheError);
            return;
        }
        QString patchedRunnerSource;
        QString patchedHostSource;
        QString patchedRewindUiSource;
        QString patchedUiImguiSource;
        QString runnerPatchError;
        if (!prepareRunnerSource(buildDir, patchedRunnerSource, patchedHostSource,
                                 patchedRewindUiSource, patchedUiImguiSource, runnerPatchError)) {
            reportBuildError("Could not patch NESRecomp runner", runnerPatchError);
            return;
        }
        const QString appSupport = supportRoot();
        const QString audioHook = appSupport + "/cmake/retro_roulette_runner_audio.cmake";
        if (appSupport.isEmpty() || !QFileInfo::exists(audioHook)) {
            reportBuildError("Build support file missing",
                "Retro Roulette's NESRecomp runner hook could not be found. Reinstall or rebuild the application.");
            return;
        }
        QString envError;
        const QProcessEnvironment buildEnv = windowsNativeBuildEnvironment(envError);
        if (!envError.isEmpty()) {
            reportBuildError("Windows build environment error", envError);
            return;
        }
        auto* manager = ensureCompileManager();
        const QString explanation = decompileOnly
            ? QStringLiteral("NESRecomp will translate the verified ROM to game-specific C source without compiling a native executable.")
            : QStringLiteral("NESRecomp is generating C, then compiling a native SDL game runner. First builds can take several minutes.");
        const int tabId = manager->createTab(id, gameTitle, decompileOnly, explanation, !nativeBuildWorkerMode_);
        auto* process = new QProcess;
        manager->attachProcess(tabId, process);
        auto buildPhase = std::make_shared<bool>(false);
        auto completionSent = std::make_shared<bool>(false);
        auto completeOnce = [completionSent, onJobFinished](bool ok, const QString& err) {
            if (*completionSent) return;
            *completionSent = true;
            if (onJobFinished) onJobFinished(ok, err);
        };
        connect(process, &QObject::destroyed, this, [completeOnce] {
            completeOnce(false, QStringLiteral("Build canceled."));
        });
        connect(process, &QProcess::readyReadStandardOutput, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardOutput();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "NES build stdout");
        });
        connect(process, &QProcess::readyReadStandardError, process, [process, manager, tabId] {
            const QByteArray output = process->readAllStandardError();
            manager->appendOutput(tabId, QString::fromLocal8Bit(output));
            writeDiagnosticOutput(output, "NES build stderr", true);
        });
        connect(process, &QProcess::errorOccurred, process, [manager, tabId, completeOnce](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                const QString message = QStringLiteral("Could not start CMake. Check the CMake install and PATH.");
                writeDiagnosticMessage(message, "build", true);
                manager->finishTab(tabId, false, message);
                completeOnce(false, message);
            }
        });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), process,
            [this, process, manager, tabId, completeOnce, buildPhase, buildDir, cmake, decompileOnly, gameId = id](int code, QProcess::ExitStatus status) {
                const QByteArray stdoutTail = process->readAllStandardOutput();
                const QByteArray stderrTail = process->readAllStandardError();
                manager->appendOutput(tabId, QString::fromLocal8Bit(stdoutTail));
                manager->appendOutput(tabId, QString::fromLocal8Bit(stderrTail));
                writeDiagnosticOutput(stdoutTail, "NES build stdout");
                writeDiagnosticOutput(stderrTail, "NES build stderr", true);
                const bool ok = status == QProcess::NormalExit && code == 0;
                writeDiagnosticMessage(QString("NES build process finished: %1, exit code %2")
                    .arg(status == QProcess::NormalExit ? QStringLiteral("normal exit") : QStringLiteral("crashed"))
                    .arg(code), "build", !ok);
                if (!*buildPhase) {
                    if (!ok) {
                        const QString msg = QString("CMake configuration failed (exit %1). This ROM may use an unsupported mapper or board.").arg(code);
                        manager->finishTab(tabId, false, msg);
                        completeOnce(false, msg);
                        return;
                    }
                    if (decompileOnly) {
                        const QString projectOutput = buildDir + "/cycle-nes_game";
                        QString sourceDir;
                        const QDir output(projectOutput);
                        for (const auto& key : output.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                            const QString generated = output.filePath(key + "/generated");
                            if (!QDir(generated).entryList({"*.c"}, QDir::Files).isEmpty()) {
                                sourceDir = generated;
                                break;
                            }
                        }
                        if (sourceDir.isEmpty()) {
                            const QString msg = "Configuration succeeded, but no generated C source folder was found under " + projectOutput;
                            manager->finishTab(tabId, false, msg);
                            completeOnce(false, msg);
                        } else {
                            const QString absoluteSourceDir = QFileInfo(sourceDir).absoluteFilePath();
                            manager->finishTab(tabId, true, "Decompilation complete. Generated C source: " + absoluteSourceDir);
                            if (!nativeBuildWorkerMode_) QDesktopServices::openUrl(QUrl::fromLocalFile(absoluteSourceDir));
                            completeOnce(true, QString());
                        }
                        return;
                    }
                    if (manager->outputText(tabId).contains("SDL2 not found, building headless only")) {
                        const QString msg = QStringLiteral("SDL2 development files are required for the playable windowed build. Install SDL2 and re-run BUILD.");
                        manager->finishTab(tabId, false, msg);
                        completeOnce(false, msg);
                        return;
                    }
                    *buildPhase = true;
                    manager->appendOutput(tabId, QStringLiteral("\nConfigure succeeded; compiling the native game now…\n"));
                    /* Sized to the machine: this was pinned to 2, which left
                     * every NES native build using a fraction of the cores it
                     * had. RR_BUILD_JOBS overrides for a low-memory box. */
                    process->start(cmake, {"--build", buildDir, "--config", "Release",
                                           "--parallel", nativeBuildJobs()});
                    return;
                }
                if (!ok) {
                    const QString msg = QString("Native compilation failed (exit %1). See the build output above.").arg(code);
                    manager->finishTab(tabId, false, msg);
                    completeOnce(false, msg);
                    return;
                }
                QStringList candidates;
#ifdef Q_OS_WIN
                candidates << buildDir + "/Release/nes_game.exe" << buildDir + "/nes_game.exe";
#else
                candidates << buildDir + "/nes_game" << buildDir + "/Release/nes_game";
#endif
                QString executable;
                for (const auto& candidate : candidates) if (QFileInfo::exists(candidate)) { executable = candidate; break; }
                auto* builtGame = findGame(gameId);
                if (executable.isEmpty() || !builtGame) {
                    const QString msg = QStringLiteral("Build finished, but the native game executable was not found in the expected output directory.");
                    manager->finishTab(tabId, false, msg);
                    completeOnce(false, msg);
                    return;
                }
                builtGame->executablePath = ss(QFileInfo(executable).absoluteFilePath());
                builtGame->buildFlavor = ss(buildFlavorFor(*builtGame));
                builtGame->buildStamp = ss(nativeBuildStampFor(*builtGame));
                builtGame->buildPatchIdentities =
                    ss(patchIdentitiesFor(*builtGame, QJsonObject()));
                builtGame->buildVersion = ss(requiredRunnerVersionFor(*builtGame));
                saveLibrary();
                refreshTable();
                manager->finishTab(tabId, true,
                    QString("Native game ready (%1). It has been added to the roulette library.").arg(qs(builtGame->buildVersion)));
                completeOnce(true, QString());
            });
        process->setProcessEnvironment(buildEnv);
        process->start(cmake, {"-S", project, "-B", buildDir,
                               "-DCMAKE_BUILD_TYPE=Release", "-DNESRECOMP_ROM=" + buildRomPath,
                               "-DCMAKE_PROJECT_NESRecompCycleGame_INCLUDE=" + audioHook,
                               "-DRR_PATCHED_CYC_SDL=" + patchedRunnerSource,
                               "-DRR_PATCHED_CYC_HOST=" + patchedHostSource,
                               "-DRR_PATCHED_CYC_STATE_UI=" + patchedRewindUiSource,
                               "-DRR_PATCHED_CYC_UI_IMGUI=" + patchedUiImguiSource});
    }
    void startUpdateOutdated() {
        std::vector<std::string> outdatedIds;
        bool includesSnes = false;
        bool includesGenesis = false;
        for (const auto& game : games_) {
            const bool hasExecutable = !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            if (hasExecutable && !nativeBuildIsCurrent(game)) {
                outdatedIds.push_back(game.id);
                if (game.console == "SNES") includesSnes = true;
                else if (game.console == "Genesis") includesGenesis = true;
            }
        }
        if (outdatedIds.empty()) return;
#ifdef Q_OS_WIN
        const QStringList missingTools = missingWindowsBuildToolLinks(includesSnes, includesGenesis);
        if (!missingTools.isEmpty()) {
            if (!nativeBuildWorkerMode_) {
                launchWindowsNativeBuildSetup(QString(), true, includesSnes, false, includesGenesis);
                return;
            }
            showWindowsBuildToolsDialog(missingTools);
            return;
        }
#else
        Q_UNUSED(includesSnes);
        Q_UNUSED(includesGenesis);
        if (findCMakeExecutable().isEmpty()) {
            QMessageBox::warning(this, "CMake is required",
                "Update Outdated cannot start because CMake was not found on PATH. Install CMake and a C++ toolchain, then retry.");
            return;
        }
#endif
        const auto answer = QMessageBox::question(this, "Update outdated builds",
            QString("Rebuild %1 outdated native build%2 to match the current runner versions (%3), running up to %4 simultaneously?")
                .arg(outdatedIds.size())
                .arg(outdatedIds.size() == 1 ? QStringLiteral("") : QStringLiteral("s"))
                .arg(requiredRunnerSummaryText())
                .arg(maxSimultaneousBuilds_),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return;
        batchSummaryPending_ = true;
        for (const auto& id : outdatedIds) {
            if (compileManager_ && compileManager_->isGameBuilding(id)) continue;
            if (isGameQueuedForBuild(id)) continue;
            buildQueue_.push_back({id, false});
        }
        ensureCompileManager()->showAndRaise();
        pumpBuildQueue();
    }
    void startBuildMissingNative() {
        std::vector<std::string> missingIds;
        bool includesSnes = false;
        bool includesGenesis = false;
        for (const auto& game : games_) {
            const bool hasExecutable = !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            if (!hasExecutable) {
                missingIds.push_back(game.id);
                if (game.console == "SNES") includesSnes = true;
                else if (game.console == "Genesis") includesGenesis = true;
            }
        }
        if (missingIds.empty()) return;
#ifdef Q_OS_WIN
        const QStringList missingTools = missingWindowsBuildToolLinks(includesSnes, includesGenesis);
        if (!missingTools.isEmpty()) {
            if (!nativeBuildWorkerMode_) {
                launchWindowsNativeBuildSetup(QString(), true, includesSnes, false, includesGenesis);
                return;
            }
            showWindowsBuildToolsDialog(missingTools);
            return;
        }
#else
        Q_UNUSED(includesSnes);
        Q_UNUSED(includesGenesis);
        if (findCMakeExecutable().isEmpty()) {
            QMessageBox::warning(this, "CMake is required",
                "Build Missing cannot start because CMake was not found on PATH. Install CMake and a C++ toolchain, then retry.");
            return;
        }
#endif
        const auto answer = QMessageBox::question(this, "Build missing native games",
            QString("Build %1 missing native game%2 (up to %3 simultaneously)? Each build can take several minutes.")
                .arg(missingIds.size())
                .arg(missingIds.size() == 1 ? QStringLiteral("") : QStringLiteral("s"))
                .arg(maxSimultaneousBuilds_),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return;
        batchSummaryPending_ = true;
        for (const auto& id : missingIds) {
            if (compileManager_ && compileManager_->isGameBuilding(id)) continue;
            if (isGameQueuedForBuild(id)) continue;
            buildQueue_.push_back({id, false});
        }
        ensureCompileManager()->showAndRaise();
        pumpBuildQueue();
    }
    void startBuildAllNative() {
        if (games_.empty()) return;
#ifdef Q_OS_WIN
        const bool includesSnes = std::any_of(games_.begin(), games_.end(), [](const rr::Game& game) {
            return game.console == "SNES";
        });
        const bool includesGenesis = std::any_of(games_.begin(), games_.end(), [](const rr::Game& game) {
            return game.console == "Genesis";
        });
        const QStringList missingTools = missingWindowsBuildToolLinks(includesSnes, includesGenesis);
        if (!missingTools.isEmpty()) {
            if (!nativeBuildWorkerMode_) {
                launchWindowsNativeBuildSetup(QString(), true, includesSnes, false, includesGenesis);
                return;
            }
            showWindowsBuildToolsDialog(missingTools);
            return;
        }
#else
        if (findCMakeExecutable().isEmpty()) {
            QMessageBox::warning(this, "CMake is required",
                "Build All cannot start because CMake was not found on PATH. Install CMake and a C++ toolchain, then retry.");
            return;
        }
#endif
        const auto answer = QMessageBox::question(this, "Build all native games",
            QString("Build all %1 games in the library (up to %2 simultaneously)? Each build can take several minutes.")
                .arg(games_.size()).arg(maxSimultaneousBuilds_),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return;
        batchSummaryPending_ = true;
        for (const auto& game : games_) {
            if (compileManager_ && compileManager_->isGameBuilding(game.id)) continue;
            if (isGameQueuedForBuild(game.id)) continue;
            buildQueue_.push_back({game.id, false});
        }
        ensureCompileManager()->showAndRaise();
        pumpBuildQueue();
    }
    void pumpBuildQueue() {
        if (shuttingDown_) return;
        const std::size_t concurrency = static_cast<std::size_t>(std::clamp(maxSimultaneousBuilds_, 1, kMaxSimultaneousBuilds));
        while (buildAllActive_ < concurrency && !buildQueue_.empty()) {
            const QueuedBuild next = buildQueue_.front();
            buildQueue_.pop_front();
            const auto* game = findGame(next.id);
            if (!game) continue;
            const QString gameTitle = qs(game->title);
            ++buildAllActive_;
            buildNative(next.id, next.decompileOnly,
                [this, gameTitle](bool ok, const QString& error) {
                    if (shuttingDown_) return;
                    if (!ok && !error.isEmpty()) buildAllFailures_.append(gameTitle + ": " + error);
                    if (buildAllActive_ > 0) --buildAllActive_;
                    QTimer::singleShot(0, this, [this] { pumpBuildQueue(); });
                });
        }
        updateBuildButtonsState();
        if (!buildQueue_.empty() || buildAllActive_ > 0) return;
        if (!batchSummaryPending_) {
            buildAllFailures_.clear();
            return;
        }
        batchSummaryPending_ = false;
        const QString summary = buildAllFailures_.isEmpty()
            ? QStringLiteral("Finished building every requested game.")
            : QStringLiteral("Finished attempting every requested game. Some builds failed:\n\n%1").arg(buildAllFailures_.join("\n"));
        const bool workerFailed = !buildAllFailures_.isEmpty();
        buildAllFailures_.clear();
        if (nativeBuildWorkerMode_) {
            qInfo().noquote() << summary;
            QCoreApplication::exit(workerFailed ? 1 : 0);
            return;
        }
        QMessageBox::information(this, "Native builds complete", summary);
    }
    void removeGame(const std::string& id) {
        const auto result = QMessageBox::question(this, "Remove game", "Remove this game from the launcher library? The imported ROM file will remain in app data.");
        if (result != QMessageBox::Yes) return;
        games_.erase(std::remove_if(games_.begin(), games_.end(), [&](const rr::Game& game) { return game.id == id; }), games_.end());
        useSelection_.erase(id);
        refreshFilterOptions();
        saveLibrary(); refreshTable();
    }
    std::vector<std::size_t> selectedGameIndexes() const {
        std::vector<std::size_t> selected;
        for (std::size_t i = 0; i < games_.size(); ++i) {
            const auto found = useSelection_.find(games_[i].id);
            if (found == useSelection_.end() || found->second) selected.push_back(i);
        }
        return selected;
    }
    std::optional<rr::SharedSeedPackage> buildCurrentSharePackage(bool blind, QString& errorOut) {
        const auto selected = selectedGameIndexes();
        if (selected.empty()) {
            errorOut = QStringLiteral("Select at least one game to include in the shared seed.");
            return std::nullopt;
        }
        if (seedInput_->text().trimmed().isEmpty()) seedInput_->setText(generatedSeed());
        rr::SharedSeedPackage package;
        package.seed = ss(seedInput_->text().trimmed());
        package.goal = goalSpin_->value();
        package.startingLives = livesSpin_->value();
        package.rampStyle = static_cast<rr::RampStyle>(rampStyle_);
        package.blind = blind;
        bool hasPositiveWeight = false;
        for (const auto index : selected) {
            const auto& game = games_.at(index);
            const int weight = game.selectionWeight;
            if (weight <= 0) continue;
            hasPositiveWeight = true;
            const auto hashes = hashRomFile(qs(game.romPath));
            const auto* catalog = hashes ? rr::findSupportedRom(hashes->bytes, ss(hashes->sha1), hashes->crc32) : nullptr;
            if (!catalog) {
                errorOut = "The selected " + qs(game.title) + " ROM is missing or no longer matches the supported catalog.";
                return std::nullopt;
            }
            package.games.push_back({catalog->fileSize, catalog->sha1.empty() ? ss(hashes->sha1) : catalog->sha1, weight});
        }
        if (!hasPositiveWeight) {
            errorOut = QStringLiteral("At least one selected game needs a weight above 0% to share this setup.");
            return std::nullopt;
        }
        return package;
    }
    void shareSeedDialog() {
        QString buildError;
        const auto initial = buildCurrentSharePackage(false, buildError);
        if (!initial) {
            QMessageBox::information(this, "Cannot share seed", buildError);
            return;
        }
        QDialog dialog(this);
        dialog.setWindowTitle("Share Seed");
        dialog.setMinimumWidth(520);
        dialog.setStyleSheet("QDialog{background:#182436;color:#f4f1e9;} QLabel{color:#dfe6ee;} QCheckBox{color:#f4f1e9;font-size:12px;}");
        auto* layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(12);

        auto* heading = new QLabel("SHARE YOUR EXACT RUN SETUP");
        heading->setStyleSheet("font-size:14px;font-weight:800;letter-spacing:1px;color:#c5f36b;");
        auto* hint = new QLabel("Share a compact code in chat or save a .rrseed file. It includes your seed, rules, weights, and game fingerprints — never ROM data.");
        hint->setWordWrap(true);
        hint->setStyleSheet("color:#a6b2c0;font-size:11px;");
        layout->addWidget(heading);
        layout->addWidget(hint);

        auto* blindCheck = new QCheckBox("Blind mode (hide seed, game list, and upcoming stage info during the run)");
        blindCheck->setChecked(false);
        layout->addWidget(blindCheck);

        auto* summaryLbl = new QLabel;
        summaryLbl->setWordWrap(true);
        summaryLbl->setStyleSheet("background:#1f2e43;border-left:3px solid #c5f36b;padding:8px 10px;font-size:11px;color:#d6e0ea;");
        layout->addWidget(summaryLbl);

        auto* codeLbl = new QLabel("SHARE CODE (PASTE INTO RETRO ROULETTE OR CHAT)");
        codeLbl->setStyleSheet("color:#9eb0c4;font:9px sans-serif;font-weight:700;letter-spacing:.6px;");
        auto* codeBox = new QLineEdit;
        codeBox->setReadOnly(true);
        styleInput(codeBox);
        codeBox->setStyleSheet(codeBox->styleSheet() + QStringLiteral(" QLineEdit{font-family:monospace;font-size:12px;border:1px solid #c5f36b;}"));
        layout->addWidget(codeLbl);
        layout->addWidget(codeBox);

        auto* statusLbl = new QLabel;
        statusLbl->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:700;");
        layout->addWidget(statusLbl);

        auto regenerate = [&]() {
            QString err;
            auto pkg = buildCurrentSharePackage(blindCheck->isChecked(), err);
            if (!pkg) {
                codeBox->clear();
                statusLbl->setText(err);
                return;
            }
            std::string encodeErr;
            const auto code = rr::encodeShareCode(*pkg, encodeErr);
            if (!code) {
                codeBox->clear();
                statusLbl->setText(qs(encodeErr));
                return;
            }
            codeBox->setText(qs(*code));
            codeBox->setCursorPosition(0);
            const QString rampName = rampStyleName(pkg->rampStyle, false);
            summaryLbl->setText(QString("Seed: %1  ·  %2 levels  ·  %3 hearts  ·  %4 ramp  ·  %5 games  ·  %6")
                .arg(qs(pkg->seed)).arg(pkg->goal).arg(pkg->startingLives).arg(rampName)
                .arg(pkg->games.size()).arg(pkg->blind ? QStringLiteral("Blind") : QStringLiteral("Open")));
            statusLbl->clear();
        };
        regenerate();
        connect(blindCheck, &QCheckBox::toggled, &dialog, [&] { regenerate(); });

        auto* actions = new QHBoxLayout;
        actions->setSpacing(8);
        auto* copyBtn = new QPushButton("COPY SHARE CODE");
        copyBtn->setObjectName("primary");
        auto* saveFileBtn = new QPushButton("SAVE .RRSEED FILE…");
        saveFileBtn->setObjectName("secondary");
        auto* closeBtn = new QPushButton("DONE");
        closeBtn->setObjectName("secondary");
        actions->addWidget(copyBtn, 1);
        actions->addWidget(saveFileBtn);
        actions->addWidget(closeBtn);
        layout->addLayout(actions);

        connect(copyBtn, &QPushButton::clicked, &dialog, [&] {
            if (codeBox->text().isEmpty()) return;
            QApplication::clipboard()->setText(codeBox->text());
            statusLbl->setText("Share code copied to clipboard!");
        });
        connect(saveFileBtn, &QPushButton::clicked, &dialog, [&] {
            QString err;
            auto pkg = buildCurrentSharePackage(blindCheck->isChecked(), err);
            if (!pkg) { QMessageBox::warning(&dialog, "Cannot save seed", err); return; }
            std::string serErr;
            const auto encoded = rr::serializeSharedSeed(*pkg, serErr);
            if (!encoded) { QMessageBox::warning(&dialog, "Cannot save seed", qs(serErr)); return; }
            const QString defaultName = pkg->blind ? QStringLiteral("/blind-seed.rrseed") : QStringLiteral("/shared-seed.rrseed");
            QString path = QFileDialog::getSaveFileName(&dialog, "Save seed file", QDir::homePath() + defaultName,
                "Retro Roulette seed files (*.rrseed)");
            if (path.isEmpty()) return;
            if (!path.endsWith(".rrseed", Qt::CaseInsensitive)) path += ".rrseed";
            QSaveFile output(path);
            const QByteArray bytes(encoded->data(), static_cast<qsizetype>(encoded->size()));
            if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
                QMessageBox::warning(&dialog, "Cannot save seed", "The seed file could not be written.");
                return;
            }
            statusLbl->setText("Saved " + QFileInfo(path).fileName());
        });
        connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::accept);
        dialog.exec();
    }
    void loadSeedDialog(const QString& initialCode = {}) {
        QDialog dialog(this);
        dialog.setWindowTitle("Load Shared Seed");
        dialog.setMinimumWidth(540);
        dialog.setStyleSheet("QDialog{background:#182436;color:#f4f1e9;} QLabel{color:#dfe6ee;}");
        auto* layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(10);

        auto* heading = new QLabel("LOAD A FRIEND'S SHARE CODE OR .RRSEED FILE");
        heading->setStyleSheet("font-size:14px;font-weight:800;letter-spacing:1px;color:#c5f36b;");
        layout->addWidget(heading);

        auto* inputRow = new QHBoxLayout;
        inputRow->setSpacing(6);
        auto* codeInput = new QLineEdit;
        codeInput->setPlaceholderText("Paste an RR1-… share code here, or open a .rrseed file →");
        styleInput(codeInput);
        codeInput->setStyleSheet(codeInput->styleSheet() + QStringLiteral(" QLineEdit{font-family:monospace;}"));
        auto* openFileBtn = new QPushButton("OPEN .RRSEED FILE…");
        openFileBtn->setObjectName("secondary");
        inputRow->addWidget(codeInput, 1);
        inputRow->addWidget(openFileBtn);
        layout->addLayout(inputRow);

        auto* previewBox = new QLabel("Paste a share code above or pick a .rrseed file to preview its rules and check your ROMs.");
        previewBox->setWordWrap(true);
        previewBox->setStyleSheet("background:#1f2e43;border-left:3px solid #3c536d;padding:10px 12px;font-size:11px;color:#cdd7e2;line-height:1.4;");
        layout->addWidget(previewBox);

        auto* buttons = new QHBoxLayout;
        buttons->setSpacing(8);
        auto* applyBtn = new QPushButton("APPLY TO LAUNCHER");
        applyBtn->setObjectName("secondary");
        applyBtn->setEnabled(false);
        auto* startBtn = new QPushButton("START SHARED RUN   ↗");
        startBtn->setObjectName("primary");
        startBtn->setEnabled(false);
        auto* cancelBtn = new QPushButton("CANCEL");
        cancelBtn->setObjectName("secondary");
        buttons->addWidget(applyBtn);
        buttons->addWidget(startBtn, 1);
        buttons->addWidget(cancelBtn);
        layout->addLayout(buttons);

        struct LoadedState {
            std::optional<rr::SharedSeedPackage> package;
            std::vector<rr::Game> matchedGames;
            std::unordered_map<std::string, int> matchedWeights;
            bool allImported = false;
            bool allBuilt = false;
        };
        auto state = std::make_shared<LoadedState>();

        auto evaluatePackage = [this, state, previewBox, applyBtn, startBtn](std::optional<rr::SharedSeedPackage> pkg, const QString& errText) {
            state->package = std::move(pkg);
            state->matchedGames.clear();
            state->matchedWeights.clear();
            state->allImported = false;
            state->allBuilt = false;
            applyBtn->setEnabled(false);
            startBtn->setEnabled(false);
            if (!state->package) {
                previewBox->setStyleSheet("background:#2b2128;border-left:3px solid #ff7886;padding:10px 12px;font-size:11px;color:#f3c4ca;line-height:1.4;");
                previewBox->setText(errText.isEmpty() ? QStringLiteral("Invalid seed data.") : errText);
                return;
            }
            const auto& p = *state->package;
            QStringList missingRoms;
            QStringList missingBuilds;
            QStringList gameLines;
            for (const auto& req : p.games) {
                const rr::SupportedRom* catalog = rr::findSupportedRom(req.fileSize, req.sha1);
                const rr::Game* match = nullptr;
                for (const auto& candidate : games_) {
                    const auto hashes = hashRomFile(qs(candidate.romPath));
                    if (hashes && hashes->bytes == req.fileSize && hashes->sha1 == QString::fromStdString(req.sha1)) {
                        match = &candidate;
                        if (!catalog) {
                            catalog = rr::findSupportedRom(hashes->bytes, ss(hashes->sha1), hashes->crc32);
                        }
                        break;
                    }
                }
                if (!catalog) {
                    previewBox->setStyleSheet("background:#2b2128;border-left:3px solid #ff7886;padding:10px 12px;font-size:11px;color:#f3c4ca;");
                    previewBox->setText("This seed references a game not supported or not imported in this version of Retro Roulette.");
                    return;
                }
                const QString title = p.blind ? QStringLiteral("Mystery Game") : qs(catalog->gameTitle);
                if (!match) {
                    missingRoms << qs(catalog->gameTitle);
                    gameLines << QString("✕ %1 (ROM not imported)").arg(qs(catalog->gameTitle));
                    continue;
                }
                const bool built = nativeBuildIsCurrent(*match) &&
                    !match->executablePath.empty() && QFileInfo::exists(qs(match->executablePath));
                if (!built) {
                    missingBuilds << qs(catalog->gameTitle);
                    gameLines << QString("⚠ %1 (needs native build)").arg(title);
                } else {
                    gameLines << QString("✓ %1 (%2%)").arg(title).arg(req.selectionWeight);
                }
                rr::Game copy = *match;
                copy.selectionWeight = req.selectionWeight;
                state->matchedGames.push_back(std::move(copy));
                state->matchedWeights[match->id] = req.selectionWeight;
            }
            state->allImported = missingRoms.isEmpty();
            state->allBuilt = missingRoms.isEmpty() && missingBuilds.isEmpty();
            const QString rampName = rampStyleName(p.rampStyle, false);
            QString summary = p.blind
                ? QString("<b>BLIND SEED</b>  ·  %1 levels  ·  %2 hearts  ·  %3 ramp<br>")
                    .arg(p.goal).arg(p.startingLives).arg(rampName)
                : QString("<b>Seed:</b> %1  ·  %2 levels  ·  %3 hearts  ·  %4 ramp<br>")
                    .arg(qs(p.seed).toHtmlEscaped()).arg(p.goal).arg(p.startingLives).arg(rampName);
            summary += QString("<b>Games (%1):</b><br>").arg(p.games.size());
            summary += gameLines.join(QStringLiteral("<br>"));
            if (!missingRoms.isEmpty()) {
                summary += "<br><br>Import missing ROMs first: " + missingRoms.join(", ");
            } else if (!missingBuilds.isEmpty()) {
                summary += "<br><br>Build these native games first: " + missingBuilds.join(", ");
            }
            previewBox->setTextFormat(Qt::RichText);
            previewBox->setStyleSheet(state->allBuilt
                ? QStringLiteral("background:#1a2d27;border-left:3px solid #c5f36b;padding:10px 12px;font-size:11px;color:#e6f2ea;line-height:1.45;")
                : QStringLiteral("background:#2c281f;border-left:3px solid #e5c15b;padding:10px 12px;font-size:11px;color:#efe6ce;line-height:1.45;"));
            previewBox->setText(summary);
            applyBtn->setEnabled(state->allImported && !p.blind);
            applyBtn->setToolTip(p.blind ? QStringLiteral("Blind seeds hide the setup and launch directly.") : QStringLiteral("Load these rules, weights, and seed into the main launcher."));
            startBtn->setEnabled(state->allBuilt);
        };

        connect(codeInput, &QLineEdit::textChanged, &dialog, [evaluatePackage, previewBox](const QString& text) {
            const QString trimmed = text.trimmed();
            if (trimmed.isEmpty()) {
                previewBox->setTextFormat(Qt::PlainText);
                previewBox->setStyleSheet("background:#1f2e43;border-left:3px solid #3c536d;padding:10px 12px;font-size:11px;color:#cdd7e2;");
                previewBox->setText("Paste a share code above or pick a .rrseed file to preview its rules and check your ROMs.");
                return;
            }
            std::string err;
            auto pkg = rr::decodeShareCode(ss(trimmed), err);
            evaluatePackage(std::move(pkg), qs(err));
        });
        connect(openFileBtn, &QPushButton::clicked, &dialog, [&] {
            const QString path = QFileDialog::getOpenFileName(&dialog, "Open shared seed file", QDir::homePath(),
                "Retro Roulette seed files (*.rrseed);;All files (*)");
            if (path.isEmpty()) return;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024) {
                evaluatePackage(std::nullopt, QStringLiteral("The file could not be read or is not a valid seed package."));
                return;
            }
            const QByteArray bytes = file.readAll();
            std::string parseError;
            auto pkg = rr::parseSharedSeed(std::string(bytes.constData(), static_cast<std::size_t>(bytes.size())), parseError);
            evaluatePackage(std::move(pkg), qs(parseError));
        });
        connect(applyBtn, &QPushButton::clicked, &dialog, [&] {
            if (!state->package || !state->allImported || state->package->blind) return;
            const auto& p = *state->package;
            goal_ = p.goal;
            lives_ = p.startingLives;
            rampStyle_ = static_cast<int>(p.rampStyle);
            softcoreEnabled_ = false;
            runMode_ = RunMode::ClassicHearts;
            if (goalSpin_) goalSpin_->setValue(goal_);
            if (livesSpin_) livesSpin_->setValue(lives_);
            if (seedInput_) seedInput_->setText(qs(p.seed));
            for (auto& g : games_) {
                const auto it = state->matchedWeights.find(g.id);
                if (it != state->matchedWeights.end()) {
                    useSelection_[g.id] = true;
                    g.selectionWeight = it->second;
                } else {
                    useSelection_[g.id] = false;
                }
            }
            updateRunSummaryUi();
            saveLibrary();
            refreshTable();
            dialog.accept();
        });
        connect(startBtn, &QPushButton::clicked, &dialog, [&] {
            if (!state->package || !state->allBuilt) return;
            const auto& p = *state->package;
            std::vector<std::size_t> indexes;
            indexes.reserve(state->matchedGames.size());
            for (std::size_t i = 0; i < state->matchedGames.size(); ++i) indexes.push_back(i);
            rr::RunSettings settings;
            settings.rampStyle = p.rampStyle;
            const QString seed = QString::fromUtf8(p.seed.data(), static_cast<qsizetype>(p.seed.size()));
            auto* run = new RunWindow(state->matchedGames, indexes, p.goal, p.startingLives,
                                      seed, settings, nullptr, p.blind);
            attachActiveRun(run);
            connect(run, &QObject::destroyed, this, [this] { refreshTable(); });
            dialog.accept();
            run->begin();
            run->show();
        });
        connect(cancelBtn, &QPushButton::clicked, &dialog, &QDialog::reject);

        if (!initialCode.isEmpty()) {
            codeInput->setText(initialCode);
        } else {
            const QString clip = QApplication::clipboard()->text().trimmed();
            if (rr::looksLikeShareCode(ss(clip))) {
                codeInput->setText(clip);
            }
        }
        dialog.exec();
    }
    void resumeRun() {
        QFile file(checkpointMetadataPath());
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, "No saved level", "There is no readable checkpoint to resume.");
            return;
        }
        const auto document = QJsonDocument::fromJson(file.readAll());
        const QJsonObject root = document.object();
        const QString statePath = root.value("statePath").toString();
        const QFileInfo stateInfo(statePath);
        const int checkpointVersion = root.value("version").toInt();
        if (!document.isObject() || (checkpointVersion != 1 && checkpointVersion != 2) ||
            stateInfo.absolutePath() != QDir(appDataRoot()).absolutePath() ||
            !stateInfo.fileName().startsWith("run-checkpoint-") || !stateInfo.fileName().endsWith(".state") ||
            !stateInfo.exists()) {
            QMessageBox::warning(this, "Checkpoint unavailable", "The saved game state is missing or its metadata is invalid.");
            return;
        }
        const int goal = root.value("goal").toInt(0);
        const int startingLives = root.value("startingLives").toInt(0);
        const int lives = root.value("lives").toInt(0);
        const qint64 stage = root.value("stage").toVariant().toLongLong();
        const int ramp = root.value("rampStyle").toInt(-1);
        const int stageCount = goal + std::max(0, startingLives - 1);
        const int levelsCleared = checkpointVersion >= 2
            ? root.value("levelsCleared").toInt(-1) : static_cast<int>(std::min<qint64>(stage, goal));
        const QJsonArray entries = root.value("games").toArray();
        if (goal < 1 || goal > 10000 || stage < 0 || stage >= stageCount || startingLives < 1 || startingLives > HeartsWidget::kMaxHearts ||
            lives < 1 || lives > startingLives || levelsCleared < 0 || levelsCleared > goal ||
            ramp < 0 || ramp > 3 || entries.isEmpty()) {
            QMessageBox::warning(this, "Checkpoint unavailable", "The saved run settings are invalid.");
            return;
        }
        std::vector<rr::Game> runGames;
        QStringList missing;
        for (const auto& value : entries) {
            const auto entry = value.toObject();
            const QString id = entry.value("id").toString();
            const int weight = entry.value("weight").toInt(-1);
            auto found = std::find_if(games_.begin(), games_.end(), [&](const rr::Game& game) { return qs(game.id) == id; });
            if (found == games_.end() || weight < 0 || weight > 500) {
                QMessageBox::warning(this, "Checkpoint unavailable", "One or more games from this run are no longer in your library.");
                return;
            }
            const bool currentBuild = nativeBuildIsCurrent(*found) &&
                !found->executablePath.empty() && QFileInfo::exists(qs(found->executablePath));
            if (!currentBuild) missing << qs(found->title);
            rr::Game copy = *found;
            copy.selectionWeight = weight;
            runGames.push_back(std::move(copy));
        }
        if (!missing.isEmpty()) {
            QMessageBox::warning(this, "Rebuild games to resume", "Build or refresh these native games first:\n\n" + missing.join("\n"));
            return;
        }
        std::vector<std::size_t> indexes;
        for (std::size_t i = 0; i < runGames.size(); ++i) indexes.push_back(i);
        rr::RunSettings settings;
        settings.rampStyle = static_cast<rr::RampStyle>(ramp);
        auto* run = new RunWindow(runGames, indexes, goal, startingLives, root.value("seed").toString(), settings,
            nullptr, root.value("blind").toBool(), static_cast<std::size_t>(stage), lives, statePath,
            std::max<qint64>(0, root.value("elapsedMs").toVariant().toLongLong()),
            RunMode::ClassicHearts, 300, levelsCleared);
        attachActiveRun(run);
        run->begin();
        run->show();
    }
    void startRun() {
        std::vector<std::size_t> selected = selectedGameIndexes();
        if (selected.empty()) {
            QMessageBox::information(this, "Choose games", "Select at least one imported ROM to include in your run."); return;
        }
        const bool hasPositiveWeight = std::any_of(selected.begin(), selected.end(), [&](std::size_t index) {
            return games_[index].selectionWeight > 0;
        });
        if (!hasPositiveWeight) {
            QMessageBox::information(this, "Set a game weight", "At least one selected game must have a weight above 0%."); return;
        }
        QStringList missing;
        for (auto index : selected) {
            const auto& game = games_[index];
            const bool staleBuild = !nativeBuildIsCurrent(game);
            if (staleBuild || game.executablePath.empty() || !QFileInfo::exists(qs(game.executablePath)))
                missing << qs(game.title);
        }
        if (!missing.isEmpty()) {
            QMessageBox::warning(this, "Build or refresh selected games",
                "Use BUILD or UPDATE beside each listed ROM (or UPDATE OUTDATED at the top) to build or refresh its native runner before starting the roulette:\n\n" + missing.join("\n")); return;
        }
        if (seedInput_->text().trimmed().isEmpty()) seedInput_->setText(generatedSeed());
        saveLibrary();
        std::vector<rr::Game> runGames = games_;
        rr::RunSettings runSettings;
        runSettings.rampStyle = static_cast<rr::RampStyle>(rampStyle_);
        runMode_ = softcoreEnabled_ ? RunMode::SoftcoreMedals : RunMode::ClassicHearts;
        const int courseGoal = softcoreEnabled_ ? 1 : goalSpin_->value();
        auto* run = new RunWindow(runGames, selected, courseGoal, livesSpin_->value(),
            seedInput_->text().trimmed(), runSettings, nullptr, false, 0, -1, {}, 0,
            runMode_, survivalMinutes_ * 60);
        attachActiveRun(run);
        connect(run, &QObject::destroyed, this, [this] { refreshTable(); });
        run->begin();
        run->show();
        seedInput_->setText(generatedSeed());
    }
    void openGameOptionsDialog(const std::string& id) {
        const rr::Game* targetGame = nullptr;
        for (const auto& game : games_) {
            if (game.id == id) {
                targetGame = &game;
                break;
            }
        }
        if (!targetGame) return;

        QDialog dlg(this);
        dlg.setWindowTitle(QString("%1 — Game Options").arg(qs(targetGame->title)));
        dlg.setMinimumWidth(440);
        dlg.setStyleSheet(
            "QDialog{background:#141e2d;color:#f4f1e9;}"
            "QLabel{color:#f4f1e9;}"
            "QCheckBox{color:#f4f1e9;}");
        auto* root = new QVBoxLayout(&dlg);
        root->setContentsMargins(18, 16, 18, 16);
        root->setSpacing(12);

        auto* titleLabel = new QLabel(QString("%1 OPTIONS").arg(qs(targetGame->title).toUpper()));
        titleLabel->setStyleSheet("font-size:13px;font-weight:800;letter-spacing:.8px;color:#c5f36b;");
        root->addWidget(titleLabel);

        auto* includeInPoolCheck = new QCheckBox("Include in Roulette Pool");
        const auto selectedIt = useSelection_.find(targetGame->id);
        includeInPoolCheck->setChecked(selectedIt == useSelection_.end() || selectedIt->second);
        includeInPoolCheck->setStyleSheet("font-weight:600;");
        root->addWidget(includeInPoolCheck);

        auto* weightRow = new QHBoxLayout;
        auto* weightLabel = new QLabel("SELECTION WEIGHT");
        weightLabel->setStyleSheet("color:#9eb0c4;font-size:10px;font-weight:700;letter-spacing:.6px;");
        auto* weightSpin = new WheelSafeSpinBox;
        weightSpin->setRange(0, 500);
        weightSpin->setSuffix("%");
        weightSpin->setValue(std::clamp(targetGame->selectionWeight, 0, 500));
        styleInput(weightSpin);
        weightRow->addWidget(weightLabel);
        weightRow->addStretch(1);
        weightRow->addWidget(weightSpin);
        root->addLayout(weightRow);

        QSettings settings;
        QSpinBox* tetrisTimeLimit = nullptr;
        QSpinBox* tetrisGoalLines = nullptr;
        QCheckBox* sb3AllSubstagesCheck = nullptr;
        QComboBox* drMarioSpeedCombo = nullptr;

        if (targetGame->title == "Tetris") {
            auto* desc = new QLabel("Configure your Tetris stage time limit and line clear goal.");
            desc->setWordWrap(true);
            desc->setStyleSheet("color:#9eb0c4;font-size:11px;");
            root->addWidget(desc);

            auto* grid = new QGridLayout;
            grid->setHorizontalSpacing(14);
            grid->setVerticalSpacing(6);
            auto* timeLabel = new QLabel("TIME LIMIT");
            timeLabel->setStyleSheet("color:#9eb0c4;font-size:10px;font-weight:700;letter-spacing:.6px;");
            auto* goalLabel = new QLabel("LINE GOAL");
            goalLabel->setStyleSheet("color:#9eb0c4;font-size:10px;font-weight:700;letter-spacing:.6px;");

            tetrisTimeLimit = new WheelSafeSpinBox;
            tetrisTimeLimit->setRange(30, 600);
            tetrisTimeLimit->setSuffix(" s");
            tetrisTimeLimit->setValue(std::clamp(settings.value("tetris/timeLimitSeconds", 180).toInt(), 30, 600));
            styleInput(tetrisTimeLimit);

            tetrisGoalLines = new WheelSafeSpinBox;
            tetrisGoalLines->setRange(1, 100);
            tetrisGoalLines->setSuffix(" lines");
            tetrisGoalLines->setValue(std::clamp(settings.value("tetris/goalLines", 10).toInt(), 1, 100));
            styleInput(tetrisGoalLines);

            grid->addWidget(timeLabel, 0, 0);
            grid->addWidget(goalLabel, 0, 1);
            grid->addWidget(tetrisTimeLimit, 1, 0);
            grid->addWidget(tetrisGoalLines, 1, 1);
            grid->setColumnStretch(0, 1);
            grid->setColumnStretch(1, 1);
            root->addLayout(grid);
        } else if (targetGame->title == "Super Bomberman 3") {
            sb3AllSubstagesCheck = new QCheckBox("Require all remaining substages in the World (through the World Boss)");
            sb3AllSubstagesCheck->setChecked(settings.value("superBomberman3/allSubstages", false).toBool());
            sb3AllSubstagesCheck->setStyleSheet("font-weight:600;");
            root->addWidget(sb3AllSubstagesCheck);

            auto* hint = new QLabel(
                "When off (default), clearing a drawn substage completes immediately when advancing to the next substage. "
                "When on, you must clear every remaining substage in that World through its Boss.");
            hint->setWordWrap(true);
            hint->setStyleSheet("color:#8f9fb2;font-size:11px;");
            root->addWidget(hint);
        } else if (targetGame->title == "Dr. Mario") {
            auto* speedRow = new QHBoxLayout;
            auto* speedLabel = new QLabel("PILL FALL SPEED");
            speedLabel->setStyleSheet("color:#9eb0c4;font-size:10px;font-weight:700;letter-spacing:.6px;");
            drMarioSpeedCombo = new QComboBox;
            drMarioSpeedCombo->addItem("LOW", 0);
            drMarioSpeedCombo->addItem("MED (Default)", 1);
            drMarioSpeedCombo->addItem("HI", 2);
            const int savedSpeed = std::clamp(settings.value("drMario/pillSpeed", 1).toInt(), 0, 2);
            drMarioSpeedCombo->setCurrentIndex(savedSpeed);
            styleInput(drMarioSpeedCombo);
            speedRow->addWidget(speedLabel);
            speedRow->addStretch(1);
            speedRow->addWidget(drMarioSpeedCombo);
            root->addLayout(speedRow);

            auto* hint = new QLabel(
                "Controls the capsule fall speed ($030B) applied when Dr. Mario starts a drawn bottle.");
            hint->setWordWrap(true);
            hint->setStyleSheet("color:#8f9fb2;font-size:11px;");
            root->addWidget(hint);
        } else {
            auto* hint = new QLabel("No additional game-specific runner options for this title.");
            hint->setWordWrap(true);
            hint->setStyleSheet("color:#8f9fb2;font-size:11px;");
            root->addWidget(hint);
        }

        auto* actions = new QHBoxLayout;
        actions->addStretch(1);
        auto* cancelBtn = new QPushButton("CANCEL");
        cancelBtn->setObjectName("secondary");
        cancelBtn->setFixedHeight(34);
        cancelBtn->setStyleSheet(
            "QPushButton{background:#344960;border:0;border-radius:0;color:#c5f36b;"
            "padding:0 16px;font-size:12px;font-weight:700;min-height:0;}"
            "QPushButton:hover{background:#405c73;}");
        auto* saveBtn = new QPushButton("SAVE");
        saveBtn->setObjectName("primary");
        saveBtn->setFixedHeight(34);
        saveBtn->setStyleSheet(
            "QPushButton{background:#c5f36b;border:0;border-radius:0;color:#171a14;"
            "padding:0 16px;font-size:12px;font-weight:800;letter-spacing:.6px;min-height:0;}"
            "QPushButton:hover{background:#d9ff83;}");
        connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
        connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
        actions->addWidget(cancelBtn);
        actions->addWidget(saveBtn);
        root->addLayout(actions);

        if (dlg.exec() == QDialog::Accepted) {
            if (auto* mutableGame = findGame(targetGame->id)) {
                mutableGame->selectionWeight = weightSpin->value();
            }
            useSelection_[targetGame->id] = includeInPoolCheck->isChecked();
            if (tetrisTimeLimit && tetrisGoalLines) {
                settings.setValue("tetris/timeLimitSeconds", tetrisTimeLimit->value());
                settings.setValue("tetris/goalLines", tetrisGoalLines->value());
            }
            if (sb3AllSubstagesCheck) {
                settings.setValue("superBomberman3/allSubstages", sb3AllSubstagesCheck->isChecked());
            }
            if (drMarioSpeedCombo) {
                settings.setValue("drMario/pillSpeed", std::clamp(drMarioSpeedCombo->currentData().toInt(), 0, 2));
            }
            saveLibrary();
            QTimer::singleShot(0, this, [this] { refreshTable(); });
        }
    }
    void practiceGame(const std::string& id) {
        if (activeRun_) {
            QMessageBox::information(this, "Run in progress", "Close the active run window before launching solo practice.");
            return;
        }
        std::size_t foundIndex = games_.size();
        for (std::size_t i = 0; i < games_.size(); ++i) {
            if (games_[i].id == id) {
                foundIndex = i;
                break;
            }
        }
        if (foundIndex >= games_.size()) return;
        const auto& game = games_[foundIndex];
        if (!nativeBuildIsCurrent(game) || game.executablePath.empty() || !QFileInfo::exists(qs(game.executablePath))) {
            QMessageBox::warning(this, "Build or update game",
                QString("Build or update %1 first before practicing it.").arg(qs(game.title)));
            return;
        }
        std::vector<rr::Game> runGames = games_;
        runGames[foundIndex].selectionWeight = std::max(100, runGames[foundIndex].selectionWeight);
        rr::RunSettings runSettings;
        runSettings.rampStyle = static_cast<rr::RampStyle>(rampStyle_);
        const QString seed = generatedSeed();
        auto* run = new RunWindow(runGames, {foundIndex}, 1, 1, seed, runSettings,
                                  nullptr, false, 0, -1, {}, 0, RunMode::ClassicHearts, 300, -1, true);
        attachActiveRun(run, false);
        run->onPlayAgain = [this, id] {
            QTimer::singleShot(0, this, [this, id] { practiceGame(id); });
        };
        connect(run, &QObject::destroyed, this, [this] { refreshTable(); });
        run->begin();
        run->show();
    }
    void applyPresetSelection(const std::function<bool(const rr::Game&)>& predicate, const QString& label) {
        if (games_.empty()) {
            QMessageBox::information(this, "No imported games", "Import supported ROMs first before applying a preset.");
            return;
        }
        int matched = 0;
        for (const auto& game : games_) {
            const bool selected = predicate(game);
            useSelection_[game.id] = selected;
            if (selected) ++matched;
        }
        saveLibrary();
        refreshTable();
        statusBar()->showMessage(QString("Preset \"%1\" applied: %2 of %3 imported game%4 selected.")
            .arg(label).arg(matched).arg(games_.size()).arg(games_.size() == 1 ? QStringLiteral("") : QStringLiteral("s")), 6000);
    }
    void saveCustomPreset() {
        if (games_.empty()) {
            QMessageBox::information(this, "No imported games", "Import and select games first before saving a preset.");
            return;
        }
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Save Pool Preset",
            "Preset name (saves selected games and weights):", QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;

        QSettings settings;
        QVariantList presets = settings.value("library/customPresets").toList();
        QVariantMap weights;
        QStringList selectedIds;
        for (const auto& game : games_) {
            const auto it = useSelection_.find(game.id);
            const bool use = (it == useSelection_.end() || it->second);
            if (use) selectedIds << qs(game.id);
            weights.insert(qs(game.id), game.selectionWeight);
        }
        QVariantMap entry;
        entry.insert("name", name);
        entry.insert("selectedIds", selectedIds);
        entry.insert("weights", weights);

        bool replaced = false;
        for (int i = 0; i < presets.size(); ++i) {
            if (presets[i].toMap().value("name").toString().compare(name, Qt::CaseInsensitive) == 0) {
                presets[i] = entry;
                replaced = true;
                break;
            }
        }
        if (!replaced) presets.push_back(entry);
        settings.setValue("library/customPresets", presets);
        settings.sync();
        statusBar()->showMessage(QString("Saved pool preset \"%1\" (%2 selected).").arg(name).arg(selectedIds.size()), 6000);
    }
    void populatePresetsMenu(QMenu* menu) {
        menu->clear();
        auto addBuiltin = [this, menu](const QString& title, std::function<bool(const rr::Game&)> pred) {
            QAction* act = menu->addAction(title);
            connect(act, &QAction::triggered, this, [this, title, pred = std::move(pred)] {
                applyPresetSelection(pred, title);
            });
        };
        addBuiltin("All Imported Games", [](const rr::Game&) { return true; });
        addBuiltin("Built & Ready Only", [this](const rr::Game& g) {
            return nativeBuildIsCurrent(g) && !g.executablePath.empty() && QFileInfo::exists(qs(g.executablePath));
        });
        addBuiltin("NES Classics Only", [](const rr::Game& g) { return g.console == "NES"; });
        addBuiltin("SNES Classics Only", [](const rr::Game& g) { return g.console == "SNES"; });
        addBuiltin("Genesis Classics Only", [](const rr::Game& g) { return g.console == "Genesis"; });
        addBuiltin("Mega Man & Mega Man X Series", [](const rr::Game& g) {
            return g.series == "Mega Man" || g.series == "Mega Man X";
        });
        addBuiltin("Accessible / Chill (1-3 Stars)", [](const rr::Game& g) { return g.difficulty <= 3; });
        addBuiltin("Gauntlet / Hardcore (4-5 Stars)", [](const rr::Game& g) { return g.difficulty >= 4; });

        QSettings settings;
        const QVariantList custom = settings.value("library/customPresets").toList();
        if (!custom.isEmpty()) {
            menu->addSeparator();
            for (const QVariant& item : custom) {
                const QVariantMap map = item.toMap();
                const QString name = map.value("name").toString();
                if (name.isEmpty()) continue;
                QAction* act = menu->addAction(QStringLiteral("★ ") + name);
                connect(act, &QAction::triggered, this, [this, map, name] {
                    const QStringList ids = map.value("selectedIds").toStringList();
                    const QSet<QString> idSet(ids.begin(), ids.end());
                    const QVariantMap weights = map.value("weights").toMap();
                    for (auto& game : games_) {
                        const QString qid = qs(game.id);
                        useSelection_[game.id] = idSet.contains(qid);
                        if (weights.contains(qid)) {
                            game.selectionWeight = std::clamp(weights.value(qid).toInt(), 0, 500);
                        }
                    }
                    saveLibrary();
                    refreshTable();
                    statusBar()->showMessage(QString("Loaded custom preset \"%1\".").arg(name), 6000);
                });
            }
        }
        menu->addSeparator();
        QAction* saveAct = menu->addAction("Save Current Pool as Preset…");
        connect(saveAct, &QAction::triggered, this, [this] { saveCustomPreset(); });
        if (!custom.isEmpty()) {
            QMenu* deleteMenu = menu->addMenu("Delete Saved Preset");
            for (const QVariant& item : custom) {
                const QString name = item.toMap().value("name").toString();
                if (name.isEmpty()) continue;
                QAction* delAct = deleteMenu->addAction(name);
                connect(delAct, &QAction::triggered, this, [this, name] {
                    QSettings s;
                    QVariantList list = s.value("library/customPresets").toList();
                    list.erase(std::remove_if(list.begin(), list.end(), [&name](const QVariant& v) {
                        return v.toMap().value("name").toString() == name;
                    }), list.end());
                    s.setValue("library/customPresets", list);
                    s.sync();
                    statusBar()->showMessage(QString("Deleted preset \"%1\".").arg(name), 5000);
                });
            }
        }
    }
    void previewCourseDialog() {
        const std::vector<std::size_t> selected = selectedGameIndexes();
        if (selected.empty()) {
            QMessageBox::information(this, "Choose games", "Select at least one imported ROM to preview its seeded course.");
            return;
        }
        const bool hasPositiveWeight = std::any_of(selected.begin(), selected.end(), [&](std::size_t index) {
            return games_[index].selectionWeight > 0;
        });
        if (!hasPositiveWeight) {
            QMessageBox::information(this, "Set a game weight", "At least one selected game must have a weight above 0%.");
            return;
        }
        if (seedInput_->text().trimmed().isEmpty()) seedInput_->setText(generatedSeed());

        QDialog dialog(this);
        dialog.setWindowTitle("Retro Roulette · Course Preview");
        dialog.resize(840, 560);
        auto* layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(16, 16, 16, 16);
        layout->setSpacing(10);

        auto* headerLbl = new QLabel;
        headerLbl->setWordWrap(true);
        headerLbl->setTextFormat(Qt::RichText);
        headerLbl->setStyleSheet("background:#182536;border-left:3px solid #c5f36b;color:#e6eef6;padding:10px 12px;font-size:12px;");
        layout->addWidget(headerLbl);

        auto* table = new QTableWidget;
        table->setColumnCount(5);
        table->setHorizontalHeaderLabels({"#", "Game", "Console", "Stage / Challenge", "Stars"});
        table->verticalHeader()->setVisible(false);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionMode(QAbstractItemView::NoSelection);
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
        table->setColumnWidth(0, 44);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
        table->setColumnWidth(2, 74);
        table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
        table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
        table->setColumnWidth(4, 92);
        table->setStyleSheet(
            "QTableWidget{background:#152132;border:1px solid #263950;color:#e5e3dc;font-size:12px;}"
            "QHeaderView::section{background:#293b52;color:#cdd7e3;border:0;border-bottom:1px solid #3a506b;padding:7px 6px;font:10px sans-serif;font-weight:800;letter-spacing:.6px;}"
            "QTableWidget::item{border:0;border-bottom:1px solid #1f3146;padding:4px 6px;}");
        layout->addWidget(table, 1);

        auto* mixLabel = new QLabel;
        mixLabel->setWordWrap(true);
        mixLabel->setStyleSheet("color:#9eb0c4;font-size:11px;");
        layout->addWidget(mixLabel);

        auto* buttons = new QHBoxLayout;
        auto* rerollBtn = new QPushButton(QString::fromUtf8("🎲  Reroll Seed"));
        rerollBtn->setObjectName("secondary");
        auto* startBtn = new QPushButton("SPIN UP THIS SEED  ↗");
        startBtn->setObjectName("primary");
        auto* closeBtn = new QPushButton("Close");
        closeBtn->setObjectName("secondary");
        buttons->addWidget(rerollBtn);
        buttons->addStretch(1);
        buttons->addWidget(closeBtn);
        buttons->addWidget(startBtn);
        layout->addLayout(buttons);

        auto populate = [this, &selected, headerLbl, table, mixLabel, startBtn] {
            const QString seed = seedInput_->text().trimmed();
            rr::RunSettings settings;
            settings.rampStyle = static_cast<rr::RampStyle>(rampStyle_);
            const int courseGoal = softcoreEnabled_ ? 1 : goalSpin_->value();
            const int hearts = livesSpin_->value();
            const int extraStages = softcoreEnabled_
                ? std::max(11, static_cast<int>(selected.size()) * 2 - 1)
                : std::max(0, hearts - 1);
            const auto run = rr::makeRun(games_, selected, courseGoal, ss(seed), settings, extraStages);
            const QString modeText = softcoreEnabled_
                ? QString("Softcore Survival (%1 min, first %2 stages shown)").arg(survivalMinutes_).arg(run.size())
                : QString("Classic Hearts · %1 levels to clear · %2 hearts (%3 max stages)").arg(courseGoal).arg(hearts).arg(run.size());
            headerLbl->setText(QString("<b>Seed:</b> <span style='color:#c5f36b;font-family:monospace'>%1</span> &nbsp;·&nbsp; %2 &nbsp;·&nbsp; %3")
                .arg(seed.toHtmlEscaped(), modeText, rampStyleName(settings.rampStyle, true)));

            table->setRowCount(static_cast<int>(run.size()));
            std::unordered_map<std::string, int> counts;
            bool allBuilt = true;
            for (int i = 0; i < static_cast<int>(run.size()); ++i) {
                const auto& st = run[static_cast<std::size_t>(i)];
                const auto& g = games_[st.gameIndex];
                ++counts[g.title];
                const bool built = nativeBuildIsCurrent(g) && !g.executablePath.empty() && QFileInfo::exists(qs(g.executablePath));
                if (!built) allBuilt = false;
                const QString stageText = formatStageTargetLabel(g, st).detail;
                const QString stars = QString(g.difficulty, QChar(0x2605)) + QString(std::max(0, 5 - g.difficulty), QChar(0x2606));
                auto* numItem = new QTableWidgetItem(QString::number(i + 1));
                numItem->setTextAlignment(Qt::AlignCenter);
                auto* titleItem = new QTableWidgetItem(built ? qs(g.title) : (qs(g.title) + QStringLiteral(" (needs build)")));
                if (!built) titleItem->setForeground(QColor("#e5c15b"));
                auto* consoleItem = new QTableWidgetItem(qs(g.console));
                consoleItem->setTextAlignment(Qt::AlignCenter);
                auto* stageItem = new QTableWidgetItem(stageText);
                auto* starItem = new QTableWidgetItem(stars);
                starItem->setForeground(QColor("#c5f36b"));
                starItem->setTextAlignment(Qt::AlignCenter);
                table->setItem(i, 0, numItem);
                table->setItem(i, 1, titleItem);
                table->setItem(i, 2, consoleItem);
                table->setItem(i, 3, stageItem);
                table->setItem(i, 4, starItem);
            }
            std::vector<std::pair<std::string, int>> dist(counts.begin(), counts.end());
            std::sort(dist.begin(), dist.end(), [](const auto& a, const auto& b) {
                return a.second != b.second ? a.second > b.second : a.first < b.first;
            });
            QStringList distParts;
            for (const auto& [title, cnt] : dist) {
                distParts << QString("%1 ×%2").arg(qs(title)).arg(cnt);
            }
            mixLabel->setText("Game mix across course: " + distParts.join(QStringLiteral("  ·  ")));
            startBtn->setEnabled(allBuilt);
            startBtn->setToolTip(allBuilt ? QStringLiteral("Launch this exact course immediately.")
                                          : QStringLiteral("Build all selected games first to launch."));
        };

        connect(rerollBtn, &QPushButton::clicked, &dialog, [this, populate] {
            seedInput_->setText(generatedSeed());
            populate();
        });
        connect(startBtn, &QPushButton::clicked, &dialog, [this, &dialog] {
            dialog.accept();
            startRun();
        });
        connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
        populate();
        dialog.exec();
    }
    void openHistoryAndStatsDialog() {
        auto history = std::make_shared<std::vector<rr::RunHistoryEntry>>(loadRunHistory());

        QDialog dialog(this);
        dialog.setWindowTitle("Retro Roulette · Run History & Career Stats");
        dialog.resize(1040, 680);
        auto* outer = new QVBoxLayout(&dialog);
        outer->setContentsMargins(16, 16, 16, 16);
        outer->setSpacing(12);

        auto* kpiLayout = new QGridLayout;
        kpiLayout->setSpacing(8);
        std::vector<QLabel*> kpiValueLabels;
        const QStringList kpiTitles{
            "TOTAL RUNS", "RUN WINS", "WIN RATE", "BEST STREAK",
            "FASTEST CLEAR", "LEVELS CLEARED", "ACTIVE PLAYTIME"
        };
        for (int i = 0; i < kpiTitles.size(); ++i) {
            auto* card = new QFrame;
            card->setStyleSheet("QFrame{background:#182536;border:1px solid #2b3f57;}");
            auto* cardBox = new QVBoxLayout(card);
            cardBox->setContentsMargins(10, 8, 10, 8);
            cardBox->setSpacing(2);
            auto* lbl = new QLabel(kpiTitles[i]);
            lbl->setStyleSheet("color:#8ea2b8;font:9px sans-serif;font-weight:800;letter-spacing:.7px;border:0;");
            auto* val = new QLabel("—");
            val->setStyleSheet("color:#c5f36b;font-size:16px;font-weight:800;font-family:monospace;border:0;");
            cardBox->addWidget(lbl);
            cardBox->addWidget(val);
            kpiLayout->addWidget(card, 0, i);
            kpiValueLabels.push_back(val);
        }
        outer->addLayout(kpiLayout);

        auto* tabs = new QTabWidget;
        outer->addWidget(tabs, 1);

        // Tab 1: Run History + Stage Splits
        auto* historyTab = new QWidget;
        auto* historyRow = new QHBoxLayout(historyTab);
        historyRow->setContentsMargins(10, 10, 10, 10);
        historyRow->setSpacing(12);

        auto* runsTable = new QTableWidget;
        runsTable->setColumnCount(7);
        runsTable->setHorizontalHeaderLabels({"Date", "Mode", "Outcome", "Levels", "Hearts", "Time", "Seed"});
        runsTable->verticalHeader()->setVisible(false);
        runsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        runsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        runsTable->setSelectionMode(QAbstractItemView::SingleSelection);
        runsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        runsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        runsTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        runsTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
        runsTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
        runsTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
        runsTable->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Stretch);
        runsTable->setStyleSheet(
            "QTableWidget{background:#152132;border:1px solid #263950;color:#e5e3dc;font-size:12px;}"
            "QHeaderView::section{background:#293b52;color:#cdd7e3;border:0;border-bottom:1px solid #3a506b;padding:7px 6px;font:10px sans-serif;font-weight:800;}"
            "QTableWidget::item{border:0;border-bottom:1px solid #1f3146;padding:4px 6px;}"
            "QTableWidget::item:selected{background:#29463c;color:#c5f36b;}");
        historyRow->addWidget(runsTable, 3);

        auto* detailPane = new QFrame;
        detailPane->setStyleSheet("QFrame{background:#162334;border:1px solid #2b3f57;}");
        auto* detailLayout = new QVBoxLayout(detailPane);
        detailLayout->setContentsMargins(12, 12, 12, 12);
        detailLayout->setSpacing(8);
        auto* detailTitle = new QLabel("Select a run to inspect its stage splits.");
        detailTitle->setWordWrap(true);
        detailTitle->setStyleSheet("color:#e5edf5;font-size:12px;border:0;");
        detailLayout->addWidget(detailTitle);

        auto* splitsTable = new QTableWidget;
        splitsTable->setColumnCount(5);
        splitsTable->setHorizontalHeaderLabels({"#", "Game", "Stage", "Result", "Time"});
        splitsTable->verticalHeader()->setVisible(false);
        splitsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        splitsTable->setSelectionMode(QAbstractItemView::NoSelection);
        splitsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
        splitsTable->setColumnWidth(0, 36);
        splitsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        splitsTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        splitsTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
        splitsTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
        splitsTable->setStyleSheet(runsTable->styleSheet());
        detailLayout->addWidget(splitsTable, 1);

        auto* detailActions = new QHBoxLayout;
        auto* copyBtn = new QPushButton("COPY SUMMARY");
        copyBtn->setObjectName("secondary");
        auto* applySeedBtn = new QPushButton("USE SEED");
        applySeedBtn->setObjectName("secondary");
        auto* deleteBtn = new QPushButton("DELETE RUN");
        deleteBtn->setObjectName("secondary");
        detailActions->addWidget(copyBtn);
        detailActions->addWidget(applySeedBtn);
        detailActions->addWidget(deleteBtn);
        detailLayout->addLayout(detailActions);
        historyRow->addWidget(detailPane, 2);
        tabs->addTab(historyTab, "Run History & Splits");

        // Tab 2: Game Mastery
        auto* masteryTab = new QWidget;
        auto* masteryLayout = new QVBoxLayout(masteryTab);
        masteryLayout->setContentsMargins(10, 10, 10, 10);
        auto* masteryTable = new QTableWidget;
        masteryTable->setColumnCount(7);
        masteryTable->setHorizontalHeaderLabels({
            "Game", "Console", "Plays", "Clears", "Win Rate", "Lives Lost", "Fastest Clear"
        });
        masteryTable->verticalHeader()->setVisible(false);
        masteryTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        masteryTable->setSelectionMode(QAbstractItemView::NoSelection);
        masteryTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int c = 1; c < 7; ++c) masteryTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
        masteryTable->setStyleSheet(runsTable->styleSheet());
        masteryLayout->addWidget(masteryTable);
        tabs->addTab(masteryTab, "Game Mastery");

        auto* footer = new QHBoxLayout;
        auto* clearAllBtn = new QPushButton("CLEAR HISTORY");
        clearAllBtn->setObjectName("secondary");
        auto* closeBtn = new QPushButton("Close");
        closeBtn->setObjectName("primary");
        footer->addWidget(clearAllBtn);
        footer->addStretch(1);
        footer->addWidget(closeBtn);
        outer->addLayout(footer);

        auto showSplitDetails = [history, detailTitle, splitsTable, copyBtn, applySeedBtn, deleteBtn](int row) {
            const int idx = static_cast<int>(history->size()) - 1 - row;
            if (row < 0 || idx < 0 || idx >= static_cast<int>(history->size())) {
                detailTitle->setText(history->empty()
                    ? QStringLiteral("No completed or recorded runs yet. Play a Classic Hearts or Softcore Survival run to record splits.")
                    : QStringLiteral("Select a run to inspect its stage splits."));
                splitsTable->setRowCount(0);
                copyBtn->setEnabled(false);
                applySeedBtn->setEnabled(false);
                deleteBtn->setEnabled(false);
                return;
            }
            const auto& entry = (*history)[static_cast<std::size_t>(idx)];
            const QString modeLabel = entry.softcore ? QStringLiteral("Softcore") : QStringLiteral("Classic");
            detailTitle->setText(QString("%1  ·  %2  ·  Seed: %3  ·  %4 (%5)")
                .arg(qs(entry.timestampUtc), modeLabel, entry.blindMode ? QStringLiteral("BLIND") : qs(entry.seed),
                     qs(rr::runOutcomeLabel(entry.outcome)), qs(rr::formatDurationMs(entry.totalDurationMs))));
            splitsTable->setRowCount(static_cast<int>(entry.splits.size()));
            for (int i = 0; i < static_cast<int>(entry.splits.size()); ++i) {
                const auto& sp = entry.splits[static_cast<std::size_t>(i)];
                auto* idxItem = new QTableWidgetItem(QString::number(sp.stageNumber));
                idxItem->setTextAlignment(Qt::AlignCenter);
                auto* gameItem = new QTableWidgetItem(qs(sp.gameTitle));
                auto* stageItem = new QTableWidgetItem(sp.targetLabel.empty() ? QStringLiteral("First Clear") : qs(sp.targetLabel));
                auto* resItem = new QTableWidgetItem(qs(rr::stageOutcomeLabel(sp.outcome)));
                resItem->setTextAlignment(Qt::AlignCenter);
                resItem->setForeground(sp.outcome == rr::StageOutcome::Cleared ? QColor("#c5f36b")
                    : (sp.outcome == rr::StageOutcome::LifeLost ? QColor("#ff7b7b") : QColor("#d9c27a")));
                auto* durItem = new QTableWidgetItem(qs(rr::formatDurationMs(sp.durationMs)));
                durItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                splitsTable->setItem(i, 0, idxItem);
                splitsTable->setItem(i, 1, gameItem);
                splitsTable->setItem(i, 2, stageItem);
                splitsTable->setItem(i, 3, resItem);
                splitsTable->setItem(i, 4, durItem);
            }
            copyBtn->setEnabled(true);
            applySeedBtn->setEnabled(!entry.blindMode && !entry.seed.empty());
            deleteBtn->setEnabled(true);
        };

        auto refreshAll = [history, kpiValueLabels, runsTable, masteryTable, showSplitDetails] {
            const rr::CareerStatsSummary stats = rr::computeCareerStats(*history);
            std::int64_t totalTimeMs = 0;
            for (const auto& e : *history) totalTimeMs += std::max<std::int64_t>(0, e.totalDurationMs);

            kpiValueLabels[0]->setText(QString::number(stats.totalRuns));
            kpiValueLabels[1]->setText(QString::number(stats.classicWins));
            kpiValueLabels[2]->setText(stats.classicRuns > 0
                ? QString::number((stats.classicWins * 100) / stats.classicRuns) + "%"
                : QStringLiteral("—"));
            kpiValueLabels[3]->setText(QString::number(stats.bestWinStreak));
            kpiValueLabels[4]->setText(stats.fastestWinMs > 0 ? qs(rr::formatDurationMs(stats.fastestWinMs)) : QStringLiteral("—"));
            kpiValueLabels[5]->setText(QString::number(stats.totalStagesCleared));
            kpiValueLabels[6]->setText(totalTimeMs > 0 ? qs(rr::formatDurationMs(totalTimeMs)) : QStringLiteral("00:00"));

            runsTable->blockSignals(true);
            runsTable->setRowCount(static_cast<int>(history->size()));
            for (int row = 0; row < static_cast<int>(history->size()); ++row) {
                const auto& entry = (*history)[history->size() - 1 - static_cast<std::size_t>(row)];
                const QDateTime dt = QDateTime::fromString(qs(entry.timestampUtc), Qt::ISODate);
                const QString when = dt.isValid() ? dt.toLocalTime().toString("MM-dd HH:mm") : qs(entry.timestampUtc).left(16);
                const QString modeStr = entry.softcore ? QStringLiteral("Softcore") : QStringLiteral("Hearts");
                const QString outcomeStr = qs(rr::runOutcomeLabel(entry.outcome));
                auto* dateItem = new QTableWidgetItem(when);
                auto* modeItem = new QTableWidgetItem(modeStr);
                auto* outItem = new QTableWidgetItem(outcomeStr);
                outItem->setTextAlignment(Qt::AlignCenter);
                outItem->setForeground((entry.outcome == rr::RunOutcome::Won || entry.outcome == rr::RunOutcome::MedalEarned)
                    ? QColor("#c5f36b")
                    : (entry.outcome == rr::RunOutcome::Quit ? QColor("#d9c27a") : QColor("#ff7b7b")));
                auto* lvlItem = new QTableWidgetItem(entry.softcore
                    ? QString::number(entry.levelsCleared)
                    : QString("%1/%2").arg(entry.levelsCleared).arg(entry.goal));
                lvlItem->setTextAlignment(Qt::AlignCenter);
                auto* hrtItem = new QTableWidgetItem(QString("%1/%2").arg(entry.heartsRemaining).arg(entry.startingLives));
                hrtItem->setTextAlignment(Qt::AlignCenter);
                auto* timeItem = new QTableWidgetItem(qs(rr::formatDurationMs(entry.totalDurationMs)));
                timeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                auto* seedItem = new QTableWidgetItem(entry.blindMode ? QStringLiteral("BLIND") : qs(entry.seed));
                runsTable->setItem(row, 0, dateItem);
                runsTable->setItem(row, 1, modeItem);
                runsTable->setItem(row, 2, outItem);
                runsTable->setItem(row, 3, lvlItem);
                runsTable->setItem(row, 4, hrtItem);
                runsTable->setItem(row, 5, timeItem);
                runsTable->setItem(row, 6, seedItem);
            }
            runsTable->blockSignals(false);
            if (!history->empty()) {
                runsTable->selectRow(0);
                showSplitDetails(0);
            } else {
                showSplitDetails(-1);
            }

            masteryTable->setRowCount(static_cast<int>(stats.perGame.size()));
            for (int i = 0; i < static_cast<int>(stats.perGame.size()); ++i) {
                const auto& g = stats.perGame[static_cast<std::size_t>(i)];
                const int pct = g.appearances > 0 ? (g.clears * 100) / g.appearances : 0;
                auto* nameItem = new QTableWidgetItem(qs(g.gameTitle));
                auto* conItem = new QTableWidgetItem(qs(g.console));
                conItem->setTextAlignment(Qt::AlignCenter);
                auto* attItem = new QTableWidgetItem(QString::number(g.appearances));
                attItem->setTextAlignment(Qt::AlignCenter);
                auto* clrItem = new QTableWidgetItem(QString::number(g.clears));
                clrItem->setTextAlignment(Qt::AlignCenter);
                auto* pctItem = new QTableWidgetItem(QString("%1%").arg(pct));
                pctItem->setTextAlignment(Qt::AlignCenter);
                auto* dthItem = new QTableWidgetItem(QString::number(g.lifeLosses));
                dthItem->setTextAlignment(Qt::AlignCenter);
                auto* bestItem = new QTableWidgetItem(g.fastestClearMs >= 0 ? qs(rr::formatDurationMs(g.fastestClearMs)) : QStringLiteral("—"));
                bestItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                masteryTable->setItem(i, 0, nameItem);
                masteryTable->setItem(i, 1, conItem);
                masteryTable->setItem(i, 2, attItem);
                masteryTable->setItem(i, 3, clrItem);
                masteryTable->setItem(i, 4, pctItem);
                masteryTable->setItem(i, 5, dthItem);
                masteryTable->setItem(i, 6, bestItem);
            }
        };

        connect(runsTable, &QTableWidget::itemSelectionChanged, &dialog, [runsTable, showSplitDetails] {
            const auto selected = runsTable->selectionModel()->selectedRows();
            showSplitDetails(selected.isEmpty() ? -1 : selected.first().row());
        });
        connect(copyBtn, &QPushButton::clicked, &dialog, [this, history, runsTable] {
            const auto selected = runsTable->selectionModel()->selectedRows();
            if (selected.isEmpty()) return;
            const int row = selected.first().row();
            const int idx = static_cast<int>(history->size()) - 1 - row;
            if (row < 0 || idx < 0 || idx >= static_cast<int>(history->size())) return;
            QApplication::clipboard()->setText(qs(rr::formatRunSummaryText((*history)[static_cast<std::size_t>(idx)])));
            statusBar()->showMessage("Copied run summary and stage splits to clipboard.", 4000);
        });
        connect(applySeedBtn, &QPushButton::clicked, &dialog, [this, &dialog, history, runsTable] {
            const auto selected = runsTable->selectionModel()->selectedRows();
            if (selected.isEmpty()) return;
            const int row = selected.first().row();
            const int idx = static_cast<int>(history->size()) - 1 - row;
            if (row < 0 || idx < 0 || idx >= static_cast<int>(history->size())) return;
            const auto& entry = (*history)[static_cast<std::size_t>(idx)];
            if (entry.blindMode || entry.seed.empty()) return;
            if (seedInput_) seedInput_->setText(qs(entry.seed));
            if (!entry.softcore && goalSpin_ && livesSpin_) {
                goal_ = std::clamp(entry.goal, 1, 100);
                lives_ = std::clamp(entry.startingLives, 1, HeartsWidget::kMaxHearts);
                goalSpin_->setValue(goal_);
                livesSpin_->setValue(lives_);
                softcoreEnabled_ = false;
                runMode_ = RunMode::ClassicHearts;
                updateRunSummaryUi();
                saveLibrary();
            }
            dialog.accept();
            statusBar()->showMessage(QString("Loaded seed %1 into Run Setup.").arg(qs(entry.seed)), 5000);
        });
        connect(deleteBtn, &QPushButton::clicked, &dialog, [history, runsTable, refreshAll] {
            const auto selected = runsTable->selectionModel()->selectedRows();
            if (selected.isEmpty()) return;
            const int row = selected.first().row();
            const int idx = static_cast<int>(history->size()) - 1 - row;
            if (row < 0 || idx < 0 || idx >= static_cast<int>(history->size())) return;
            history->erase(history->begin() + idx);
            saveRunHistory(*history);
            refreshAll();
        });
        connect(clearAllBtn, &QPushButton::clicked, &dialog, [&dialog, history, refreshAll] {
            if (history->empty()) return;
            if (QMessageBox::question(&dialog, "Clear run history",
                    "Delete all recorded runs and career statistics?") != QMessageBox::Yes) return;
            history->clear();
            saveRunHistory(*history);
            refreshAll();
        });
        connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::accept);

        refreshAll();
        dialog.exec();
    }
    void attachActiveRun(RunWindow* run, bool allowPlayAgain = true) {
        run->setAttribute(Qt::WA_DeleteOnClose);
        activeRun_ = run;
        run->setRewindUnlocked(rewindUnlocked_);
        run->setSavestatesUnlocked(savestatesUnlocked_);
        run->setInvincibilityOverride(invincibilityEnabled_, invincibilityGames_);
        run->onOpenCheatMenu = [this] { openSecretInvincibilityDialog(); };
        run->onAudioSettingsChanged = [this] { cueVolumePercent_ = configuredCueVolumePercent(); };
        drainQueuedInvincibility();
        if (allowPlayAgain) {
            run->onPlayAgain = [this] {
                QTimer::singleShot(0, this, [this] {
                    if (seedInput_) seedInput_->setText(generatedSeed());
                    startRun();
                });
            };
        }
    }
    /* Fire a queued invincibility grant as soon as a game that supports it is
     * running, and only then.
     *
     * The grant is attempted once per stage launch: if the stage that just
     * started is not supported, the queue is left alone so the next supported
     * game still gets it. A viewer's points are never spent on nothing, and they
     * are never spent twice -- the entry is removed the moment it applies.
     */
    void drainQueuedInvincibility() {
        if (pendingInvincibility_.isEmpty() || !activeRun_) return;
        const int seconds = pendingInvincibility_.first();
        if (!activeRun_->grantInvincibilityFromTwitch(seconds)) return;
        pendingInvincibility_.removeFirst();
        statusBar()->showMessage(
            QStringLiteral("Queued invincibility applied for %1s.").arg(seconds), 9000);
        if (!pendingInvincibility_.isEmpty())
            QTimer::singleShot(0, this, [this] { drainQueuedInvincibility(); });
    }

    bool promptInvincibilityPassword() {
        if (invincibilitySessionUnlocked_) return true;
        QWidget* dialogParent = (activeRun_ && activeRun_->isVisible())
            ? static_cast<QWidget*>(activeRun_.data())
            : static_cast<QWidget*>(this);
        QDialog dialog(dialogParent);
        dialog.setWindowTitle("Restricted Access");
        dialog.setMinimumWidth(360);
        dialog.setStyleSheet(QStringLiteral(
            "QDialog{background:#101827;color:#f4f1e9;} "
            "QLabel{color:#dfe7ef;} "
            "QLineEdit{background:#162234;color:#f4f1e9;border:1px solid #354c66;padding:8px 10px;font:14px monospace;}"));
        auto* layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(18, 18, 18, 18);
        layout->setSpacing(10);

        auto* header = new QLabel("ENTER ACCESS CODE");
        header->setStyleSheet("color:#c5f36b;font-size:12px;font-weight:800;letter-spacing:1.4px;");
        auto* sub = new QLabel("Enter the hidden code to open the Universal Cheat & Testing Menu (rewind, save states, live cheats, RAM inspector, invincibility).");
        sub->setWordWrap(true);
        sub->setStyleSheet("color:#9eb0c4;font-size:11px;");
        auto* codeInput = new QLineEdit;
        codeInput->setEchoMode(QLineEdit::Password);
        codeInput->setPlaceholderText("••••");
        codeInput->setMaxLength(32);
        auto* errorLabel = new QLabel;
        errorLabel->setStyleSheet("color:#ff7b7b;font-size:11px;");
        errorLabel->setVisible(false);

        auto* buttons = new QHBoxLayout;
        buttons->addStretch(1);
        auto* cancelBtn = new QPushButton("Cancel");
        cancelBtn->setObjectName("secondary");
        auto* unlockBtn = new QPushButton("Unlock");
        unlockBtn->setObjectName("primary");
        unlockBtn->setDefault(true);
        buttons->addWidget(cancelBtn);
        buttons->addWidget(unlockBtn);

        layout->addWidget(header);
        layout->addWidget(sub);
        layout->addWidget(codeInput);
        layout->addWidget(errorLabel);
        layout->addLayout(buttons);

        connect(cancelBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
        auto tryUnlock = [this, &dialog, codeInput, errorLabel] {
            if (rr::isValidInvincibilityPassword(ss(codeInput->text().trimmed()))) {
                invincibilitySessionUnlocked_ = true;
                dialog.accept();
                return;
            }
            errorLabel->setText("Invalid access code.");
            errorLabel->setVisible(true);
            codeInput->selectAll();
            codeInput->setFocus();
        };
        connect(unlockBtn, &QPushButton::clicked, &dialog, tryUnlock);
        connect(codeInput, &QLineEdit::returnPressed, &dialog, tryUnlock);
        codeInput->setFocus();
        return dialog.exec() == QDialog::Accepted;
    }
    void openSecretInvincibilityDialog() {
        if (!promptInvincibilityPassword()) return;
        const bool initialEnabled = invincibilityEnabled_;
        QSet<QString> initialGames = invincibilityGames_;
        if (!invincibilityCustomized_) {
            initialGames.clear();
            for (const auto& title : rr::defaultHardInvincibilityTitles()) {
                initialGames.insert(qs(title));
            }
        }

        QWidget* dialogParent = (activeRun_ && activeRun_->isVisible())
            ? static_cast<QWidget*>(activeRun_.data())
            : static_cast<QWidget*>(this);
        QDialog dialog(dialogParent);
        dialog.setWindowTitle("1337 Cheat & Testing Menu");
        dialog.setMinimumSize(720, 600);
        dialog.setStyleSheet(QStringLiteral(
            "QDialog{background:#101827;color:#f4f1e9;} "
            "QLabel{color:#dfe7ef;} "
            "QScrollArea{background:#131f30;border:1px solid #2b3f57;} "
            "QTabWidget::pane{border:1px solid #2b3f57;background:#131f30;top:-1px;} "
            "QTabBar::tab{background:#162234;color:#9eb0c4;padding:9px 20px;border:1px solid #2b3f57;border-bottom:0;font-weight:700;} "
            "QTabBar::tab:selected{background:#1e3048;color:#c5f36b;} "
            "QLineEdit,QPlainTextEdit{background:#0d1522;color:#f4f1e9;border:1px solid #354c66;padding:6px 8px;font:12px monospace;}"));
        auto* root = new QVBoxLayout(&dialog);
        root->setContentsMargins(18, 16, 18, 16);
        root->setSpacing(10);

        auto* titleLabel = new QLabel("1337 CHEAT & TESTING MENU");
        titleLabel->setStyleSheet("color:#c5f36b;font-size:13px;font-weight:800;letter-spacing:1.4px;");
        auto* activeStatusLabel = new QLabel;
        activeStatusLabel->setWordWrap(true);
        const bool hasActiveRun = (activeRun_ != nullptr);
        const bool nesConnected = hasActiveRun && activeRun_->isNesRunnerConnected();
        if (!hasActiveRun) {
            activeStatusLabel->setText("No active run — session unlocks reset to OFF when Retro Roulette closes.");
            activeStatusLabel->setStyleSheet("color:#9eb0c4;font-size:11px;");
        } else if (nesConnected) {
            activeStatusLabel->setText(QString("ACTIVE RUN: %1 · %2 (NES debug bridge connected)")
                .arg(activeRun_->activeConsoleName(), activeRun_->activeGameTitle()));
            activeStatusLabel->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:700;");
        } else {
            activeStatusLabel->setText(QString("ACTIVE RUN: %1 · %2")
                .arg(activeRun_->activeConsoleName(), activeRun_->activeGameTitle()));
            activeStatusLabel->setStyleSheet("color:#ffd27d;font-size:11px;font-weight:700;");
        }
        root->addWidget(titleLabel);
        root->addWidget(activeStatusLabel);

        auto* tabs = new QTabWidget;
        root->addWidget(tabs, 1);

        // ── Tab 1: Clean Overview ─────────────────────────────────────────────
        auto* overviewTab = new QWidget;
        auto* overviewLayout = new QVBoxLayout(overviewTab);
        overviewLayout->setContentsMargins(14, 14, 14, 14);
        overviewLayout->setSpacing(12);

        // Top 3 live status cards
        auto* summaryRow = new QHBoxLayout;
        summaryRow->setSpacing(10);
        auto makeStatusPill = [](const QString& heading) {
            auto* card = new QFrame;
            card->setStyleSheet("QFrame{background:#18273b;border:1px solid #2b3f57;padding:8px 10px;}");
            auto* lay = new QVBoxLayout(card);
            lay->setContentsMargins(6, 4, 6, 4);
            lay->setSpacing(2);
            auto* title = new QLabel(heading);
            title->setStyleSheet("color:#9eb0c4;font-size:10px;font-weight:800;letter-spacing:0.8px;border:0;");
            auto* value = new QLabel;
            value->setStyleSheet("color:#f4f1e9;font-size:13px;font-weight:800;border:0;");
            lay->addWidget(title);
            lay->addWidget(value);
            return std::pair<QFrame*, QLabel*>{card, value};
        };
        auto [rewindCard, rewindPillValue] = makeStatusPill("REWIND");
        auto [savestateCard, savestatePillValue] = makeStatusPill("SAVE STATES");
        auto [invincCard, invincPillValue] = makeStatusPill("INVINCIBILITY");
        summaryRow->addWidget(rewindCard, 1);
        summaryRow->addWidget(savestateCard, 1);
        summaryRow->addWidget(invincCard, 1);
        overviewLayout->addLayout(summaryRow);

        // Session unlocks card
        auto* unlocksBox = new QFrame;
        unlocksBox->setStyleSheet("QFrame{background:#18273b;border:1px solid #2b3f57;padding:10px;}");
        auto* unlocksLayout = new QVBoxLayout(unlocksBox);
        unlocksLayout->setSpacing(10);
        auto* unlocksHeader = new QLabel("SESSION UNLOCKS");
        unlocksHeader->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:800;letter-spacing:1px;border:0;");
        unlocksLayout->addWidget(unlocksHeader);

        auto* rewindEnableCheck = new QCheckBox("Enable Rewind (NES, SNES & Genesis · applies immediately)");
        rewindEnableCheck->setChecked(rewindUnlocked_);
        rewindEnableCheck->setStyleSheet("font-weight:700;color:#f4f1e9;border:0;");
        unlocksLayout->addWidget(rewindEnableCheck);

        auto* savestateUnlockCheck = new QCheckBox("Unlock Manual Save States (F1–F9, F7, state menu & controller quicksave/load)");
        savestateUnlockCheck->setChecked(savestatesUnlocked_);
        savestateUnlockCheck->setStyleSheet("font-weight:700;color:#f4f1e9;border:0;");
        unlocksLayout->addWidget(savestateUnlockCheck);

        auto* masterToggle = new QCheckBox("Enable Invincibility Override during runs");
        masterToggle->setChecked(initialEnabled);
        masterToggle->setStyleSheet("font-weight:700;color:#f4f1e9;border:0;");
        unlocksLayout->addWidget(masterToggle);

        auto* presetRow = new QHBoxLayout;
        presetRow->setSpacing(8);
        auto* presetTitle = new QLabel("Invincibility preset:");
        presetTitle->setStyleSheet("color:#9eb0c4;font-size:11px;border:0;");
        auto* overviewHardBtn = new QPushButton("Hard Games");
        overviewHardBtn->setObjectName("secondary");
        auto* overviewAllBtn = new QPushButton("All Supported");
        overviewAllBtn->setObjectName("secondary");
        auto* overviewNoneBtn = new QPushButton("Clear");
        overviewNoneBtn->setObjectName("secondary");
        auto* overviewInvincSummary = new QLabel;
        overviewInvincSummary->setStyleSheet("color:#c5f36b;font-size:11px;font-family:monospace;border:0;");
        presetRow->addWidget(presetTitle);
        presetRow->addWidget(overviewHardBtn);
        presetRow->addWidget(overviewAllBtn);
        presetRow->addWidget(overviewNoneBtn);
        presetRow->addStretch(1);
        presetRow->addWidget(overviewInvincSummary);
        unlocksLayout->addLayout(presetRow);
        overviewLayout->addWidget(unlocksBox);

        // Active run quick actions card
        auto* actionsBox = new QFrame;
        actionsBox->setStyleSheet("QFrame{background:#18273b;border:1px solid #2b3f57;padding:10px;}");
        auto* actionsLayout = new QVBoxLayout(actionsBox);
        actionsLayout->setSpacing(8);
        auto* actionsHeader = new QLabel("ACTIVE RUN QUICK ACTIONS");
        actionsHeader->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:800;letter-spacing:1px;border:0;");
        actionsLayout->addWidget(actionsHeader);

        auto* quickActionRow = new QHBoxLayout;
        quickActionRow->setSpacing(8);
        auto* forceClearBtn = new QPushButton("SKIP / FORCE CLEAR STAGE");
        forceClearBtn->setObjectName("secondary");
        forceClearBtn->setEnabled(hasActiveRun);
        auto* quickRewindBtn = new QPushButton("REWIND -5s");
        quickRewindBtn->setObjectName("secondary");
        quickRewindBtn->setEnabled(hasActiveRun);
        auto* quickReapplyBtn = new QPushButton("RE-APPLY INVINCIBILITY");
        quickReapplyBtn->setObjectName("secondary");
        quickReapplyBtn->setEnabled(hasActiveRun);
        quickActionRow->addWidget(forceClearBtn);
        quickActionRow->addWidget(quickRewindBtn);
        quickActionRow->addWidget(quickReapplyBtn);
        quickActionRow->addStretch(1);
        actionsLayout->addLayout(quickActionRow);

        auto* overviewActionFeedback = new QLabel(hasActiveRun
            ? QStringLiteral("Ready for live stage actions. Switch to Expert for rewind depth, per-game picks, and RAM tools.")
            : QStringLiteral("Start a run to use live stage actions. Switch to Expert for rewind depth, per-game picks, and RAM tools."));
        overviewActionFeedback->setWordWrap(true);
        overviewActionFeedback->setStyleSheet("color:#9eb0c4;font-size:11px;border:0;");
        actionsLayout->addWidget(overviewActionFeedback);
        overviewLayout->addWidget(actionsBox);

        auto* resetNotice = new QLabel(
            "Note: Rewind, manual save states, and invincibility default to OFF and automatically lock again when Retro Roulette closes. "
            "Automatic checkpoint resumes stay active.");
        resetNotice->setWordWrap(true);
        resetNotice->setStyleSheet("color:#9eb0c4;font-size:11px;");
        overviewLayout->addWidget(resetNotice);
        overviewLayout->addStretch(1);

        tabs->addTab(overviewTab, "Overview");

        // ── Tab 2: Expert (Tuning, Per-Game Rules & NES RAM Console) ──────────
        auto* expertScroll = new QScrollArea;
        expertScroll->setWidgetResizable(true);
        expertScroll->setFrameShape(QFrame::NoFrame);
        auto* expertHost = new QWidget;
        expertHost->setStyleSheet("background:#131f30;");
        auto* expertLayout = new QVBoxLayout(expertHost);
        expertLayout->setContentsMargins(12, 12, 12, 12);
        expertLayout->setSpacing(12);

        // Expert Card 1: Rewind Tuning & Live NES Rewind
        auto* rewindBox = new QFrame;
        rewindBox->setStyleSheet("QFrame{background:#18273b;border:1px solid #2b3f57;padding:8px;}");
        auto* rewindBoxLayout = new QVBoxLayout(rewindBox);
        rewindBoxLayout->setSpacing(8);
        auto* rewindHeader = new QLabel("REWIND TIMING & LIVE JUMPS");
        rewindHeader->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:800;letter-spacing:1px;border:0;");
        rewindBoxLayout->addWidget(rewindHeader);

        auto* rewindDepthRow = new QHBoxLayout;
        rewindDepthRow->setSpacing(10);
        auto* rewindSlider = new QSlider(Qt::Horizontal);
        rewindSlider->setRange(rr::kMinRewindSeconds, rr::kMaxRewindSeconds);
        rewindSlider->setValue(configuredRewindSeconds());
        auto* rewindSpin = new WheelSafeSpinBox;
        rewindSpin->setRange(rr::kMinRewindSeconds, rr::kMaxRewindSeconds);
        rewindSpin->setSuffix(" s");
        rewindSpin->setValue(configuredRewindSeconds());
        styleCompactNumber(rewindSpin, 78, 11);
        connect(rewindSlider, &QSlider::valueChanged, rewindSpin, &QSpinBox::setValue);
        connect(rewindSpin, qOverload<int>(&QSpinBox::valueChanged), rewindSlider, &QSlider::setValue);
        auto* rewindDepthLabel = new QLabel("Rewind history length");
        rewindDepthLabel->setStyleSheet("border:0;color:#dfe7ef;");
        rewindDepthRow->addWidget(rewindDepthLabel);
        rewindDepthRow->addWidget(rewindSlider, 1);
        rewindDepthRow->addWidget(rewindSpin);
        rewindBoxLayout->addLayout(rewindDepthRow);

        auto* liveRewindRow = new QHBoxLayout;
        liveRewindRow->setSpacing(8);
        auto* liveRewindLabel = new QLabel("Live rewind:");
        liveRewindLabel->setStyleSheet("color:#9eb0c4;font-size:11px;border:0;");
        liveRewindRow->addWidget(liveRewindLabel);

        auto* consoleLog = new QPlainTextEdit;
        consoleLog->setReadOnly(true);
        consoleLog->setMinimumHeight(110);
        consoleLog->setMaximumHeight(160);
        consoleLog->setPlaceholderText("Live cheat, rewind, and RAM readback output appears here…");
        auto appendCheatLog = [consoleLog, overviewActionFeedback](const QString& tag, const QString& msg) {
            const QString stamp = QDateTime::currentDateTime().toString("HH:mm:ss");
            consoleLog->appendPlainText(QString("[%1] %2: %3").arg(stamp, tag, msg));
            overviewActionFeedback->setText(QString("[%1] %2: %3").arg(stamp, tag, msg));
        };

        auto addRewindBtn = [&, this](const QString& label, int secs) {
            auto* btn = new QPushButton(label);
            btn->setObjectName("secondary");
            btn->setEnabled(hasActiveRun);
            connect(btn, &QPushButton::clicked, &dialog, [this, secs, appendCheatLog] {
                if (!activeRun_) {
                    appendCheatLog("REWIND", "No active run.");
                    return;
                }
                activeRun_->triggerCheatRewindSeconds(secs, [secs, appendCheatLog](bool ok, const QString& msg) {
                    appendCheatLog(ok ? QString("REWIND -%1s").arg(secs) : QStringLiteral("REWIND ERR"), msg);
                });
            });
            liveRewindRow->addWidget(btn);
        };
        addRewindBtn("-3s", 3);
        addRewindBtn("-5s", 5);
        addRewindBtn("-10s", 10);
        addRewindBtn("-20s", 20);
        liveRewindRow->addStretch(1);
        rewindBoxLayout->addLayout(liveRewindRow);
        expertLayout->addWidget(rewindBox);

        // Expert Card 2: Per-Game Invincibility Matrix
        auto* invincBox = new QFrame;
        invincBox->setStyleSheet("QFrame{background:#18273b;border:1px solid #2b3f57;padding:8px;}");
        auto* invincLayout = new QVBoxLayout(invincBox);
        invincLayout->setSpacing(8);
        auto* invincHeader = new QLabel("PER-GAME INVINCIBILITY RULES");
        invincHeader->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:800;letter-spacing:1px;border:0;");
        invincLayout->addWidget(invincHeader);

        auto* toolbar = new QHBoxLayout;
        toolbar->setSpacing(8);
        auto* gameFilterInput = new QLineEdit;
        gameFilterInput->setPlaceholderText("Filter games (title or console)…");
        auto* hardPresetBtn = new QPushButton("Hard Preset");
        hardPresetBtn->setObjectName("secondary");
        auto* allBtn = new QPushButton("All");
        allBtn->setObjectName("secondary");
        auto* noneBtn = new QPushButton("Clear");
        noneBtn->setObjectName("secondary");
        auto* countLabel = new QLabel;
        countLabel->setStyleSheet("color:#c5f36b;font-size:11px;font-family:monospace;border:0;");
        toolbar->addWidget(gameFilterInput, 1);
        toolbar->addWidget(hardPresetBtn);
        toolbar->addWidget(allBtn);
        toolbar->addWidget(noneBtn);
        toolbar->addWidget(countLabel);
        invincLayout->addLayout(toolbar);

        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setMinimumHeight(210);
        scroll->setMaximumHeight(260);
        auto* listHost = new QWidget;
        listHost->setStyleSheet("background:#131f30;");
        auto* listLayout = new QVBoxLayout(listHost);
        listLayout->setContentsMargins(8, 8, 8, 8);
        listLayout->setSpacing(5);

        std::vector<rr::SupportedRom> ordered = rr::supportedRoms();
        std::stable_sort(ordered.begin(), ordered.end(), [](const rr::SupportedRom& a, const rr::SupportedRom& b) {
            const bool aSup = rr::findInvincibilitySpec(a.gameTitle) != nullptr;
            const bool bSup = rr::findInvincibilitySpec(b.gameTitle) != nullptr;
            if (aSup != bSup) return aSup;
            if (a.difficulty != b.difficulty) return a.difficulty > b.difficulty;
            return a.gameTitle < b.gameTitle;
        });

        struct RowCheckbox {
            QString title;
            QString searchBlob;
            bool defaultHard;
            QCheckBox* checkbox;
            QFrame* frame;
        };
        std::vector<RowCheckbox> rows;
        int supportedCount = 0;

        for (const auto& rom : ordered) {
            const auto* spec = rr::findInvincibilitySpec(rom.gameTitle);
            auto* rowFrame = new QFrame;
            rowFrame->setStyleSheet(spec
                ? QStringLiteral("QFrame{background:#18273b;border:1px solid #2b3f57;padding:3px 6px;}")
                : QStringLiteral("QFrame{background:#121c2b;border:1px solid #202f43;padding:3px 6px;}"));
            auto* rowLayout = new QHBoxLayout(rowFrame);
            rowLayout->setContentsMargins(6, 4, 6, 4);
            rowLayout->setSpacing(8);

            auto* cb = new QCheckBox(qs(rom.gameTitle));
            const QString qTitle = qs(rom.gameTitle);
            if (spec) {
                ++supportedCount;
                cb->setChecked(initialGames.contains(qTitle));
                cb->setStyleSheet("font-weight:700;color:#f4f1e9;border:0;");
            } else {
                cb->setChecked(false);
                cb->setEnabled(false);
                cb->setStyleSheet("color:#6f7e91;border:0;");
            }

            const QString detailStr = spec
                ? qs(spec->summary)
                : qs(rr::invincibilityUnsupportedReason(rom));
            const QString qConsole = qs(rom.console);
            if (spec) {
                rows.push_back({qTitle, (qTitle + " " + qConsole + " " + detailStr).toLower(), spec->defaultHardEnabled, cb, rowFrame});
            } else {
                rows.push_back({qTitle, (qTitle + " " + qConsole + " " + detailStr).toLower(), false, cb, rowFrame});
            }

            auto* meta = new QLabel(QString("%1 · ★%2").arg(qConsole).arg(rom.difficulty));
            meta->setStyleSheet(spec
                ? QStringLiteral("color:#c5f36b;font:11px monospace;border:0;")
                : QStringLiteral("color:#617083;font:11px monospace;border:0;"));

            auto* detail = new QLabel(detailStr);
            detail->setStyleSheet(spec
                ? QStringLiteral("color:#9eb0c4;font-size:11px;border:0;")
                : QStringLiteral("color:#617083;font-size:11px;font-style:italic;border:0;"));

            rowLayout->addWidget(cb, 2);
            rowLayout->addWidget(meta);
            rowLayout->addWidget(detail, 2);
            listLayout->addWidget(rowFrame);
        }
        listLayout->addStretch(1);
        scroll->setWidget(listHost);
        invincLayout->addWidget(scroll);
        expertLayout->addWidget(invincBox);

        // Expert Card 3: Low-Level NES RAM & cyc_cheat Console
        auto* testingBox = new QFrame;
        testingBox->setStyleSheet("QFrame{background:#18273b;border:1px solid #2b3f57;padding:8px;}");
        auto* testingLayout = new QVBoxLayout(testingBox);
        testingLayout->setSpacing(8);
        auto* testingHeader = new QLabel("NES LIVE MEMORY & cyc_cheat CONSOLE");
        testingHeader->setStyleSheet("color:#c5f36b;font-size:11px;font-weight:800;letter-spacing:1px;border:0;");
        testingLayout->addWidget(testingHeader);

        auto* quickCheatRow = new QHBoxLayout;
        quickCheatRow->setSpacing(8);
        auto* listHoldsBtn = new QPushButton("LIST HOLDS");
        listHoldsBtn->setObjectName("secondary");
        listHoldsBtn->setEnabled(nesConnected);
        auto* unholdAllBtn = new QPushButton("UNHOLD ALL");
        unholdAllBtn->setObjectName("secondary");
        unholdAllBtn->setEnabled(nesConnected);
        auto* expertForceClearBtn = new QPushButton("FORCE CLEAR STAGE");
        expertForceClearBtn->setObjectName("secondary");
        expertForceClearBtn->setEnabled(hasActiveRun);
        auto* reapplyInvincBtn = new QPushButton("RE-APPLY INVINCIBILITY");
        reapplyInvincBtn->setObjectName("secondary");
        reapplyInvincBtn->setEnabled(hasActiveRun);
        quickCheatRow->addWidget(listHoldsBtn);
        quickCheatRow->addWidget(unholdAllBtn);
        quickCheatRow->addWidget(expertForceClearBtn);
        quickCheatRow->addWidget(reapplyInvincBtn);
        quickCheatRow->addStretch(1);
        testingLayout->addLayout(quickCheatRow);

        auto* rawCmdRow = new QHBoxLayout;
        rawCmdRow->setSpacing(8);
        auto* rawCmdInput = new QLineEdit;
        rawCmdInput->setPlaceholderText("cyc_cheat: HOLD 00A6 01 | POKE 075A 09 | UNHOLD 00A6 | LIST");
        rawCmdInput->setEnabled(nesConnected);
        auto* sendRawBtn = new QPushButton("Send Cheat");
        sendRawBtn->setObjectName("primary");
        sendRawBtn->setEnabled(nesConnected);
        rawCmdRow->addWidget(rawCmdInput, 1);
        rawCmdRow->addWidget(sendRawBtn);
        testingLayout->addLayout(rawCmdRow);

        auto* ramRow = new QHBoxLayout;
        ramRow->setSpacing(8);
        auto* ramLabel = new QLabel("RAM Address (hex)");
        ramLabel->setStyleSheet("border:0;color:#dfe7ef;");
        auto* ramAddrInput = new QLineEdit;
        ramAddrInput->setPlaceholderText("00A6");
        ramAddrInput->setMaximumWidth(100);
        ramAddrInput->setEnabled(nesConnected);
        auto* ramLenSpin = new WheelSafeSpinBox;
        ramLenSpin->setRange(1, 32);
        ramLenSpin->setValue(8);
        ramLenSpin->setSuffix(" B");
        ramLenSpin->setEnabled(nesConnected);
        styleCompactNumber(ramLenSpin, 68, 11);
        auto* readRamBtn = new QPushButton("Read RAM");
        readRamBtn->setObjectName("secondary");
        readRamBtn->setEnabled(nesConnected);
        ramRow->addWidget(ramLabel);
        ramRow->addWidget(ramAddrInput);
        ramRow->addWidget(ramLenSpin);
        ramRow->addWidget(readRamBtn);
        ramRow->addStretch(1);
        testingLayout->addLayout(ramRow);
        testingLayout->addWidget(consoleLog);
        expertLayout->addWidget(testingBox);
        expertLayout->addStretch(1);

        expertScroll->setWidget(expertHost);
        tabs->addTab(expertScroll, "Expert");

        // Synchronize overview pills, counts, presets, and filters
        auto updateSummary = [=, &rows] {
            int checked = 0;
            for (const auto& r : rows) {
                if (r.checkbox->isEnabled() && r.checkbox->isChecked()) ++checked;
            }
            const bool rwOn = rewindEnableCheck->isChecked();
            const bool ssOn = savestateUnlockCheck->isChecked();
            const bool invOn = masterToggle->isChecked();

            rewindPillValue->setText(rwOn
                ? QString("ON (%1 s)").arg(rewindSpin->value())
                : QString("OFF (%1 s)").arg(rewindSpin->value()));
            rewindPillValue->setStyleSheet(rwOn
                ? QStringLiteral("color:#c5f36b;font-size:13px;font-weight:800;border:0;")
                : QStringLiteral("color:#9eb0c4;font-size:13px;font-weight:800;border:0;"));

            savestatePillValue->setText(ssOn ? QStringLiteral("UNLOCKED") : QStringLiteral("LOCKED"));
            savestatePillValue->setStyleSheet(ssOn
                ? QStringLiteral("color:#c5f36b;font-size:13px;font-weight:800;border:0;")
                : QStringLiteral("color:#9eb0c4;font-size:13px;font-weight:800;border:0;"));

            invincPillValue->setText(invOn
                ? QString("ON (%1/%2)").arg(checked).arg(supportedCount)
                : QString("OFF (%1/%2)").arg(checked).arg(supportedCount));
            invincPillValue->setStyleSheet(invOn
                ? QStringLiteral("color:#c5f36b;font-size:13px;font-weight:800;border:0;")
                : QStringLiteral("color:#9eb0c4;font-size:13px;font-weight:800;border:0;"));

            const QString summaryStr = QString("%1 / %2 supported · %3")
                .arg(checked).arg(supportedCount)
                .arg(invOn ? QStringLiteral("ACTIVE") : QStringLiteral("PAUSED"));
            countLabel->setText(summaryStr);
            overviewInvincSummary->setText(QString("%1 / %2 selected").arg(checked).arg(supportedCount));
        };

        auto applyHardPreset = [&rows, masterToggle, updateSummary] {
            masterToggle->setChecked(true);
            for (const auto& r : rows) {
                if (r.checkbox->isEnabled()) r.checkbox->setChecked(r.defaultHard);
            }
            updateSummary();
        };
        auto applyAllSupported = [&rows, masterToggle, updateSummary] {
            masterToggle->setChecked(true);
            for (const auto& r : rows) {
                if (r.checkbox->isEnabled()) r.checkbox->setChecked(true);
            }
            updateSummary();
        };
        auto clearAllSupported = [&rows, updateSummary] {
            for (const auto& r : rows) {
                if (r.checkbox->isEnabled()) r.checkbox->setChecked(false);
            }
            updateSummary();
        };

        connect(rewindEnableCheck, &QCheckBox::toggled, &dialog, updateSummary);
        connect(savestateUnlockCheck, &QCheckBox::toggled, &dialog, updateSummary);
        connect(masterToggle, &QCheckBox::toggled, &dialog, updateSummary);
        connect(rewindSpin, qOverload<int>(&QSpinBox::valueChanged), &dialog, updateSummary);
        for (const auto& r : rows) {
            if (r.checkbox->isEnabled()) {
                connect(r.checkbox, &QCheckBox::toggled, &dialog, updateSummary);
            }
        }
        connect(overviewHardBtn, &QPushButton::clicked, &dialog, applyHardPreset);
        connect(overviewAllBtn, &QPushButton::clicked, &dialog, applyAllSupported);
        connect(overviewNoneBtn, &QPushButton::clicked, &dialog, clearAllSupported);
        connect(hardPresetBtn, &QPushButton::clicked, &dialog, applyHardPreset);
        connect(allBtn, &QPushButton::clicked, &dialog, applyAllSupported);
        connect(noneBtn, &QPushButton::clicked, &dialog, clearAllSupported);

        connect(gameFilterInput, &QLineEdit::textChanged, &dialog, [&rows](const QString& text) {
            const QString needle = text.trimmed().toLower();
            for (const auto& r : rows) {
                r.frame->setVisible(needle.isEmpty() || r.searchBlob.contains(needle));
            }
        });

        auto triggerForceClear = [this, appendCheatLog] {
            if (!activeRun_) return;
            activeRun_->triggerCheatForceClear();
            appendCheatLog("STAGE", "Triggered stage clear.");
        };
        auto triggerReapplyInvinc = [this, appendCheatLog] {
            if (!activeRun_) return;
            activeRun_->setInvincibilityOverride(invincibilityEnabled_, invincibilityGames_);
            appendCheatLog("INVINCIBILITY", invincibilityEnabled_
                ? QStringLiteral("Re-applied session invincibility override rules to active stage.")
                : QStringLiteral("Invincibility override is OFF for this session (cleared any active holds)."));
        };
        connect(forceClearBtn, &QPushButton::clicked, &dialog, triggerForceClear);
        connect(expertForceClearBtn, &QPushButton::clicked, &dialog, triggerForceClear);
        connect(quickReapplyBtn, &QPushButton::clicked, &dialog, triggerReapplyInvinc);
        connect(reapplyInvincBtn, &QPushButton::clicked, &dialog, triggerReapplyInvinc);
        connect(quickRewindBtn, &QPushButton::clicked, &dialog, [this, appendCheatLog] {
            if (!activeRun_) return;
            activeRun_->triggerCheatRewindSeconds(5, [appendCheatLog](bool ok, const QString& msg) {
                appendCheatLog(ok ? QStringLiteral("REWIND -5s") : QStringLiteral("REWIND ERR"), msg);
            });
        });

        auto sendRawCmd = [this, rawCmdInput, appendCheatLog](const QString& explicitText = {}) {
            if (!activeRun_) return;
            const QString text = explicitText.isEmpty() ? rawCmdInput->text().trimmed() : explicitText;
            activeRun_->triggerCheatRawCommand(text, [text, appendCheatLog](bool ok, const QString& resp) {
                appendCheatLog(ok ? (text.isEmpty() ? QStringLiteral("LIST") : text) : QStringLiteral("CHEAT ERR"), resp);
            });
        };
        connect(listHoldsBtn, &QPushButton::clicked, &dialog, [sendRawCmd] { sendRawCmd("LIST"); });
        connect(unholdAllBtn, &QPushButton::clicked, &dialog, [sendRawCmd] { sendRawCmd("UNHOLD ALL"); });
        connect(sendRawBtn, &QPushButton::clicked, &dialog, [sendRawCmd] { sendRawCmd(); });
        connect(rawCmdInput, &QLineEdit::returnPressed, &dialog, [sendRawCmd] { sendRawCmd(); });
        connect(readRamBtn, &QPushButton::clicked, &dialog, [this, ramAddrInput, ramLenSpin, appendCheatLog] {
            if (!activeRun_) return;
            QString hex = ramAddrInput->text().trimmed();
            if (hex.startsWith('$')) hex.remove(0, 1);
            if (hex.startsWith("0x", Qt::CaseInsensitive)) hex.remove(0, 2);
            bool ok = false;
            const int addr = hex.toInt(&ok, 16);
            if (!ok || addr < 0 || addr > 0xFFFF) {
                appendCheatLog("RAM ERR", "Enter a valid hex address (0000..FFFF).");
                return;
            }
            activeRun_->triggerCheatReadRam(addr, ramLenSpin->value(), [appendCheatLog](bool readOk, const QString& msg) {
                appendCheatLog(readOk ? QStringLiteral("RAM") : QStringLiteral("RAM ERR"), msg);
            });
        });

        updateSummary();

        auto* footer = new QHBoxLayout;
        footer->addStretch(1);
        auto* cancelBtn = new QPushButton("Close");
        cancelBtn->setObjectName("secondary");
        auto* saveBtn = new QPushButton("Save & Apply Settings");
        saveBtn->setObjectName("primary");
        footer->addWidget(cancelBtn);
        footer->addWidget(saveBtn);
        root->addLayout(footer);

        connect(cancelBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
        connect(saveBtn, &QPushButton::clicked, &dialog, [this, &dialog, rewindEnableCheck, savestateUnlockCheck, rewindSpin, masterToggle, &rows] {
            rewindUnlocked_ = rewindEnableCheck->isChecked();
            savestatesUnlocked_ = savestateUnlockCheck->isChecked();
            invincibilityEnabled_ = masterToggle->isChecked();
            invincibilityCustomized_ = true;
            invincibilityGames_.clear();
            QStringList savedList;
            for (const auto& r : rows) {
                if (r.checkbox->isEnabled() && r.checkbox->isChecked()) {
                    invincibilityGames_.insert(r.title);
                    savedList.push_back(r.title);
                }
            }
            QSettings settings;
            settings.remove("rewind/enabled");
            settings.remove("rewind/secretMenuDefaultOffMigrated");
            settings.setValue("rewind/seconds", rr::clampRewindSeconds(rewindSpin->value()));
            settings.setValue("rewind/default20Migrated", true);
            settings.remove("cheats/invincibilityEnabled");
            settings.remove("cheats/invincibilityCustomized");
            settings.remove("cheats/invincibilityGames");
            settings.sync();
            if (activeRun_) {
                activeRun_->setRewindUnlocked(rewindUnlocked_);
                activeRun_->setSavestatesUnlocked(savestatesUnlocked_);
                activeRun_->setInvincibilityOverride(invincibilityEnabled_, invincibilityGames_);
            }
            statusBar()->showMessage(QString("1337 menu saved · Rewind %1 (%2s) · Savestates %3 · Invincibility %4 (%5 game(s)).")
                .arg(rewindUnlocked_ ? QStringLiteral("ON") : QStringLiteral("OFF"))
                .arg(rr::clampRewindSeconds(rewindSpin->value()))
                .arg(savestatesUnlocked_ ? QStringLiteral("UNLOCKED") : QStringLiteral("LOCKED"))
                .arg(invincibilityEnabled_ ? QStringLiteral("ON") : QStringLiteral("OFF"))
                .arg(savedList.size()), 5000);
            dialog.accept();
        });

        dialog.exec();
    }

    TwitchIntegration twitchIntegration_;
    QPointer<RunWindow> activeRun_;
    QPointer<QProcess> nativeBuildSetupProcess_;
    QString twitchStatus_ = "Not connected";
    std::vector<rr::Game> games_;
    int goal_ = 30;
    int lives_ = 3;
    QTableWidget* table_ = nullptr;
    QLineEdit* searchInput_ = nullptr;
    QComboBox* genreFilter_ = nullptr;
    QComboBox* consoleFilter_ = nullptr;
    QComboBox* publisherFilter_ = nullptr;
    QComboBox* seriesFilter_ = nullptr;
    QComboBox* yearFromFilter_ = nullptr;
    QComboBox* yearToFilter_ = nullptr;
    QComboBox* starFilter_ = nullptr;
    QComboBox* buildFilter_ = nullptr;
    QComboBox* runPoolFilter_ = nullptr;
    QComboBox* sortByCombo_ = nullptr;
    QComboBox* sortOrderCombo_ = nullptr;
    QLabel* filterResultsLabel_ = nullptr;
    QLabel* librarySummaryLabel_ = nullptr;
    QLabel* runnerVersionLabel_ = nullptr;
    QLabel* versionBadge_ = nullptr;
    /* Viewer effects that could not run when bought and are waiting for a game
     * that can use them. Only invincibility queues; everything else is refunded,
     * because making a viewer wait for a pixelate is worse than letting them
     * try again. Seconds, oldest first. */
    QList<int> pendingInvincibility_;
    /* Wall-clock deadline of the running timed effect, used to write the "off"
     * control file at the same moment the runner's own deadline passes. */
    QDateTime effectUntil_;
    bool invincibilitySessionUnlocked_ = false;
    bool rewindUnlocked_ = false;
    bool savestatesUnlocked_ = false;
    bool invincibilityEnabled_ = false;
    bool invincibilityCustomized_ = false;
    QSet<QString> invincibilityGames_;
    QLabel* modePillLabel_ = nullptr;
    QLabel* rampSummaryLabel_ = nullptr;
    QCheckBox* autoAdvanceCheck_ = nullptr;
    QLabel* poolStatusLabel_ = nullptr;
    UseSelectionHeader* selectionHeader_ = nullptr;
    QLabel* softcoreStatusLabel_ = nullptr;
    QLabel* courseGoalLabel_ = nullptr;
    QToolButton* filterButton_ = nullptr;
    QPushButton* clearFiltersInlineButton_ = nullptr;
    QToolButton* presetsButton_ = nullptr;
    QPushButton* compileWindowButton_ = nullptr;
    QPushButton* updateOutdatedButton_ = nullptr;
    QToolButton* buildAllNativeButton_ = nullptr;
    QAction* buildAllAction_ = nullptr;
    QAction* buildMissingAction_ = nullptr;
    QPointer<CompileManagerWindow> compileManager_;
    QTimer* librarySaveTimer_ = nullptr;
    std::deque<QueuedBuild> buildQueue_;
    QStringList buildAllFailures_;
    std::size_t buildAllActive_ = 0;
    bool batchSummaryPending_ = false;
    bool updatingBuildButtons_ = false;
    bool shuttingDown_ = false;
    bool nativeBuildWorkerMode_ = false;
    QProcessEnvironment cachedVsBuildEnv_;
    QString cachedVsDevCmdPath_;
    bool cachedVsBuildEnvReady_ = false;
    std::unordered_map<std::string, bool> useSelection_;
    QSpinBox* goalSpin_ = nullptr;
    QSpinBox* livesSpin_ = nullptr;
    QLineEdit* seedInput_ = nullptr;
    QWidget* blindSeedActions_ = nullptr;
    QPushButton* resumeButton_ = nullptr;
    int rampStyle_ = static_cast<int>(rr::RampStyle::Steady);
    RunMode runMode_ = RunMode::ClassicHearts;
    int survivalMinutes_ = 5;
    int cueVolumePercent_ = 70;
    int windowSizePreset_ = 0;
    bool softcoreEnabled_ = false;
    /* Whether every game window carries one constant name for a capture tool.
     * Off by default: it changes what the window is called, and a player who
     * has never opened OBS should not have that changed underneath them. */
    bool unanimousGameWindowTitle_ = false;
    /*: Set once when the window closes, so the Twitch shutdown happens once. */
    bool twitchShutDown_ = false;
    bool runPanelOnTop_ = true;
    /* "Never keep any window above the game". Read through
     * configuredAnyWindowOnTop(), which makes it win over runPanelOnTop_. */
    bool neverOnTop_ = false;
    bool allowBackgroundControllerInput_ = true;
    int maxSimultaneousBuilds_ = 1;
    bool hideMissingGames_ = false;
    bool positionTrackingReady_ = false;
};
} // namespace

int main(int argc, char* argv[]) {
    QElapsedTimer launchTimer;
    launchTimer.start();
    QApplication application(argc, argv);
    QApplication::setApplicationName("Retro Roulette");
    QApplication::setApplicationDisplayName("Retro Roulette");
    QCoreApplication::setOrganizationName("RetroRoulette");
    QCoreApplication::setApplicationName("RetroRoulette");
    QCommandLineParser commandLine;
    commandLine.setApplicationDescription("Retro Roulette native game launcher");
    commandLine.addHelpOption();
    const QCommandLineOption verboseOption(
        QStringList{QStringLiteral("verbose"), QStringLiteral("log-console")},
        QStringLiteral("Enable verbose terminal mirroring and per-frame runtime tracing (now enabled by default; set RR_VERBOSE=0 to suppress terminal mirroring)."));
    const QCommandLineOption nativeBuildWorkerOption(QStringLiteral("native-build-worker"),
        QStringLiteral("Internal: run a native-build workflow after the Windows setup script."));
    const QCommandLineOption nativeBuildAllOption(QStringLiteral("build-native-all"),
        QStringLiteral("Internal: build all installed games."));
    const QCommandLineOption nativeBuildGameOption(QStringLiteral("build-native-game"),
        QStringLiteral("Internal: build one installed game by library ID."), QStringLiteral("game-id"));
    const QCommandLineOption nativeDecompileOnlyOption(QStringLiteral("native-decompile-only"),
        QStringLiteral("Internal: generate C without compiling a native executable."));
    commandLine.addOption(verboseOption);
    commandLine.addOption(nativeBuildWorkerOption);
    commandLine.addOption(nativeBuildAllOption);
    commandLine.addOption(nativeBuildGameOption);
    commandLine.addOption(nativeDecompileOnlyOption);
    commandLine.process(application);
    const bool mirrorLogsToConsole = commandLine.isSet(verboseOption) ||
        qEnvironmentVariable("RR_VERBOSE") != QLatin1String("0");
    initializeDiagnosticLogging(true, mirrorLogsToConsole);
    installCrashHandler();
    QApplication::setStyle("Fusion");
    const bool nativeBuildWorker = commandLine.isSet(nativeBuildWorkerOption);
    if (nativeBuildWorker) QApplication::setQuitOnLastWindowClosed(false);
    QFont uiFont = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    uiFont.setStyleHint(QFont::SansSerif);
    uiFont.setPointSize(11);
    application.setFont(uiFont);
    application.setStyleSheet(QStringLiteral(
        "QPushButton{background:#344960;color:#f4f1e9;border:0;padding:10px 12px;font-size:12px;font-weight:700;min-height:34px;} QPushButton:hover{background:#405c73;color:#c5f36b;}"
        "QPushButton#primary{background:#c5f36b;border:0;border-radius:0;color:#171a14;padding:12px 14px;font-size:13px;font-weight:800;letter-spacing:.6px;min-height:40px;}"
        "QPushButton#primary:hover{background:#d9ff83;} QPushButton#secondary,QToolButton#secondary{background:#344960;border:0;border-radius:0;color:#c5f36b;padding:10px 12px;font-size:12px;font-weight:700;}"
        "QPushButton#secondary:hover,QToolButton#secondary:hover{background:#405c73;}"
        "QMenu{background:#1d2b3d;color:#f4f1e9;border:1px solid #3b526c;padding:3px;} QMenu::item:selected{background:#33594e;color:#fff;}"
        "QTabWidget::pane{background:#1d2b3d;border:1px solid #31465d;} QTabBar::tab{background:#283a50;color:#c3ccd8;padding:9px 16px;margin-right:2px;}"
        "QTabBar::tab:selected{background:#c5f36b;color:#17221e;font-weight:700;}"
        "QCheckBox{spacing:9px;} QCheckBox::indicator{width:18px;height:18px;background:#162234;border:1px solid #3b526c;}"
        "QCheckBox::indicator:checked{background:#c5f36b;border-color:#c5f36b;}"
        "QSlider::groove:horizontal{height:6px;background:#344960;} QSlider::handle:horizontal{width:18px;margin:-6px 0;background:#c5f36b;border:0;}"
        "QToolTip{background:#26384d;color:#fff;border:1px solid #425a73;padding:6px;}"));
    MainWindow window;
    if (performanceDiagnosticsEnabled()) {
        writeDiagnosticMessage(QString("Launcher ready in %1 ms").arg(launchTimer.elapsed()), "performance");
    }
    if (!nativeBuildWorker) window.show();
    if (nativeBuildWorker) {
        const bool buildAll = commandLine.isSet(nativeBuildAllOption);
        const QString gameId = commandLine.value(nativeBuildGameOption);
        const bool decompileOnly = commandLine.isSet(nativeDecompileOnlyOption);
        const bool invalidRequest = buildAll == !gameId.isEmpty();
        QTimer::singleShot(0, &window, [&window, buildAll, gameId, decompileOnly, invalidRequest] {
            if (invalidRequest) {
                qCritical() << "Invalid internal native-build request; specify exactly one of --build-native-all or --build-native-game.";
                QCoreApplication::exit(2);
                return;
            }
            window.startNativeBuildWorker(gameId, buildAll, decompileOnly);
        });
    }
    return application.exec();
}
