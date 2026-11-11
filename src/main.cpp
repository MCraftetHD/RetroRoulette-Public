#include "roulette_core.hpp"
#include "rom_catalog.hpp"
#include "rom_patch.hpp"
#include "runner_audio_patch.hpp"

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
    return game.title == "Pac-Man" ? QStringLiteral("pacman-autostart-v1-audio-v1") : QStringLiteral("runner-audio-v1");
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
    if (game.title != "Pac-Man") {
        runtimePath = QFileInfo(sourcePath).absoluteFilePath();
        return true;
    }
    std::vector<std::uint8_t> patched(image.begin(), image.end());
    if (!rr::applyPacmanStartupPatch(patched)) {
        error = "The catalogued Pac-Man startup instruction did not match; no ROM was changed.";
        return false;
    }
    const QString destination = appDataRoot() + "/runtime-roms/" + QString::fromStdString(game.id) + "-pacman-start.nes";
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
bool prepareRunnerAudioSource(const QString& buildDir, QString& patchedPath, QString& error) {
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
    const auto patched = rr::patchFastForwardAudio(std::string(bytes.constData(), static_cast<std::size_t>(bytes.size())));
    if (!patched) {
        error = "The pinned NESRecomp SDL audio policy did not match the expected source; no upstream file was modified.";
        return false;
    }
    const QString destination = buildDir + "/retro-roulette/cyc_sdl.c";
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        error = "Could not create the per-build SDL audio patch directory.";
        return false;
    }
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly) ||
        output.write(patched->data(), static_cast<qint64>(patched->size())) != static_cast<qint64>(patched->size()) ||
        !output.commit()) {
        error = "Could not write the per-build SDL audio source copy.";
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
              QWidget* parent = nullptr)
        : QDialog(parent), goal_(goal), startingLives_(startingLives), lives_(startingLives), seed_(seed) {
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
        statusLabel_ = new QLabel("Game ready");
        statusLabel_->setStyleSheet("color:#92969e;font-size:10px;");
        meta->addWidget(heartsLabel_);
        meta->addStretch();
        meta->addWidget(statusLabel_);
        root->addLayout(meta);

        auto* actions = new QHBoxLayout;
        clearButton_ = new QPushButton("✳   NEXT GAME · SCREEN CLEAR   ↗");
        clearButton_->setObjectName("primary");
        loseButton_ = new QPushButton("♥  LOSE A HEART");
        quitButton_ = new QPushButton("QUIT RUN");
        actions->addWidget(clearButton_, 2);
        actions->addWidget(loseButton_);
        actions->addWidget(quitButton_);
        root->addLayout(actions);
        auto* help = new QLabel("Pac-Man enters through its own startup routine; no buttons are injected. Use game controls for play; hold Tab or controller RT to fast-forward with bounded audio. After a clear, choose NEXT GAME; LOSE A HEART retries this screen.");
        help->setStyleSheet("color:#757a83;font-size:10px;");
        root->addWidget(help);

        setStyleSheet(styleSheet() + QStringLiteral(
            "QPushButton{background:#23262d;border:1px solid #363b45;color:#deddd7;border-radius:5px;padding:11px 13px;font-size:10px;font-weight:700;letter-spacing:1px;}"
            "QPushButton:hover{border-color:#c5f36b;color:#c5f36b;}"
            "QPushButton#primary{background:#c5f36b;color:#171a14;border:0;} QPushButton#primary:hover{background:#d7ff7c;color:#171a14;}"));

        connect(clearButton_, &QPushButton::clicked, this, [this] { clearStage(); });
        connect(loseButton_, &QPushButton::clicked, this, [this] { loseHeart(); });
        connect(quitButton_, &QPushButton::clicked, this, [this] { close(); });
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
                else
                    statusLabel_->setText("Game running · debug connection unavailable; controls are unaffected");
                return;
            }
            if (startupSocket_.state() == QAbstractSocket::UnconnectedState)
                startupSocket_.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(startupPort_));
        });
        levelPollTimer_.setInterval(200);
        connect(&levelPollTimer_, &QTimer::timeout, this, [this] {
            pollYoshiMode();
            pollWarioMode();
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
                statusLabel_->setText(QString("Yoshi’s Cookie · randomized Round %1 / Stage %2 held until play starts; press Start when ready")
                    .arg(round).arg(gameStage));
                levelPollTimer_.start();
                pollYoshiMode();
            } else if (game.title == "Wario’s Woods" && stage.gameLevel >= 0) {
                const int level = stage.gameLevel + 1;
                const QString value = QString::number(stage.gameLevel, 16).rightJustified(2, QChar('0')).toUpper();
                sendCheat(QString("HOLD 6291 %1").arg(value));
                warioHoldActive_ = true;
                statusLabel_->setText(QString("Wario’s Woods · Round %1 queued; use the game’s normal controls to begin")
                    .arg(level));
                levelPollTimer_.start();
                pollWarioMode();
            } else if (game.title == "Wario’s Woods") {
                statusLabel_->setText("Wario’s Woods · original level selection is manual; use the game’s own controls");
            } else {
                statusLabel_->setText("Game running · all controls remain manual");
            }
        });
        connect(&startupSocket_, &QTcpSocket::readyRead, this, [this] { handleDebugResponses(); });
        connect(&process_, &QProcess::started, this, [this] {
            if (debugConnectionEnabled_) {
                startupConnectAttempts_ = 0;
                statusLabel_->setText("Game running · connecting state helper");
                startupSocket_.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(startupPort_));
                startupConnectTimer_.start();
            } else {
                statusLabel_->setText("Native game running");
            }
        });
        connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            if (process_.error() == QProcess::FailedToStart)
                statusLabel_->setText("Could not start this native build. Check its path and permissions.");
        });
        connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int, QProcess::ExitStatus) {
                    startupConnectTimer_.stop();
                    levelPollTimer_.stop();
                    yoshiReadPending_ = false;
                    yoshiHoldsActive_ = false;
                    startupSocket_.abort();
                    if (!expectedExit_) statusLabel_->setText("Game closed · clear the screen or retry this round.");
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
        // $0036-$0037 is the runner-verified live game-state pointer. The
        // original ROM reaches $DA19 when its selected round has loaded.
        warioReadRequestId_ = sendDebugRequest(QJsonObject{{"cmd", "read_ram"}, {"addr", 0x0036}, {"len", 2}});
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
                if (response.value("ok").toBool() &&
                    response.value("hex").toString().toUpper() == QStringLiteral("19DA")) {
                    const auto& stage = stages_.at(stage_);
                    const int level = stage.gameLevel + 1;
                    sendCheat("UNHOLD 6291");
                    warioHoldActive_ = false;
                    levelPollTimer_.stop();
                    statusLabel_->setText(QString("Wario’s Woods · Round %1 loaded; selection released")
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
            if (mode == "14") {
                statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 confirmed; press Start when ready")
                    .arg(round).arg(gameStage));
            } else if (mode == "05" || mode == "02") {
                // The game has left its explicit push-Start screen and is
                // loading/playing; release the holds so later stage progress
                // remains under the game's control.
                sendCheat("UNHOLD 040B");
                sendCheat("UNHOLD 040C");
                yoshiHoldsActive_ = false;
                levelPollTimer_.stop();
                statusLabel_->setText(QString("Yoshi’s Cookie · Round %1 / Stage %2 confirmed; holds released")
                    .arg(round).arg(gameStage));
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
        titleLabel_->setText(QString("SCREEN %1 <span style='color:#c5f36b'>/ %2</span> — %3")
            .arg(static_cast<int>(stage_ + 1), 2, 10, QChar('0')).arg(goal_, 2, 10, QChar('0')).arg(qs(game.title).toHtmlEscaped()));
        if (stage.gameLevel >= 0 && game.title == "Pac-Man") {
            subtitleLabel_->setText(QString("%1 · level %2 · %3/5 difficulty · pressure %4/5")
                .arg(qs(game.console), QString::number(stage.gameLevel + 1),
                     QString::number(game.difficulty), QString::number(stage.pressure)));
        } else if (stage.gameLevel >= 0 && game.title == "Yoshi’s Cookie") {
            subtitleLabel_->setText(QString("%1 · round %2, stage %3 · %4/5 difficulty · pressure %5/5")
                .arg(qs(game.console), QString::number(stage.gameLevel / 10 + 1),
                     QString::number(stage.gameLevel % 10 + 1), QString::number(game.difficulty),
                     QString::number(stage.pressure)));
        } else if (stage.gameLevel >= 0 && game.title == "Wario’s Woods") {
            subtitleLabel_->setText(QString("%1 · round %2 · %3/5 difficulty · pressure %4/5")
                .arg(qs(game.console), QString::number(stage.gameLevel + 1),
                     QString::number(game.difficulty), QString::number(stage.pressure)));
        } else {
            subtitleLabel_->setText(QString("%1 · %2/5 difficulty · pressure %3/5")
                .arg(qs(game.console), QString::number(game.difficulty), QString::number(stage.pressure)));
        }
        seedLabel_->setText("SEED  " + seed_);
        progress_->setRange(0, goal_);
        progress_->setValue(static_cast<int>(stage_));
        QString hearts;
        for (int i = 0; i < startingLives_; ++i) hearts += i < lives_ ? "♥ " : "♡ ";
        heartsLabel_->setText(hearts.trimmed());
    }
    void launchCurrent() {
        if (stage_ >= stages_.size()) return;
        const auto& game = games_.at(stages_.at(stage_).gameIndex);
        const QFileInfo binary(qs(game.executablePath));
        if (!binary.exists()) {
            statusLabel_->setText("Native build is missing. Use BUILD NATIVE beside this ROM in the launcher.");
            return;
        }
        expectedExit_ = false;
        startupSocket_.abort();
        startupConnectTimer_.stop();
        levelPollTimer_.stop();
        debugResponseBuffer_.clear();
        yoshiReadPending_ = false;
        yoshiHoldsActive_ = false;
        warioReadPending_ = false;
        warioHoldActive_ = false;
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
        if (debugConnectionEnabled_) arguments << "--tcp" << QString::number(startupPort_);
        process_.setProgram(binary.absoluteFilePath());
        process_.setArguments(arguments);
        process_.setWorkingDirectory(binary.absolutePath());
        process_.start();
        statusLabel_->setText(debugConnectionEnabled_ ? "Starting game · connecting state helper…" : "Starting native game…");
    }
    void stopGame() {
        startupConnectTimer_.stop();
        levelPollTimer_.stop();
        yoshiReadPending_ = false;
        yoshiHoldsActive_ = false;
        warioReadPending_ = false;
        warioHoldActive_ = false;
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
            titleLabel_->setText("RUN COMPLETE ✳");
            subtitleLabel_->setText(QString("All %1 screens cleared. Seed %2") .arg(goal_).arg(seed_));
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
            titleLabel_->setText("OUT OF HEARTS");
            subtitleLabel_->setText(QString("You reached screen %1 of %2. Seed %3")
                .arg(stage_ + 1).arg(goal_).arg(seed_));
            statusLabel_->setText("Run over · restart from the launcher.");
            clearButton_->setEnabled(false);
            loseButton_->setEnabled(false);
            quitButton_->setText("DONE");
            connect(quitButton_, &QPushButton::clicked, this, &QDialog::accept, Qt::UniqueConnection);
            updateDisplayAfterGameOver();
            return;
        }
        updateDisplay();
        statusLabel_->setText("Heart lost · retrying this screen.");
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
    bool expectedExit_ = false;
    bool debugConnectionEnabled_ = false;
    int startupPort_ = 0;
    int startupConnectAttempts_ = 0;
    int nextDebugRequestId_ = 1;
    int yoshiReadRequestId_ = 0;
    bool yoshiReadPending_ = false;
    bool yoshiHoldsActive_ = false;
    int warioReadRequestId_ = 0;
    bool warioReadPending_ = false;
    bool warioHoldActive_ = false;
    QByteArray debugResponseBuffer_;
    QTcpSocket startupSocket_;
    QTimer levelPollTimer_;
    QTimer startupConnectTimer_;
    QProcess process_;
    QLabel* titleLabel_ = nullptr;
    QLabel* subtitleLabel_ = nullptr;
    QLabel* seedLabel_ = nullptr;
    QLabel* heartsLabel_ = nullptr;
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
        startingDifficulty_ = settings.value("startingDifficulty", 1).toInt();
        endingDifficulty_ = settings.value("endingDifficulty", 0).toInt();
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
            map.insert("rom", qs(game.romPath)); map.insert("native", qs(game.executablePath));
            map.insert("buildFlavor", qs(game.buildFlavor));
            entries.push_back(map);
        }
        QSettings settings;
        settings.setValue("library", entries);
        settings.setValue("goal", goalSpin_->value());
        settings.setValue("lives", livesSpin_->value());
        settings.setValue("startingDifficulty", startDifficultyCombo_->currentData().toInt());
        settings.setValue("endingDifficulty", endDifficultyCombo_->currentData().toInt());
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
        auto* nativeTag = new QLabel("●  NATIVE DESKTOP  ·  " + QStringLiteral(RR_VERSION));
        nativeTag->setStyleSheet("color:#9b9fa6;font:10px monospace;");
        top->addWidget(nativeTag);
        outer->addLayout(top);

        auto* hero = new QHBoxLayout;
        auto* copy = new QVBoxLayout;
        auto* eyebrow = new QLabel("THE 8-BIT GAUNTLET  /  LOCAL BUILDS ONLY");
        eyebrow->setStyleSheet("color:#c5f36b;font:10px monospace;letter-spacing:2px;");
        auto* headline = new QLabel("YOUR GAMES. YOUR GAUNTLET.");
        headline->setStyleSheet("font-size:31px;font-weight:800;letter-spacing:-1px;color:#f4f1e9;");
        auto* intro = new QLabel("Bring your own NES ROMs. Build compatible games natively from the launcher, then spin through a custom run with one shared life pool.");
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
        auto* libraryHint = new QLabel("Only catalog-matched ROM hashes are accepted; names do not affect matching."); libraryHint->setStyleSheet("color:#898e97;font-size:10px;");
        libraryText->addWidget(libraryTitle); libraryText->addWidget(libraryHint);
        libraryHead->addLayout(libraryText); libraryHead->addStretch();
        auto* import = new QPushButton("＋  ADD ROMS"); import->setObjectName("secondary");
        libraryHead->addWidget(import); left->addLayout(libraryHead);
        table_ = new QTableWidget(0, 6);
        table_->setHorizontalHeaderLabels({"USE", "GAME / LOCAL ROM", "CONSOLE", "DIFFICULTY", "NATIVE BUILD", ""});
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
        table_->horizontalHeader()->setMinimumHeight(31);
        table_->setMinimumHeight(310);
        table_->setStyleSheet("QTableWidget{background:#13161b;border:1px solid #2a2f37;border-radius:5px;color:#e5e3dc;} QHeaderView::section{background:#1d2128;color:#888e98;border:0;border-bottom:1px solid #30353e;padding:7px 6px;font:9px monospace;letter-spacing:1px;} QTableWidget::item{border:0;border-bottom:1px solid #262a31;padding:4px;} QTableWidget::item:selected{background:#22282d;}");
        left->addWidget(table_, 1);
        auto* libraryFooter = new QLabel("SHA-1 + FILE SIZE VERIFIED   ·   NO ROMS BUNDLED");
        libraryFooter->setStyleSheet("color:#777d86;font:8px monospace;letter-spacing:.4px;");
        left->addWidget(libraryFooter);
        columns->addWidget(library, 1);

        auto* setup = new QFrame; setup->setObjectName("card"); setup->setStyleSheet(gameCardStyle()); setup->setMinimumWidth(272); setup->setMaximumWidth(335);
        auto* right = new QVBoxLayout(setup); right->setContentsMargins(18, 17, 18, 16); right->setSpacing(12);
        auto* setupTitle = new QLabel("RUN SETTINGS"); setupTitle->setStyleSheet("font-size:13px;font-weight:800;letter-spacing:1px;");
        auto* setupHint = new QLabel("Your run, your rules."); setupHint->setStyleSheet("color:#898e97;font-size:10px;");
        right->addWidget(setupTitle); right->addWidget(setupHint);
        auto* goalLabel = new QLabel("SCREENS TO WIN"); goalLabel->setStyleSheet("color:#b9bbc0;font:9px monospace;letter-spacing:1px;");
        goalSpin_ = new QSpinBox; goalSpin_->setRange(1, 100); goalSpin_->setValue(goal_); goalSpin_->setSuffix(" screens");
        styleInput(goalSpin_); right->addWidget(goalLabel); right->addWidget(goalSpin_);
        auto* livesLabel = new QLabel("SHARED STARTING HEARTS"); livesLabel->setStyleSheet("color:#b9bbc0;font:9px monospace;letter-spacing:1px;");
        livesSpin_ = new QSpinBox; livesSpin_->setRange(1, 9); livesSpin_->setValue(lives_); livesSpin_->setSuffix(" hearts");
        styleInput(livesSpin_); right->addWidget(livesLabel); right->addWidget(livesSpin_);

        auto* difficultyTitle = new QLabel("DIFFICULTY RAMP");
        difficultyTitle->setStyleSheet("color:#c5f36b;font:9px monospace;letter-spacing:1px;");
        right->addWidget(difficultyTitle);
        auto* difficultyRow = new QHBoxLayout;
        difficultyRow->setSpacing(8);
        auto* startColumn = new QVBoxLayout;
        auto* startDifficultyLabel = new QLabel("START");
        startDifficultyLabel->setStyleSheet("color:#898e97;font:8px monospace;letter-spacing:.7px;");
        startDifficultyCombo_ = new QComboBox;
        for (int level = 1; level <= 5; ++level)
            startDifficultyCombo_->addItem(QString("%1 · %2").arg(level).arg(level == 1 ? "Easy" : level == 5 ? "Hard" : "Normal"), level);
        startDifficultyCombo_->setCurrentIndex(std::max(0, startDifficultyCombo_->findData(std::clamp(startingDifficulty_, 1, 5))));
        styleInput(startDifficultyCombo_);
        startColumn->addWidget(startDifficultyLabel); startColumn->addWidget(startDifficultyCombo_);
        auto* endColumn = new QVBoxLayout;
        auto* endDifficultyLabel = new QLabel("FINISH");
        endDifficultyLabel->setStyleSheet("color:#898e97;font:8px monospace;letter-spacing:.7px;");
        endDifficultyCombo_ = new QComboBox;
        endDifficultyCombo_->addItem("Auto · hardest", 0);
        for (int level = 1; level <= 5; ++level)
            endDifficultyCombo_->addItem(QString("%1 · %2").arg(level).arg(level == 1 ? "Easy" : level == 5 ? "Hard" : "Normal"), level);
        endDifficultyCombo_->setCurrentIndex(std::max(0, endDifficultyCombo_->findData(std::clamp(endingDifficulty_, 0, 5))));
        styleInput(endDifficultyCombo_);
        endColumn->addWidget(endDifficultyLabel); endColumn->addWidget(endDifficultyCombo_);
        auto* rampColumn = new QVBoxLayout;
        auto* rampLabel = new QLabel("PACE");
        rampLabel->setStyleSheet("color:#898e97;font:8px monospace;letter-spacing:.7px;");
        rampCombo_ = new QComboBox;
        rampCombo_->addItem("Steady", static_cast<int>(rr::RampStyle::Steady));
        rampCombo_->addItem("Gentle", static_cast<int>(rr::RampStyle::Gentle));
        rampCombo_->addItem("Fast", static_cast<int>(rr::RampStyle::Fast));
        rampCombo_->addItem("No ramp", static_cast<int>(rr::RampStyle::None));
        rampCombo_->setToolTip("Steady: even rise · Gentle: slow start · Fast: hard early · No ramp: keep the start level");
        rampCombo_->setCurrentIndex(std::max(0, rampCombo_->findData(std::clamp(rampStyle_, 0, 3))));
        styleInput(rampCombo_);
        rampColumn->addWidget(rampLabel); rampColumn->addWidget(rampCombo_);
        difficultyRow->addLayout(startColumn, 1); difficultyRow->addLayout(endColumn, 1); difficultyRow->addLayout(rampColumn, 1);
        right->addLayout(difficultyRow);
        auto* seedLabel = new QLabel("RUN SEED"); seedLabel->setStyleSheet("color:#b9bbc0;font:9px monospace;letter-spacing:1px;");
        auto* seedRow = new QHBoxLayout;
        seedInput_ = new QLineEdit(generatedSeed()); seedInput_->setPlaceholderText("Any text makes a reproducible seed"); styleInput(seedInput_);
        auto* reroll = new QPushButton("↻"); reroll->setToolTip("Generate a new seed"); reroll->setStyleSheet("QPushButton{background:#23272e;border:1px solid #373d47;border-radius:4px;color:#c5f36b;padding:8px 10px;font-size:16px;}");
        seedRow->addWidget(seedInput_, 1); seedRow->addWidget(reroll); right->addWidget(seedLabel); right->addLayout(seedRow);
        auto* note = new QLabel("Select a ROM and press BUILD NATIVE. NESRecomp generates and compiles a native game in your local app-data folder; no game ROMs or executables ship with the launcher.");
        note->setWordWrap(true); note->setStyleSheet("background:#20231c;border:1px solid #3c4530;border-radius:4px;color:#b9bea9;padding:9px;font-size:10px;line-height:1.35;");
        right->addWidget(note);
        auto* start = new QPushButton("SPIN UP A RUN   ↗"); start->setObjectName("primary"); start->setMinimumHeight(44); start->setCursor(Qt::PointingHandCursor);
        right->addWidget(start); right->addStretch();
        auto* tip = new QLabel("TOUGHER RATINGS ARE FAVORED LATER"); tip->setStyleSheet("color:#82868e;font:8px monospace;letter-spacing:.5px;"); tip->setAlignment(Qt::AlignCenter); right->addWidget(tip);
        columns->addWidget(setup);
        outer->addLayout(columns, 1);

        auto* foot = new QHBoxLayout;
        auto* footLeft = new QLabel("RETRO ROULETTE  ·  NATIVE FRONTEND");
        auto* footRight = new QLabel("CACHY OS / LINUX  ·  WINDOWS");
        footLeft->setStyleSheet("color:#747982;font:8px monospace;letter-spacing:1px;");
        footRight->setStyleSheet("color:#747982;font:8px monospace;letter-spacing:1px;");
        foot->addWidget(footLeft); foot->addStretch(); foot->addWidget(footRight); outer->addLayout(foot);

        setCentralWidget(page);
        setStyleSheet("QMainWindow,#page{background:#101216;color:#f4f1e9;} QPushButton{font-size:10px;font-weight:700;letter-spacing:.8px;}");
        connect(import, &QPushButton::clicked, this, [this] { importRoms(); });
        connect(reroll, &QPushButton::clicked, this, [this] { seedInput_->setText(generatedSeed()); });
        connect(start, &QPushButton::clicked, this, [this] { startRun(); });
        connect(goalSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) { goal_ = value; saveLibrary(); });
        connect(livesSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) { lives_ = value; saveLibrary(); });
        connect(startDifficultyCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { saveLibrary(); });
        connect(endDifficultyCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { saveLibrary(); });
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
            difficulty->setToolTip("Fixed catalog rating for typical game difficulty; not a player setting.");
            difficulty->setStyleSheet("color:#e5c15b;font-size:13px;letter-spacing:1px;");
            auto* console = new QTableWidgetItem(qs(game.console));
            console->setData(Qt::UserRole, qs(game.id));
            console->setForeground(QColor("#a3a9b1"));
            table_->setItem(row, 2, console);
            table_->setCellWidget(row, 3, difficulty);
            const bool built = !game.executablePath.empty() && QFileInfo::exists(qs(game.executablePath));
            auto* build = new QPushButton(built ? "REBUILD" : "BUILD NATIVE");
            build->setToolTip("Use the bundled NESRecomp source and this ROM to compile a native game build.");
            build->setStyleSheet(built
                ? "QPushButton{background:#273020;border:1px solid #48553a;border-radius:3px;color:#c5f36b;padding:7px;}"
                : "QPushButton{background:#c5f36b;border:0;border-radius:3px;color:#171a14;padding:7px;font-weight:800;}");
            connect(build, &QPushButton::clicked, this, [this, id = game.id] { buildNative(id); });
            table_->setCellWidget(row, 4, build);
            auto* remove = new QPushButton("×");
            remove->setToolTip("Remove this game from the library");
            remove->setStyleSheet("QPushButton{background:transparent;border:0;color:#888d95;font-size:17px;padding:2px 7px;} QPushButton:hover{color:#ff7886;}");
            connect(remove, &QPushButton::clicked, this, [this, id = game.id] { removeGame(id); });
            table_->setCellWidget(row, 5, remove);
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
        QString patchedAudioSource;
        QString audioPatchError;
        if (!prepareRunnerAudioSource(buildDir, patchedAudioSource, audioPatchError)) {
            QMessageBox::critical(this, "Could not enable fast-forward audio", audioPatchError);
            return;
        }
        const QString appSupport = supportRoot();
        const QString audioHook = appSupport + "/cmake/retro_roulette_runner_audio.cmake";
        if (appSupport.isEmpty() || !QFileInfo::exists(audioHook)) {
            QMessageBox::critical(this, "Build support file missing",
                "Retro Roulette's NESRecomp audio hook could not be found. Reinstall or rebuild the application.");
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
                               "-DRR_PATCHED_CYC_SDL=" + patchedAudioSource});
        dialog->exec();
    }
    void removeGame(const std::string& id) {
        const auto result = QMessageBox::question(this, "Remove game", "Remove this game from the launcher library? The imported ROM file will remain in app data.");
        if (result != QMessageBox::Yes) return;
        games_.erase(std::remove_if(games_.begin(), games_.end(), [&](const rr::Game& game) { return game.id == id; }), games_.end());
        saveLibrary(); refreshTable();
    }
    void startRun() {
        std::vector<std::size_t> selected;
        for (int row = 0; row < table_->rowCount(); ++row) {
            auto* check = table_->item(row, 0);
            if (!check || check->checkState() != Qt::Checked) continue;
            const auto id = ss(check->data(Qt::UserRole).toString());
            for (std::size_t i = 0; i < games_.size(); ++i) if (games_[i].id == id) selected.push_back(i);
        }
        if (selected.empty()) {
            QMessageBox::information(this, "Choose games", "Select at least one imported ROM to include in your run."); return;
        }
        QStringList missing;
        for (auto index : selected) {
            if (games_[index].executablePath.empty() || !QFileInfo::exists(qs(games_[index].executablePath)))
                missing << qs(games_[index].title);
        }
        if (!missing.isEmpty()) {
            QMessageBox::warning(this, "Build selected games first",
                "Use BUILD NATIVE beside each selected ROM before starting the roulette:\n\n" + missing.join("\n")); return;
        }
        if (seedInput_->text().trimmed().isEmpty()) seedInput_->setText(generatedSeed());
        saveLibrary();
        rr::RunSettings runSettings;
        runSettings.startingDifficulty = startDifficultyCombo_->currentData().toInt();
        runSettings.endingDifficulty = endDifficultyCombo_->currentData().toInt();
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
    QComboBox* startDifficultyCombo_ = nullptr;
    QComboBox* endDifficultyCombo_ = nullptr;
    QComboBox* rampCombo_ = nullptr;
    QLineEdit* seedInput_ = nullptr;
    int startingDifficulty_ = 1;
    int endingDifficulty_ = 0;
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
