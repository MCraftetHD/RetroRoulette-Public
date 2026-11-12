#include "roulette_core.hpp"
#include "rom_catalog.hpp"
#include "rom_patch.hpp"
#include "runner_audio_patch.hpp"
#include "shared_seed.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QSaveFile>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QCloseEvent>
#include <QTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace {
QString appDataRoot() {
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(path);
    return path;
}
QString nesrecompRoot() {
    QStringList candidates;
#ifdef RR_NESRECOMP_SOURCE_DIR
    candidates << QString::fromUtf8(RR_NESRECOMP_SOURCE_DIR);
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << appDir + "/nesrecomp";
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette/nesrecomp");
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/runner/cyc/project/CMakeLists.txt")) return QDir::cleanPath(candidate);
    }
    return {};
}
QString supportRoot() {
    QStringList candidates;
#ifdef RR_SUPPORT_DIR
    candidates << QString::fromUtf8(RR_SUPPORT_DIR);
#endif
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << QDir::cleanPath(appDir + "/../share/retro-roulette");
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate + "/cmake/retro_roulette_runner_audio.cmake")) return QDir::cleanPath(candidate);
    }
    return {};
}
QString qs(const std::string& value) { return QString::fromStdString(value); }
std::string ss(const QString& value) { return value.toStdString(); }
struct RomHashes { std::uint64_t bytes; QString sha1; QString sha256; };
std::optional<RomHashes> hashRomFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return std::nullopt;
    const auto bytes = static_cast<std::uint64_t>(file.size());
    QCryptographicHash sha1(QCryptographicHash::Sha1);
    QCryptographicHash sha256(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const QByteArray chunk = file.read(1024 * 1024);
        sha1.addData(chunk);
        sha256.addData(chunk);
    }
    return RomHashes{bytes, QString::fromLatin1(sha1.result().toHex()), QString::fromLatin1(sha256.result().toHex())};
}
QString buildFlavorFor(const rr::Game& game) {
    if (game.title == "Pac-Man") return QStringLiteral("pacman-autostart-v1-audio-v1-window-v1-visual-hold-v1");
    if (game.title == "Dr. Mario") return QStringLiteral("dr-mario-autostart-v1-audio-v1-window-v1-visual-hold-v1");
    return QStringLiteral("runner-audio-v1-visual-hold-v1");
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
    const auto* catalog = rr::findSupportedRom(static_cast<std::uint64_t>(image.size()), ss(sha1));
    if (!catalog || QString::fromStdString(game.id) != sha256.left(16)) {
        error = "The local ROM no longer matches the exact supported catalog entry.";
        return false;
    }
    if (game.title != "Pac-Man" && game.title != "Dr. Mario") {
        runtimePath = QFileInfo(sourcePath).absoluteFilePath();
        return true;
    }
    std::vector<std::uint8_t> patched(image.begin(), image.end());
    const bool patchApplied = game.title == "Pac-Man"
        ? rr::applyPacmanStartupPatch(patched)
        : rr::applyDrMarioStartupPatch(patched);
    if (!patchApplied) {
        error = game.title == "Pac-Man"
            ? "The catalogued Pac-Man startup instruction did not match; no ROM was changed."
            : "The catalogued Dr. Mario startup instructions did not match; no ROM was changed.";
        return false;
    }
    const QString patchName = game.title == "Pac-Man" ? QStringLiteral("pacman-start") : QStringLiteral("dr-mario-start");
    const QString destination = appDataRoot() + "/runtime-roms/" + QString::fromStdString(game.id) + "-" + patchName + ".nes";
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        error = "Could not create the private runtime-ROM directory.";
        return false;
    }
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly) ||
        output.write(reinterpret_cast<const char*>(patched.data()), static_cast<qint64>(patched.size())) != static_cast<qint64>(patched.size()) ||
        !output.commit()) {
        error = "Could not write the private Pac-Man startup-patched ROM copy.";
        return false;
    }
    runtimePath = QFileInfo(destination).absoluteFilePath();
    return true;
}
bool prepareRuntimeInput(const rr::Game& game, const rr::Stage& stage, QString& inputPath, QString& error) {
    if (game.title != "Dr. Mario") return true;
    if (stage.gameLevel < 0 || stage.gameLevel > 20) {
        error = "The selected Dr. Mario level is outside the supported 0–20 range.";
        return false;
    }
    const QString destination = appDataRoot() + "/runtime-inputs/" + QString::fromStdString(game.id) +
        QStringLiteral("-level-%1.input").arg(stage.gameLevel);
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        error = "Could not create the private Dr. Mario startup schedule.";
        return false;
    }
    QSaveFile output(destination);
    const QByteArray schedule = QStringLiteral("0 HOLD 0316 %1\n100 UNHOLD 0316\n")
        .arg(stage.gameLevel, 2, 16, QChar('0')).toUpper().toLatin1();
    if (!output.open(QIODevice::WriteOnly) || output.write(schedule) != schedule.size() || !output.commit()) {
        error = "Could not write the private Dr. Mario RAM startup schedule.";
        return false;
    }
    inputPath = QFileInfo(destination).absoluteFilePath();
    return true;
}
bool prepareRunnerSource(const QString& buildDir, QString& patchedPath, QString& error) {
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
    const auto patched = rr::patchRunnerVisualHold(*audioPatched);
    if (!patched) {
        error = "The pinned NESRecomp SDL presentation hooks did not match the expected source; no upstream file was modified.";
        return false;
    }
    const QString destination = buildDir + "/retro-roulette/cyc_sdl.c";
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        error = "Could not create the per-build SDL runner patch directory.";
        return false;
    }
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly) ||
        output.write(patched->data(), static_cast<qint64>(patched->size())) != static_cast<qint64>(patched->size()) ||
        !output.commit()) {
        error = "Could not write the per-build SDL runner source copy.";
        return false;
    }
    patchedPath = QFileInfo(destination).absoluteFilePath();
    return true;
}
QString generatedSeed() { return QString::number(QRandomGenerator::global()->generate64(), 16).toUpper(); }
int availableLocalPort() {
    QTcpServer reservation;
    if (!reservation.listen(QHostAddress::LocalHost, 0)) return 0;
    const int port = reservation.serverPort();
    reservation.close();
    return port;
}

QString gameCardStyle() {
    return QStringLiteral("QFrame#card{background:#171a20;border:1px solid #2b3038;border-radius:10px;}");
}

class RunWindow final : public QDialog {
public:
    RunWindow(const std::vector<rr::Game>& games, const std::vector<std::size_t>& selected,
              int goal, int startingLives, const QString& seed, const rr::RunSettings& runSettings,
              QWidget* parent = nullptr, bool blindMode = false)
        : QDialog(parent), goal_(goal), startingLives_(startingLives), lives_(startingLives), seed_(seed), blindMode_(blindMode) {
        for (auto index : selected) games_.push_back(games.at(index));
        stages_ = rr::makeRun(games_, allIndexes(), goal_, ss(seed_), runSettings);
        setWindowTitle("Retro Roulette · Live run");
        setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);
        setMinimumWidth(590);
        setStyleSheet(QStringLiteral("QDialog{background:#111318;color:#f4f1e9;} QLabel{color:#f4f1e9;}"));
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(23, 20, 23, 20);
        root->setSpacing(13);

        auto* top = new QHBoxLayout;
        auto* logo = new QLabel("RR  /  RETRO ROULETTE");
        logo->setStyleSheet("color:#c5f36b;font-weight:800;letter-spacing:2px;font-size:11px;");
        top->addWidget(logo);
        top->addStretch();
        seedLabel_ = new QLabel;
        seedLabel_->setStyleSheet("color:#878b94;font-family:monospace;font-size:10px;");
        top->addWidget(seedLabel_);
        root->addLayout(top);

        titleLabel_ = new QLabel;
        titleLabel_->setStyleSheet("font-size:26px;font-weight:700;letter-spacing:-1px;");
        subtitleLabel_ = new QLabel;
        subtitleLabel_->setStyleSheet("color:#9da1a8;font-size:12px;");
        root->addWidget(titleLabel_);
        root->addWidget(subtitleLabel_);
        progress_ = new QProgressBar;
        progress_->setTextVisible(false);
        progress_->setFixedHeight(5);
        progress_->setStyleSheet("QProgressBar{background:#282b31;border:0;border-radius:2px;} QProgressBar::chunk{background:#c5f36b;border-radius:2px;}");
        root->addWidget(progress_);

        auto* meta = new QHBoxLayout;
        heartsLabel_ = new QLabel;
        heartsLabel_->setStyleSheet("color:#ff7886;font-size:17px;letter-spacing:3px;");
        reopenButton_ = new QPushButton("↻ REOPEN GAME");
        reopenButton_->setObjectName("reopen");
        reopenButton_->setToolTip("Reopen the current game if its window was closed.");
        reopenButton_->setFixedSize(112, 28);
        reopenButton_->hide();
        statusLabel_ = new QLabel("Game ready");
        statusLabel_->setStyleSheet("color:#92969e;font-size:10px;");
        meta->addWidget(heartsLabel_);
        meta->addWidget(reopenButton_);
        meta->addStretch();
        meta->addWidget(statusLabel_);
        root->addLayout(meta);

        auto* actions = new QHBoxLayout;
        clearButton_ = new QPushButton("✳   NEXT GAME · LEVEL CLEARED   ↗");
        clearButton_->setObjectName("primary");
        loseButton_ = new QPushButton("♥  LOSE A HEART");
        quitButton_ = new QPushButton("QUIT RUN");
        actions->addWidget(clearButton_, 2);
        actions->addWidget(loseButton_);
        actions->addWidget(quitButton_);
        root->addLayout(actions);
        auto* help = new QLabel("Your selected level starts automatically when supported. Game controls are yours once play begins. Hold Tab or controller RT to fast-forward. Clear a level to move on, or lose a heart to retry it.");
        help->setStyleSheet("color:#757a83;font-size:10px;");
        root->addWidget(help);

        setStyleSheet(styleSheet() + QStringLiteral(
            "QPushButton{background:#23262d;border:1px solid #363b45;color:#deddd7;border-radius:5px;padding:11px 13px;font-size:10px;font-weight:700;letter-spacing:1px;}"
            "QPushButton:hover{border-color:#c5f36b;color:#c5f36b;}"
            "QPushButton#primary{background:#c5f36b;color:#171a14;border:0;} QPushButton#primary:hover{background:#d7ff7c;color:#171a14;}"
            "QPushButton#reopen{background:#282c34;border:1px solid #c5f36b;color:#c5f36b;border-radius:5px;padding:4px 8px;font-size:9px;font-weight:700;}"
            "QPushButton#reopen:hover{background:#c5f36b;color:#171a14;}"));

        connect(clearButton_, &QPushButton::clicked, this, [this] { clearStage(); });
        connect(loseButton_, &QPushButton::clicked, this, [this] { loseHeart(); });
        connect(quitButton_, &QPushButton::clicked, this, [this] { close(); });
        connect(reopenButton_, &QPushButton::clicked, this, [this] { launchCurrent(); });
        startupConnectTimer_.setInterval(100);
        connect(&startupConnectTimer_, &QTimer::timeout, this, [this] {
            if (process_.state() == QProcess::NotRunning) {
                startupConnectTimer_.stop();
                return;
            }
            if (++startupConnectAttempts_ > 40) {
                startupConnectTimer_.stop();
                startupSocket_.abort();
                debugConnectionEnabled_ = false;
                const auto& stage = stages_.at(stage_);
                if (games_.at(stage.gameIndex).title == "Yoshi’s Cookie" && stage.gameLevel >= 0)
                    statusLabel_->setText("Yoshi’s Cookie · state helper unavailable; randomized round/stage could not be applied");
                else if (games_.at(stage.gameIndex).title == "Wario’s Woods" && stage.gameLevel >= 0)
                    statusLabel_->setText("Wario’s Woods · state helper unavailable; selected round could not be applied");
                else if (games_.at(stage.gameIndex).title == "Dr. Mario" && stage.gameLevel >= 0)
                    statusLabel_->setText(QString("Dr. Mario · level %1 started through RAM state; controller remains manual").arg(stage.gameLevel));
                else
                    statusLabel_->setText("Game running · debug connection unavailable; controls are unaffected");
                return;
            }
            if (startupSocket_.state() == QAbstractSocket::UnconnectedState)
                startupSocket_.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(startupPort_));
        });
        levelPollTimer_.setInterval(200);
        levelPollTimer_.setTimerType(Qt::PreciseTimer);
        connect(&levelPollTimer_, &QTimer::timeout, this, [this] {
            pollYoshiMode();
            pollWarioMode();
        });
        warioStartDelayTimer_.setSingleShot(true);
        connect(&warioStartDelayTimer_, &QTimer::timeout, this, [this] {
            if (!warioHoldActive_ || warioStartPhase_ != 2 ||
                startupSocket_.state() != QAbstractSocket::ConnectedState) return;
            sendCheat("POKE 6292 17");
            warioStartPhase_ = 3;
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
            statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 ready")
                .arg(stage.gameLevel / 10 + 1).arg(stage.gameLevel % 10 + 1));
        });
        connect(&startupSocket_, &QTcpSocket::connected, this, [this] {
            startupConnectTimer_.stop();
            const auto& stage = stages_.at(stage_);
            const auto& game = games_.at(stage.gameIndex);
            if (game.title == "Pac-Man" && stage.gameLevel >= 0) {
                const QString level = QString::number(stage.gameLevel, 16).rightJustified(2, QChar('0')).toUpper();
                sendCheat(QString("HOLD 0068 %1").arg(level));
                statusLabel_->setText(QString("Pac-Man level %1 · original startup path enabled · no buttons injected").arg(stage.gameLevel + 1));
            } else if (game.title == "Yoshi’s Cookie" && stage.gameLevel >= 0) {
                const int round = stage.gameLevel / 10 + 1;
                const int gameStage = stage.gameLevel % 10 + 1;
                sendCheat(QString("HOLD 040B %1").arg(round, 2, 16, QChar('0')).toUpper());
                sendCheat(QString("HOLD 040C %1").arg(gameStage, 2, 16, QChar('0')).toUpper());
                yoshiHoldsActive_ = true;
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
                sendCheat(QString("HOLD 6291 %1").arg(value));
                warioHoldActive_ = true;
                warioStartPhase_ = 0;
                statusLabel_->setText(QString("Wario’s Woods · Round %1 selected; entering by RAM state")
                    .arg(level));
                // Poll RAM-driven scene transitions at roughly the game's
                // frame rate to avoid lingering on intermediate menus.
                levelPollTimer_.setInterval(17);
                levelPollTimer_.start();
                pollWarioMode();
            } else if (game.title == "Dr. Mario" && stage.gameLevel >= 0) {
                statusLabel_->setText(QString("Dr. Mario · level %1 started from an input-free RAM selection")
                    .arg(stage.gameLevel));
            } else if (game.title == "Wario’s Woods") {
                statusLabel_->setText("Wario’s Woods · original level selection is manual; use the game’s own controls");
            } else {
                statusLabel_->setText("Game running · all controls remain manual");
            }
        });
        connect(&startupSocket_, &QTcpSocket::readyRead, this, [this] { handleDebugResponses(); });
        connect(&process_, &QProcess::started, this, [this] {
            reopenButton_->hide();
            reopenButton_->setEnabled(true);
            if (debugConnectionEnabled_) {
                startupConnectAttempts_ = 0;
                statusLabel_->setText("Game running · connecting state helper");
                startupSocket_.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(startupPort_));
                startupConnectTimer_.start();
            } else {
                const auto& stage = stages_.at(stage_);
                if (games_.at(stage.gameIndex).title == "Dr. Mario" && stage.gameLevel >= 0)
                    statusLabel_->setText(QString("Dr. Mario · level %1 selected; controls remain manual").arg(stage.gameLevel));
                else
                    statusLabel_->setText("Native game running");
            }
        });
        connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            if (process_.error() == QProcess::FailedToStart) {
                statusLabel_->setText("Could not start this native build. Check its path and permissions.");
                reopenButton_->setEnabled(true);
                reopenButton_->show();
            }
        });
        connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int, QProcess::ExitStatus) {
                    startupConnectTimer_.stop();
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
                    warioReadPending_ = false;
                    warioHoldActive_ = false;
                    warioStartPhase_ = 0;
                    startupSocket_.abort();
                    if (!expectedExit_) {
                        statusLabel_->setText("Game closed · reopen this level or clear it to continue.");
                        reopenButton_->setEnabled(true);
                        reopenButton_->show();
                    }
                });
        updateDisplay();
    }

    void begin() { launchCurrent(); }

protected:
    void closeEvent(QCloseEvent* event) override {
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
    void pollYoshiMode() {
        if (yoshiReadPending_ || !yoshiHoldsActive_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        yoshiReadPending_ = true;
        // One contiguous read covers mode $03D9 and the round/stage bytes at
        // $040B/$040C, so the overlay only claims success after readback.
        yoshiReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x03D9}, {"len", 0x34}});
    }
    void pollWarioMode() {
        if (warioReadPending_ || !warioHoldActive_ ||
            startupSocket_.state() != QAbstractSocket::ConnectedState) return;
        warioReadPending_ = true;
        // $6291 is the selected round and $6292 is the game's RAM-driven
        // startup/menu state. Reading both lets us advance the native state
        // machine without taking ownership of the player's controller.
        warioReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x6291}, {"len", 2}});
    }
    void handleDebugResponses() {
        debugResponseBuffer_ += startupSocket_.readAll();
        int newline = -1;
        while ((newline = debugResponseBuffer_.indexOf('\n')) >= 0) {
            const QByteArray line = debugResponseBuffer_.left(newline).trimmed();
            debugResponseBuffer_.remove(0, newline + 1);
            const auto response = QJsonDocument::fromJson(line).object();
            const int responseId = response.value("id").toInt(-1);
            if (warioReadPending_ && responseId == warioReadRequestId_) {
                warioReadPending_ = false;
                if (!response.value("ok").toBool()) continue;
                const auto& stage = stages_.at(stage_);
                const int level = stage.gameLevel + 1;
                const QString memory = response.value("hex").toString().toUpper();
                if (memory.size() < 4) continue;
                bool roundOk = false;
                const int actualRound = memory.mid(0, 2).toInt(&roundOk, 16);
                if (!roundOk || actualRound != stage.gameLevel) continue;
                const QString scene = memory.mid(2, 2);
                if (warioStartPhase_ == 0 && scene == "01") {
                    sendCheat("POKE 6292 04");
                    warioStartPhase_ = 1;
                    statusLabel_->setText(QString("Wario’s Woods · Round %1 queued through game RAM")
                        .arg(level));
                } else if (warioStartPhase_ == 1 && scene == "05") {
                    sendCheat("POKE 6292 07");
                    warioStartPhase_ = 2;
                    warioStartDelayTimer_.start(1800);
                    statusLabel_->setText(QString("Wario’s Woods · Round %1 set; preparing game start")
                        .arg(level));
                } else if (warioStartPhase_ == 3 && scene == "00") {
                    sendCheat("UNHOLD 6291");
                    warioHoldActive_ = false;
                    warioStartPhase_ = 4;
                    levelPollTimer_.stop();
                    levelPollTimer_.setInterval(200);
                    statusLabel_->setText(QString("Wario’s Woods · Round %1 loaded; RAM hold released")
                        .arg(level));
                }
                continue;
            }
            if (!yoshiReadPending_ || responseId != yoshiReadRequestId_) continue;
            yoshiReadPending_ = false;
            if (!response.value("ok").toBool()) continue;
            const auto& stage = stages_.at(stage_);
            if (games_.at(stage.gameIndex).title != "Yoshi’s Cookie" || stage.gameLevel < 0) continue;
            const int round = stage.gameLevel / 10 + 1;
            const int gameStage = stage.gameLevel % 10 + 1;
            const QString memory = response.value("hex").toString().toUpper();
            if (memory.size() < 0x34 * 2) continue;
            const QString mode = memory.mid(0, 2);
            bool roundOk = false, stageOk = false;
            const int actualRound = memory.mid(0x32 * 2, 2).toInt(&roundOk, 16);
            const int actualStage = memory.mid(0x33 * 2, 2).toInt(&stageOk, 16);
            if (!roundOk || !stageOk || actualRound != round || actualStage != gameStage) {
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
            } else if (yoshiStartPhase_ == 4 && mode == "02") {
                // Release the selected round/stage after the game's selected
                // start screen is reached, then let it settle before presenting it.
                sendCheat("UNHOLD 040B-040C");
                yoshiHoldsActive_ = false;
                yoshiStartupReady_ = false;
                yoshiTitleStableReads_ = 0;
                yoshiStartupDelayTimer_.stop();
                levelPollTimer_.stop();
                levelPollTimer_.setInterval(200);
                if (yoshiVisualHoldActive_) {
                    statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 settling start screen")
                        .arg(round).arg(gameStage));
                    yoshiVisualReleaseTimer_.start(120);
                } else {
                    statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 loaded; RAM holds released")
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
    void updateDisplay() {
        if (stage_ >= stages_.size()) return;
        const auto& stage = stages_.at(stage_);
        const auto& game = games_.at(stage.gameIndex);
        titleLabel_->setText(QString("LEVEL %1 <span style='color:#c5f36b'>/ %2</span> — %3")
            .arg(static_cast<int>(stage_ + 1), 2, 10, QChar('0')).arg(goal_, 2, 10, QChar('0')).arg(qs(game.title).toHtmlEscaped()));
        if (stage.gameLevel >= 0 && game.title == "Pac-Man") {
            subtitleLabel_->setText(QString("%1 · level %2 · catalog stars %3/5 (reference) · pressure %4/5")
                .arg(qs(game.console), QString::number(stage.gameLevel + 1),
                     QString::number(game.difficulty), QString::number(stage.pressure)));
        } else if (stage.gameLevel >= 0 && game.title == "Yoshi’s Cookie") {
            subtitleLabel_->setText(QString("%1 · round %2, stage %3 · catalog stars %4/5 (reference) · pressure %5/5")
                .arg(qs(game.console), QString::number(stage.gameLevel / 10 + 1),
                     QString::number(stage.gameLevel % 10 + 1), QString::number(game.difficulty),
                     QString::number(stage.pressure)));
        } else if (stage.gameLevel >= 0 && game.title == "Wario’s Woods") {
            subtitleLabel_->setText(QString("%1 · round %2 · catalog stars %3/5 (reference) · pressure %4/5")
                .arg(qs(game.console), QString::number(stage.gameLevel + 1),
                     QString::number(game.difficulty), QString::number(stage.pressure)));
        } else if (stage.gameLevel >= 0 && game.title == "Dr. Mario") {
            subtitleLabel_->setText(QString("%1 · level %2 · catalog stars %3/5 (reference) · pressure %4/5")
                .arg(qs(game.console), QString::number(stage.gameLevel),
                     QString::number(game.difficulty), QString::number(stage.pressure)));
        } else {
            subtitleLabel_->setText(QString("%1 · catalog stars %2/5 (reference) · pressure %3/5")
                .arg(qs(game.console), QString::number(game.difficulty), QString::number(stage.pressure)));
        }
        seedLabel_->setText(blindMode_ ? QStringLiteral("BLIND SEED") : "SEED  " + seed_);
        progress_->setRange(0, goal_);
        progress_->setValue(static_cast<int>(stage_));
        QString hearts;
        for (int i = 0; i < startingLives_; ++i) hearts += i < lives_ ? "♥ " : "♡ ";
        heartsLabel_->setText(hearts.trimmed());
    }
    void launchCurrent() {
        if (stage_ >= stages_.size()) return;
        const auto& stage = stages_.at(stage_);
        const auto& game = games_.at(stage.gameIndex);
        const QFileInfo binary(qs(game.executablePath));
        if (!binary.exists()) {
            statusLabel_->setText("Native build is missing. Use BUILD NATIVE beside this ROM in the launcher.");
            return;
        }
        expectedExit_ = false;
        startupSocket_.abort();
        startupConnectTimer_.stop();
        levelPollTimer_.stop();
        levelPollTimer_.setInterval(200);
        warioStartDelayTimer_.stop();
        yoshiStartupDelayTimer_.stop();
        yoshiVisualReleaseTimer_.stop();
        yoshiVisualHoldActive_ = false;
        debugResponseBuffer_.clear();
        yoshiReadPending_ = false;
        yoshiHoldsActive_ = false;
        yoshiStartupReady_ = false;
        yoshiTitleStableReads_ = 0;
        yoshiStartPhase_ = 0;
        warioReadPending_ = false;
        warioHoldActive_ = false;
        warioStartPhase_ = 0;
        nextDebugRequestId_ = 1;
        startupPort_ = availableLocalPort();
        debugConnectionEnabled_ = startupPort_ > 0;
        QString runtimeRom;
        QString runtimeRomError;
        if (!prepareRuntimeRom(game, runtimeRom, runtimeRomError)) {
            statusLabel_->setText(runtimeRomError);
            return;
        }
        QStringList arguments{runtimeRom};
        if (game.title == "Dr. Mario") {
            QString inputPath;
            QString inputError;
            if (!prepareRuntimeInput(game, stage, inputPath, inputError)) {
                statusLabel_->setText(inputError);
                return;
            }
            arguments << "--input" << inputPath;
        }
        if (debugConnectionEnabled_) arguments << "--tcp" << QString::number(startupPort_);
        reopenButton_->hide();
        reopenButton_->setEnabled(false);
        process_.setProgram(binary.absoluteFilePath());
        process_.setArguments(arguments);
        process_.setWorkingDirectory(binary.absolutePath());
        process_.start();
        statusLabel_->setText(debugConnectionEnabled_ ? "Starting game · connecting state helper…" : "Starting native game…");
    }
    void stopGame() {
        startupConnectTimer_.stop();
        levelPollTimer_.stop();
        levelPollTimer_.setInterval(200);
        warioStartDelayTimer_.stop();
        yoshiStartupDelayTimer_.stop();
        yoshiVisualReleaseTimer_.stop();
        yoshiVisualHoldActive_ = false;
        yoshiReadPending_ = false;
        yoshiHoldsActive_ = false;
        yoshiStartupReady_ = false;
        yoshiTitleStableReads_ = 0;
        yoshiStartPhase_ = 0;
        warioReadPending_ = false;
        warioHoldActive_ = false;
        warioStartPhase_ = 0;
        startupSocket_.abort();
        if (process_.state() == QProcess::NotRunning) return;
        expectedExit_ = true;
        process_.terminate();
        if (!process_.waitForFinished(650)) {
            process_.kill();
            process_.waitForFinished(650);
        }
    }
    void clearStage() {
        stopGame();
        ++stage_;
        if (stage_ >= stages_.size()) {
            reopenButton_->hide();
            titleLabel_->setText("RUN COMPLETE ✳");
            subtitleLabel_->setText(blindMode_
                ? QString("All %1 levels cleared. Blind run complete.").arg(goal_)
                : QString("All %1 levels cleared. Seed %2").arg(goal_).arg(seed_));
            statusLabel_->setText("A perfect run.");
            progress_->setValue(goal_);
            clearButton_->setEnabled(false);
            loseButton_->setEnabled(false);
            quitButton_->setText("DONE");
            connect(quitButton_, &QPushButton::clicked, this, &QDialog::accept, Qt::UniqueConnection);
            return;
        }
        updateDisplay();
        launchCurrent();
    }
    void loseHeart() {
        stopGame();
        --lives_;
        if (lives_ <= 0) {
            reopenButton_->hide();
            titleLabel_->setText("OUT OF HEARTS");
            subtitleLabel_->setText(blindMode_
                ? QString("You reached level %1 of %2. Blind run over.").arg(stage_ + 1).arg(goal_)
                : QString("You reached level %1 of %2. Seed %3").arg(stage_ + 1).arg(goal_).arg(seed_));
            statusLabel_->setText("Run over · restart from the launcher.");
            clearButton_->setEnabled(false);
            loseButton_->setEnabled(false);
            quitButton_->setText("DONE");
            connect(quitButton_, &QPushButton::clicked, this, &QDialog::accept, Qt::UniqueConnection);
            updateDisplayAfterGameOver();
            return;
        }
        updateDisplay();
        statusLabel_->setText("Heart lost · retrying this level.");
        launchCurrent();
    }
    void updateDisplayAfterGameOver() {
        QString hearts;
        for (int i = 0; i < startingLives_; ++i) hearts += i < lives_ ? "♥ " : "♡ ";
        heartsLabel_->setText(hearts.trimmed());
    }

    std::vector<rr::Game> games_;
    std::vector<rr::Stage> stages_;
    std::size_t stage_ = 0;
    int goal_ = 30;
    int startingLives_ = 3;
    int lives_ = 3;
    QString seed_;
    bool blindMode_ = false;
    bool expectedExit_ = false;
    bool debugConnectionEnabled_ = false;
    int startupPort_ = 0;
    int startupConnectAttempts_ = 0;
    int nextDebugRequestId_ = 1;
    int yoshiReadRequestId_ = 0;
    bool yoshiReadPending_ = false;
    bool yoshiHoldsActive_ = false;
    bool yoshiStartupReady_ = false;
    int yoshiTitleStableReads_ = 0;
    int yoshiStartPhase_ = 0;
    bool yoshiVisualHoldActive_ = false;
    int warioReadRequestId_ = 0;
    bool warioReadPending_ = false;
    bool warioHoldActive_ = false;
    int warioStartPhase_ = 0;
    QByteArray debugResponseBuffer_;
    QTcpSocket startupSocket_;
    QTimer levelPollTimer_;
    QTimer warioStartDelayTimer_;
    QTimer yoshiStartupDelayTimer_;
    QTimer yoshiVisualReleaseTimer_;
    QTimer startupConnectTimer_;
    QProcess process_;
    QLabel* titleLabel_ = nullptr;
    QLabel* subtitleLabel_ = nullptr;
    QLabel* seedLabel_ = nullptr;
    QLabel* heartsLabel_ = nullptr;
    QPushButton* reopenButton_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* clearButton_ = nullptr;
    QPushButton* loseButton_ = nullptr;
    QPushButton* quitButton_ = nullptr;
};

class MainWindow final : public QMainWindow {
public:
    MainWindow() {
        QCoreApplication::setOrganizationName("RetroRoulette");
        QCoreApplication::setApplicationName("RetroRoulette");
        setWindowTitle("Retro Roulette");
        setMinimumSize(920, 680);
        resize(1160, 790);
        loadLibrary();
        buildUi();
        refreshTable();
    }

private:
    void loadLibrary() {
        QSettings settings;
        goal_ = settings.value("goal", 30).toInt();
        lives_ = settings.value("lives", 3).toInt();
        rampStyle_ = settings.value("rampStyle", static_cast<int>(rr::RampStyle::Steady)).toInt();
        const auto entries = settings.value("library").toList();
        for (const auto& entry : entries) {
            const auto map = entry.toMap();
            const QString romPath = map.value("rom").toString();
            const auto hashes = hashRomFile(romPath);
            if (!hashes) continue;
            const auto* catalog = rr::findSupportedRom(hashes->bytes, ss(hashes->sha1));
            const QString id = hashes->sha256.left(16);
            if (!catalog || map.value("id").toString() != id) continue;
            rr::Game game;
            game.id = ss(id);
            game.title = catalog->gameTitle;
            game.console = "NES";
            game.difficulty = catalog->difficulty;
            game.selectionWeight = std::clamp(map.value("weight", 100).toInt(), 0, 500);
            game.romPath = ss(romPath);
            const QString expectedFlavor = buildFlavorFor(game);
            const QString storedFlavor = map.value("buildFlavor", QStringLiteral("legacy")).toString();
            game.buildFlavor = ss(storedFlavor);
            if (storedFlavor == expectedFlavor)
                game.executablePath = ss(map.value("native").toString());
            games_.push_back(game);
        }
        std::sort(games_.begin(), games_.end(), [](const rr::Game& a, const rr::Game& b) { return a.title < b.title; });
    }
    void saveLibrary() {
        QVariantList entries;
        for (const auto& game : games_) {
            QVariantMap map;
            map.insert("id", qs(game.id)); map.insert("title", qs(game.title));
            map.insert("console", qs(game.console)); map.insert("difficulty", game.difficulty);
            map.insert("weight", game.selectionWeight);
            map.insert("rom", qs(game.romPath)); map.insert("native", qs(game.executablePath));
            map.insert("buildFlavor", qs(game.buildFlavor));
            entries.push_back(map);
        }
        QSettings settings;
        settings.setValue("library", entries);
        settings.setValue("goal", goalSpin_->value());
        settings.setValue("lives", livesSpin_->value());
        settings.setValue("rampStyle", rampCombo_->currentData().toInt());
        settings.sync();
    }
    void buildUi() {
        auto* page = new QWidget;
        page->setObjectName("page");
        auto* outer = new QVBoxLayout(page);
        outer->setContentsMargins(32, 23, 32, 18);
        outer->setSpacing(18);

        auto* top = new QHBoxLayout;
        auto* brand = new QLabel("<span style='color:#171a14;background:#c5f36b;padding:7px 8px;border-radius:3px'>RR</span> &nbsp; RETRO<span style='color:#c5f36b'>ROULETTE</span>");
        brand->setTextFormat(Qt::RichText);
        brand->setStyleSheet("font-size:12px;font-weight:800;letter-spacing:2px;");
        top->addWidget(brand);
        top->addStretch();
        auto* versionTag = new QLabel("NATIVE DESKTOP  ·  " + QStringLiteral(RR_VERSION));
        versionTag->setStyleSheet("color:#9b9fa6;font:10px monospace;letter-spacing:.4px;");
        top->addWidget(versionTag);
        outer->addLayout(top);

        auto* hero = new QHBoxLayout;
        auto* copy = new QVBoxLayout;
        auto* eyebrow = new QLabel("A CLASSIC-GAME GAUNTLET  /  PICK YOUR NEXT LEVEL");
        eyebrow->setStyleSheet("color:#c5f36b;font:10px monospace;letter-spacing:2px;");
        auto* headline = new QLabel("YOUR GAMES. YOUR GAUNTLET.");
        headline->setStyleSheet("font-size:34px;font-weight:800;letter-spacing:-1px;color:#f4f1e9;");
        auto* intro = new QLabel("Add supported NES cartridges, build native versions, then take on a custom run with one shared pool of hearts.");
        intro->setWordWrap(true);
        intro->setMaximumWidth(740);
        intro->setStyleSheet("color:#a0a3aa;font-size:12px;line-height:1.4;");
        copy->addWidget(eyebrow); copy->addWidget(headline); copy->addWidget(intro);
        hero->addLayout(copy, 1);
        outer->addLayout(hero);

        auto* columns = new QHBoxLayout;
        columns->setSpacing(16);
        auto* library = new QFrame; library->setObjectName("card"); library->setStyleSheet(gameCardStyle());
        auto* left = new QVBoxLayout(library); left->setContentsMargins(17, 16, 17, 14); left->setSpacing(10);
        auto* libraryHead = new QHBoxLayout;
        auto* libraryText = new QVBoxLayout;
        auto* libraryTitle = new QLabel("YOUR CARTRIDGES"); libraryTitle->setStyleSheet("font-size:13px;font-weight:800;letter-spacing:1px;");
        auto* libraryHint = new QLabel("Add supported NES cartridges to your game rotation."); libraryHint->setStyleSheet("color:#a2a6ae;font-size:10px;");
        libraryText->addWidget(libraryTitle); libraryText->addWidget(libraryHint);
        libraryHead->addLayout(libraryText); libraryHead->addStretch();
        auto* import = new QPushButton("＋  ADD ROMS"); import->setObjectName("secondary");
        libraryHead->addWidget(import); left->addLayout(libraryHead);
        table_ = new QTableWidget(0, 7);
        table_->setHorizontalHeaderLabels({"USE", "GAME / LOCAL ROM", "CONSOLE", "STARS · REF", "WEIGHT", "NATIVE BUILD", ""});
        table_->setSortingEnabled(true);
        table_->verticalHeader()->setVisible(false);
        table_->setSelectionMode(QAbstractItemView::NoSelection);
        table_->setShowGrid(false);
        table_->setAlternatingRowColors(false);
        table_->setWordWrap(false);
        table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(6, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setMinimumHeight(31);
        table_->setMinimumHeight(310);
        table_->setStyleSheet("QTableWidget{background:#13161b;border:1px solid #2a2f37;border-radius:5px;color:#e5e3dc;} QHeaderView::section{background:#1d2128;color:#888e98;border:0;border-bottom:1px solid #30353e;padding:7px 6px;font:9px monospace;letter-spacing:1px;} QTableWidget::item{border:0;border-bottom:1px solid #262a31;padding:4px;} QTableWidget::item:selected{background:#22282d;}");
        left->addWidget(table_, 1);
        columns->addWidget(library, 1);

        auto* setup = new QFrame; setup->setObjectName("card"); setup->setStyleSheet(gameCardStyle()); setup->setMinimumWidth(272); setup->setMaximumWidth(335);
        auto* right = new QVBoxLayout(setup); right->setContentsMargins(18, 17, 18, 16); right->setSpacing(12);
        auto* setupTitle = new QLabel("RUN SETTINGS"); setupTitle->setStyleSheet("font-size:13px;font-weight:800;letter-spacing:1px;");
        auto* setupHint = new QLabel("Set your run length and difficulty curve."); setupHint->setStyleSheet("color:#a2a6ae;font-size:10px;");
        right->addWidget(setupTitle); right->addWidget(setupHint);
        auto* goalLabel = new QLabel("LEVELS TO CLEAR"); goalLabel->setStyleSheet("color:#b9bbc0;font:9px monospace;letter-spacing:1px;");
        goalSpin_ = new QSpinBox; goalSpin_->setRange(1, 100); goalSpin_->setValue(goal_); goalSpin_->setSuffix(" levels");
        styleInput(goalSpin_); right->addWidget(goalLabel); right->addWidget(goalSpin_);
        auto* livesLabel = new QLabel("SHARED STARTING HEARTS"); livesLabel->setStyleSheet("color:#b9bbc0;font:9px monospace;letter-spacing:1px;");
        livesSpin_ = new QSpinBox; livesSpin_->setRange(1, 9); livesSpin_->setValue(lives_); livesSpin_->setSuffix(" hearts");
        styleInput(livesSpin_); right->addWidget(livesLabel); right->addWidget(livesSpin_);

        auto* rampTitle = new QLabel("STAGE RAMP PACE");
        rampTitle->setStyleSheet("color:#c5f36b;font:9px monospace;letter-spacing:1px;");
        right->addWidget(rampTitle);
        rampCombo_ = new QComboBox;
        rampCombo_->addItem("Steady", static_cast<int>(rr::RampStyle::Steady));
        rampCombo_->addItem("Gentle", static_cast<int>(rr::RampStyle::Gentle));
        rampCombo_->addItem("Fast", static_cast<int>(rr::RampStyle::Fast));
        rampCombo_->addItem("No ramp", static_cast<int>(rr::RampStyle::None));
        rampCombo_->setToolTip("Controls how Yoshi’s Cookie, Wario’s Woods, and Dr. Mario level selections bias toward harder levels");
        rampCombo_->setCurrentIndex(std::max(0, rampCombo_->findData(std::clamp(rampStyle_, 0, 3))));
        styleInput(rampCombo_);
        right->addWidget(rampCombo_);
        auto* rampHint = new QLabel("Paces harder level selections in Yoshi’s Cookie, Wario’s Woods, and Dr. Mario.");
        rampHint->setWordWrap(true);
        rampHint->setStyleSheet("color:#898e97;font-size:9px;");
        right->addWidget(rampHint);
        auto* seedLabel = new QLabel("RUN SEED"); seedLabel->setStyleSheet("color:#b9bbc0;font:9px monospace;letter-spacing:1px;");
        auto* seedRow = new QHBoxLayout;
        seedInput_ = new QLineEdit(generatedSeed()); seedInput_->setPlaceholderText("Any text makes a reproducible seed"); styleInput(seedInput_);
        auto* reroll = new QPushButton("↻"); reroll->setToolTip("Generate a new seed"); reroll->setStyleSheet("QPushButton{background:#23272e;border:1px solid #373d47;border-radius:4px;color:#c5f36b;padding:8px 10px;font-size:16px;}");
        seedRow->addWidget(seedInput_, 1); seedRow->addWidget(reroll); right->addWidget(seedLabel); right->addLayout(seedRow);
        auto* seedActions = new QHBoxLayout;
        auto* saveSeed = new QPushButton("SAVE BLIND SEED");
        auto* openSeed = new QPushButton("OPEN BLIND SEED");
        saveSeed->setObjectName("secondary");
        openSeed->setObjectName("secondary");
        seedActions->addWidget(saveSeed);
        seedActions->addWidget(openSeed);
        right->addLayout(seedActions);
        auto* note = new QLabel("Select a cartridge and build its native version here. Your ROM and game build stay on this device.");
        note->setWordWrap(true); note->setStyleSheet("background:#20231c;border:1px solid #3c4530;border-radius:4px;color:#b9bea9;padding:9px;font-size:10px;line-height:1.35;");
        right->addWidget(note);
        auto* start = new QPushButton("SPIN UP A RUN   ↗"); start->setObjectName("primary"); start->setMinimumHeight(48); start->setCursor(Qt::PointingHandCursor);
        auto* startGlow = new QGraphicsDropShadowEffect(start);
        startGlow->setBlurRadius(24);
        startGlow->setColor(QColor(197, 243, 107, 75));
        startGlow->setOffset(0, 0);
        start->setGraphicsEffect(startGlow);
        right->addWidget(start); right->addStretch();
        auto* tip = new QLabel("WEIGHTS SET ODDS  ·  STARS ARE FOR REFERENCE"); tip->setWordWrap(true); tip->setStyleSheet("color:#9297a0;font:8px monospace;letter-spacing:.5px;"); tip->setAlignment(Qt::AlignCenter); right->addWidget(tip);
        columns->addWidget(setup);
        outer->addLayout(columns, 1);

        setCentralWidget(page);
        setStyleSheet("QMainWindow,#page{background:#101216;color:#f4f1e9;} QPushButton{font-size:10px;font-weight:700;letter-spacing:.8px;}");
        connect(import, &QPushButton::clicked, this, [this] { importRoms(); });
        connect(reroll, &QPushButton::clicked, this, [this] { seedInput_->setText(generatedSeed()); });
        connect(saveSeed, &QPushButton::clicked, this, [this] { saveBlindSeed(); });
        connect(openSeed, &QPushButton::clicked, this, [this] { openBlindSeed(); });
        connect(start, &QPushButton::clicked, this, [this] { startRun(); });
        connect(goalSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) { goal_ = value; saveLibrary(); });
        connect(livesSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) { lives_ = value; saveLibrary(); });
        connect(rampCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { saveLibrary(); });
    }
    void styleInput(QWidget* widget) {
        widget->setStyleSheet("QSpinBox,QLineEdit,QComboBox{background:#111419;border:1px solid #353a44;border-radius:4px;color:#c5f36b;padding:7px;font:11px monospace;} QSpinBox::up-button,QSpinBox::down-button{width:18px;border:0;} QComboBox::drop-down{border:0;width:18px;} QComboBox QAbstractItemView{background:#171a20;color:#c5f36b;selection-background-color:#303a26;border:1px solid #353a44;}");
    }
    void refreshTable() {
        table_->setSortingEnabled(false);
        table_->blockSignals(true);
        table_->setRowCount(static_cast<int>(games_.size()));
        for (int row = 0; row < static_cast<int>(games_.size()); ++row) {
            auto& game = games_.at(static_cast<std::size_t>(row));
            auto* use = new QTableWidgetItem;
            use->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
            use->setCheckState(Qt::Checked);
            use->setTextAlignment(Qt::AlignCenter);
            use->setData(Qt::UserRole, qs(game.id));
            table_->setItem(row, 0, use);
            auto* name = new QTableWidgetItem(qs(game.title));
            name->setToolTip("ROM: " + qs(game.romPath));
            name->setData(Qt::UserRole, qs(game.id));
            name->setForeground(QColor("#f1efe9"));
            name->setFlags(name->flags() & ~Qt::ItemIsEditable);
            table_->setItem(row, 1, name);
            const QString rating = QString(game.difficulty, QChar(0x2605)) + QString(5 - game.difficulty, QChar(0x2606));
            auto* difficulty = new QLabel(rating);
            difficulty->setAlignment(Qt::AlignCenter);
            difficulty->setToolTip("Catalog reference only; stars do not affect how often this game is picked.");
            difficulty->setStyleSheet("color:#e5c15b;font-size:13px;letter-spacing:1px;");
            auto* weight = new QSpinBox;
            weight->setRange(0, 500);
            weight->setValue(std::clamp(game.selectionWeight, 0, 500));
            weight->setSuffix("%");
            weight->setAlignment(Qt::AlignCenter);
            weight->setToolTip("Relative selection weight: 100% is baseline, 200% is twice the weight, 0% excludes this game.");
            styleInput(weight);
            connect(weight, qOverload<int>(&QSpinBox::valueChanged), this, [this, id = game.id](int value) {
                if (auto* selectedGame = findGame(id)) selectedGame->selectionWeight = value;
                saveLibrary();
            });
            auto* console = new QTableWidgetItem(qs(game.console));
            console->setData(Qt::UserRole, qs(game.id));
            console->setForeground(QColor("#a3a9b1"));
            table_->setItem(row, 2, console);
            table_->setCellWidget(row, 3, difficulty);
            table_->setCellWidget(row, 4, weight);
            const bool built = !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            auto* build = new QPushButton(built ? "REBUILD" : "BUILD NATIVE");
            build->setToolTip("Use the bundled NESRecomp source and this ROM to compile a native game build.");
            build->setStyleSheet(built
                ? "QPushButton{background:#273020;border:1px solid #48553a;border-radius:3px;color:#c5f36b;padding:7px;}"
                : "QPushButton{background:#c5f36b;border:0;border-radius:3px;color:#171a14;padding:7px;font-weight:800;}");
            connect(build, &QPushButton::clicked, this, [this, id = game.id] { buildNative(id); });
            table_->setCellWidget(row, 5, build);
            auto* remove = new QPushButton("×");
            remove->setToolTip("Remove this game from the library");
            remove->setStyleSheet("QPushButton{background:transparent;border:0;color:#888d95;font-size:17px;padding:2px 7px;} QPushButton:hover{color:#ff7886;}");
            connect(remove, &QPushButton::clicked, this, [this, id = game.id] { removeGame(id); });
            table_->setCellWidget(row, 6, remove);
            table_->setRowHeight(row, 48);
        }
        table_->blockSignals(false);
        table_->setSortingEnabled(true);
        table_->sortItems(1, Qt::AscendingOrder);
        emptyState();
    }
    void emptyState() {
        if (!games_.empty()) return;
        auto* item = new QTableWidgetItem("No games yet — import an exact catalogued ROM dump that you legally own.");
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
    void importRoms() {
        const auto paths = QFileDialog::getOpenFileNames(this, "Import NES ROMs", QDir::homePath(),
            "NES ROMs (*.nes *.unf *.unif);;All files (*)");
        if (paths.isEmpty()) return;
        const QString romDirectory = appDataRoot() + "/roms";
        QDir().mkpath(romDirectory);
        QStringList failures;
        for (const auto& path : paths) {
            const QFileInfo source(path);
            const auto hashes = hashRomFile(path);
            if (!hashes) { failures << source.fileName() + ": cannot read file"; continue; }
            const auto* catalog = rr::findSupportedRom(hashes->bytes, ss(hashes->sha1));
            if (!catalog) {
                failures << QString("%1: ROM is not in the supported hash catalog (SHA-1 %2)")
                    .arg(source.fileName(), hashes->sha1);
                continue;
            }
            const QString id = hashes->sha256.left(16);
            if (findGame(ss(id))) continue;
            const QString destination = romDirectory + "/" + id + "." + source.suffix();
            if (source.canonicalFilePath() != QFileInfo(destination).canonicalFilePath() && !QFile::exists(destination)) {
                if (!QFile::copy(path, destination)) { failures << source.fileName() + ": could not copy into app data"; continue; }
            }
            rr::Game game;
            game.id = ss(id);
            game.title = catalog->gameTitle;
            game.console = "NES";
            game.difficulty = catalog->difficulty;
            game.romPath = ss(QFileInfo(destination).absoluteFilePath());
            games_.push_back(game);
        }
        std::sort(games_.begin(), games_.end(), [](const rr::Game& a, const rr::Game& b) { return a.title < b.title; });
        saveLibrary(); refreshTable();
        if (!failures.isEmpty()) QMessageBox::warning(this, "Some ROMs were not imported", failures.join('\n'));
    }
    void buildNative(const std::string& id) {
        auto* game = findGame(id);
        if (!game) return;
        const auto romHashes = hashRomFile(qs(game->romPath));
        const auto* verifiedRom = romHashes ? rr::findSupportedRom(romHashes->bytes, ss(romHashes->sha1)) : nullptr;
        if (!verifiedRom || romHashes->sha256.left(16).toStdString() != game->id) {
            QMessageBox::critical(this, "ROM hash check failed", "This file no longer matches the catalogued ROM revision. Remove it and import an exact supported ROM dump.");
            return;
        }
        const QString project = nesrecompRoot() + "/runner/cyc/project";
        if (nesrecompRoot().isEmpty() || !QFileInfo::exists(project + "/CMakeLists.txt")) {
            QMessageBox::critical(this, "NESRecomp source missing",
                "The bundled NESRecomp source was not found. Re-clone the project with --recurse-submodules.");
            return;
        }
        const QString cmake = QStandardPaths::findExecutable("cmake");
        if (cmake.isEmpty()) {
            QMessageBox::critical(this, "CMake is required", "Install CMake to compile a native game from this ROM.");
            return;
        }
        QString buildRomPath;
        QString patchError;
        if (!prepareRuntimeRom(*game, buildRomPath, patchError)) {
            QMessageBox::critical(this, "Could not prepare game ROM", patchError);
            return;
        }
        const QString buildFlavor = buildFlavorFor(*game);
        const QString buildDir = appDataRoot() + "/native-builds/" + qs(game->id) + "/" + buildFlavor;
        QDir().mkpath(QFileInfo(buildDir).absolutePath());
        QString patchedRunnerSource;
        QString runnerPatchError;
        if (!prepareRunnerSource(buildDir, patchedRunnerSource, runnerPatchError)) {
            QMessageBox::critical(this, "Could not patch NESRecomp runner", runnerPatchError);
            return;
        }
        const QString appSupport = supportRoot();
        const QString audioHook = appSupport + "/cmake/retro_roulette_runner_audio.cmake";
        if (appSupport.isEmpty() || !QFileInfo::exists(audioHook)) {
            QMessageBox::critical(this, "Build support file missing",
                "Retro Roulette's NESRecomp runner hook could not be found. Reinstall or rebuild the application.");
            return;
        }
        auto* dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("NESRecomp · Native build");
        dialog->resize(700, 450);
        auto* layout = new QVBoxLayout(dialog);
        auto* heading = new QLabel("Compiling " + qs(game->title) + " from your ROM");
        heading->setStyleSheet("font-weight:700;font-size:14px;");
        auto* explanation = new QLabel("NESRecomp is generating C, then compiling a native SDL game runner. First builds can take several minutes.");
        explanation->setWordWrap(true);
        explanation->setStyleSheet("color:#a6aab0;font-size:10px;");
        auto* outputView = new QPlainTextEdit;
        outputView->setReadOnly(true);
        outputView->setStyleSheet("background:#0d1014;color:#b5dc83;font:10px monospace;border:1px solid #343941;");
        auto* close = new QPushButton("CLOSE");
        close->setEnabled(false);
        layout->addWidget(heading); layout->addWidget(explanation); layout->addWidget(outputView, 1); layout->addWidget(close, 0, Qt::AlignRight);
        auto* process = new QProcess(dialog);
        auto buildPhase = std::make_shared<bool>(false);
        connect(process, &QProcess::readyReadStandardOutput, dialog, [process, outputView] { outputView->appendPlainText(QString::fromLocal8Bit(process->readAllStandardOutput())); });
        connect(process, &QProcess::readyReadStandardError, dialog, [process, outputView] { outputView->appendPlainText(QString::fromLocal8Bit(process->readAllStandardError())); });
        connect(process, &QProcess::errorOccurred, dialog, [outputView, close](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                outputView->appendPlainText("Could not start CMake. Check the CMake install and PATH.");
                close->setEnabled(true);
            }
        });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), dialog,
            [this, process, outputView, close, buildPhase, buildDir, buildFlavor, cmake, gameId = id](int code, QProcess::ExitStatus status) {
                outputView->appendPlainText(QString::fromLocal8Bit(process->readAllStandardOutput()));
                outputView->appendPlainText(QString::fromLocal8Bit(process->readAllStandardError()));
                const bool ok = status == QProcess::NormalExit && code == 0;
                if (!*buildPhase) {
                    if (!ok) {
                        outputView->appendPlainText(QString("\nCMake configuration failed (exit %1). This ROM may use an unsupported mapper or board.").arg(code));
                        close->setEnabled(true);
                        return;
                    }
                    if (outputView->toPlainText().contains("SDL2 not found, building headless only")) {
                        outputView->appendPlainText("\nSDL2 development files are required for the playable windowed build. Install SDL2 and re-run BUILD NATIVE.");
                        close->setEnabled(true);
                        return;
                    }
                    *buildPhase = true;
                    outputView->appendPlainText("\nConfigure succeeded; compiling the native game now…\n");
                    process->start(cmake, {"--build", buildDir, "--config", "Release", "--parallel", "2"});
                    return;
                }
                if (!ok) {
                    outputView->appendPlainText(QString("\nNative compilation failed (exit %1). See the build output above.").arg(code));
                    close->setEnabled(true);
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
                    outputView->appendPlainText("\nBuild finished, but the native game executable was not found in the expected output directory.");
                    close->setEnabled(true);
                    return;
                }
                builtGame->executablePath = ss(QFileInfo(executable).absoluteFilePath());
                builtGame->buildFlavor = ss(buildFlavor);
                saveLibrary(); refreshTable();
                outputView->appendPlainText("\nNative game ready. It has been added to the roulette library.");
                close->setEnabled(true);
            });
        connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
        connect(dialog, &QDialog::rejected, process, [process] {
            if (process->state() != QProcess::NotRunning) { process->terminate(); if (!process->waitForFinished(1000)) process->kill(); }
        });
        process->start(cmake, {"-S", project, "-B", buildDir,
                               "-DCMAKE_BUILD_TYPE=Release", "-DNESRECOMP_ROM=" + buildRomPath,
                               "-DCMAKE_PROJECT_NESRecompCycleGame_INCLUDE=" + audioHook,
                               "-DRR_PATCHED_CYC_SDL=" + patchedRunnerSource});
        dialog->exec();
    }
    void removeGame(const std::string& id) {
        const auto result = QMessageBox::question(this, "Remove game", "Remove this game from the launcher library? The imported ROM file will remain in app data.");
        if (result != QMessageBox::Yes) return;
        games_.erase(std::remove_if(games_.begin(), games_.end(), [&](const rr::Game& game) { return game.id == id; }), games_.end());
        saveLibrary(); refreshTable();
    }
    std::vector<std::size_t> selectedGameIndexes() const {
        std::vector<std::size_t> selected;
        for (int row = 0; row < table_->rowCount(); ++row) {
            auto* check = table_->item(row, 0);
            if (!check || check->checkState() != Qt::Checked) continue;
            const auto id = ss(check->data(Qt::UserRole).toString());
            for (std::size_t i = 0; i < games_.size(); ++i)
                if (games_[i].id == id) selected.push_back(i);
        }
        return selected;
    }
    void saveBlindSeed() {
        const auto selected = selectedGameIndexes();
        if (selected.empty()) {
            QMessageBox::information(this, "Choose games", "Select at least one game to include in the shared blind seed.");
            return;
        }
        rr::SharedSeedPackage package;
        package.seed = ss(seedInput_->text().trimmed());
        package.goal = goalSpin_->value();
        package.startingLives = livesSpin_->value();
        package.rampStyle = static_cast<rr::RampStyle>(rampCombo_->currentData().toInt());
        bool hasPositiveWeight = false;
        for (const auto index : selected) {
            const auto& game = games_.at(index);
            if (game.selectionWeight <= 0) continue;
            hasPositiveWeight = true;
            const auto hashes = hashRomFile(qs(game.romPath));
            const auto* catalog = hashes ? rr::findSupportedRom(hashes->bytes, ss(hashes->sha1)) : nullptr;
            if (!catalog) {
                QMessageBox::warning(this, "ROM verification failed",
                    "The selected " + qs(game.title) + " ROM is missing or no longer matches the supported catalog.");
                return;
            }
            package.games.push_back({catalog->fileSize, catalog->sha1, game.selectionWeight});
        }
        if (!hasPositiveWeight) {
            QMessageBox::information(this, "Set a game weight", "At least one selected game needs a positive weight to appear in the blind run.");
            return;
        }
        std::string error;
        const auto encoded = rr::serializeSharedSeed(package, error);
        if (!encoded) {
            QMessageBox::warning(this, "Cannot save blind seed", qs(error));
            return;
        }
        QString path = QFileDialog::getSaveFileName(this, "Save blind seed", QDir::homePath() + "/blind-seed.rrseed",
            "Retro Roulette seed files (*.rrseed)");
        if (path.isEmpty()) return;
        if (!path.endsWith(".rrseed", Qt::CaseInsensitive)) path += ".rrseed";
        QSaveFile output(path);
        const QByteArray bytes(encoded->data(), static_cast<qsizetype>(encoded->size()));
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
            QMessageBox::warning(this, "Cannot save blind seed", "The seed file could not be written.");
            return;
        }
        QMessageBox::information(this, "Blind seed saved",
            "Share this .rrseed file with the other player. It includes the seed, run settings, and exact game fingerprints—not ROM files.");
    }
    void openBlindSeed() {
        const QString path = QFileDialog::getOpenFileName(this, "Open blind seed", QDir::homePath(),
            "Retro Roulette seed files (*.rrseed);;All files (*)");
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024) {
            QMessageBox::warning(this, "Cannot open blind seed", "The file could not be read or is not a valid seed package.");
            return;
        }
        const QByteArray bytes = file.readAll();
        std::string parseError;
        const auto package = rr::parseSharedSeed(std::string(bytes.constData(), static_cast<std::size_t>(bytes.size())), parseError);
        if (!package) {
            QMessageBox::warning(this, "Invalid blind seed", qs(parseError));
            return;
        }
        std::vector<rr::Game> runGames;
        QStringList missingRoms;
        QStringList missingBuilds;
        for (const auto& requirement : package->games) {
            const auto* catalog = rr::findSupportedRom(requirement.fileSize, requirement.sha1);
            if (!catalog) {
                QMessageBox::warning(this, "Unsupported blind seed", "This seed requires a ROM fingerprint that this version of Retro Roulette does not support.");
                return;
            }
            const rr::Game* match = nullptr;
            for (const auto& candidate : games_) {
                const auto hashes = hashRomFile(qs(candidate.romPath));
                if (hashes && hashes->bytes == requirement.fileSize && hashes->sha1 == QString::fromStdString(catalog->sha1)) {
                    match = &candidate;
                    break;
                }
            }
            if (!match) {
                missingRoms << qs(catalog->gameTitle);
                continue;
            }
            const bool currentBuild = match->buildFlavor == ss(buildFlavorFor(*match)) &&
                !match->executablePath.empty() && QFileInfo::exists(qs(match->executablePath));
            if (!currentBuild) {
                missingBuilds << qs(catalog->gameTitle);
                continue;
            }
            rr::Game copy = *match;
            copy.selectionWeight = requirement.selectionWeight;
            runGames.push_back(std::move(copy));
        }
        if (!missingRoms.isEmpty() || !missingBuilds.isEmpty()) {
            QString message;
            if (!missingRoms.isEmpty())
                message += "Import these exact ROMs first:\n" + missingRoms.join("\n") + "\n\n";
            if (!missingBuilds.isEmpty())
                message += "Build or refresh these native games first:\n" + missingBuilds.join("\n");
            QMessageBox::warning(this, "Games required by this blind seed", message.trimmed());
            return;
        }
        std::vector<std::size_t> indexes;
        indexes.reserve(runGames.size());
        for (std::size_t i = 0; i < runGames.size(); ++i) indexes.push_back(i);
        rr::RunSettings settings;
        settings.rampStyle = package->rampStyle;
        const QString seed = QString::fromUtf8(package->seed.data(), static_cast<qsizetype>(package->seed.size()));
        auto* run = new RunWindow(runGames, indexes, package->goal, package->startingLives,
                                  seed, settings, this, true);
        run->setAttribute(Qt::WA_DeleteOnClose);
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
            const bool staleBuild = game.buildFlavor != ss(buildFlavorFor(game));
            if (staleBuild || game.executablePath.empty() || !QFileInfo::exists(qs(game.executablePath)))
                missing << qs(game.title);
        }
        if (!missing.isEmpty()) {
            QMessageBox::warning(this, "Build or refresh selected games",
                "Use BUILD NATIVE beside each listed ROM to build or refresh its native runner before starting the roulette:\n\n" + missing.join("\n")); return;
        }
        if (seedInput_->text().trimmed().isEmpty()) seedInput_->setText(generatedSeed());
        saveLibrary();
        rr::RunSettings runSettings;
        runSettings.rampStyle = static_cast<rr::RampStyle>(rampCombo_->currentData().toInt());
        auto* run = new RunWindow(games_, selected, goalSpin_->value(), livesSpin_->value(),
                                  seedInput_->text().trimmed(), runSettings, this);
        run->setAttribute(Qt::WA_DeleteOnClose);
        run->begin();
        run->show();
        seedInput_->setText(generatedSeed());
    }

    std::vector<rr::Game> games_;
    int goal_ = 30;
    int lives_ = 3;
    QTableWidget* table_ = nullptr;
    QSpinBox* goalSpin_ = nullptr;
    QSpinBox* livesSpin_ = nullptr;
    QComboBox* rampCombo_ = nullptr;
    QLineEdit* seedInput_ = nullptr;
    int rampStyle_ = static_cast<int>(rr::RampStyle::Steady);
};
} // namespace

int main(int argc, char* argv[]) {
    QApplication application(argc, argv);
    QApplication::setApplicationDisplayName("Retro Roulette");
    QApplication::setStyle("Fusion");
    application.setStyleSheet(QStringLiteral(
        "QPushButton#primary{background:#c5f36b;border:0;border-radius:5px;color:#171a14;padding:10px;font-weight:800;letter-spacing:1px;}"
        "QPushButton#primary:hover{background:#d9ff83;} QPushButton#secondary{background:#22262d;border:1px solid #414650;border-radius:4px;color:#c5f36b;padding:8px 10px;}"
        "QPushButton#secondary:hover{border-color:#c5f36b;} QToolTip{background:#20242a;color:#fff;border:1px solid #414650;padding:5px;}"));
    MainWindow window;
    window.show();
    return application.exec();
}
