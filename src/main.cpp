#include "roulette_core.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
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
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QCloseEvent>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <vector>

namespace {
QString appDataRoot() {
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(path);
    return path;
}
QString qs(const std::string& value) { return QString::fromStdString(value); }
std::string ss(const QString& value) { return value.toStdString(); }
QString generatedSeed() { return QString::number(QRandomGenerator::global()->generate64(), 16).toUpper(); }

QString gameCardStyle() {
    return QStringLiteral("QFrame#card{background:#171a20;border:1px solid #2b3038;border-radius:10px;}");
}

class RunWindow final : public QDialog {
public:
    RunWindow(const std::vector<rr::Game>& games, const std::vector<std::size_t>& selected,
              int goal, int startingLives, const QString& seed, QWidget* parent = nullptr)
        : QDialog(parent), goal_(goal), startingLives_(startingLives), lives_(startingLives), seed_(seed) {
        for (auto index : selected) games_.push_back(games.at(index));
        stages_ = rr::makeRun(games_, allIndexes(), goal_, ss(seed_));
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
        clearButton_ = new QPushButton("✳   SCREEN CLEAR   ↗");
        clearButton_->setObjectName("primary");
        loseButton_ = new QPushButton("♥  LOSE A HEART");
        quitButton_ = new QPushButton("QUIT RUN");
        actions->addWidget(clearButton_, 2);
        actions->addWidget(loseButton_);
        actions->addWidget(quitButton_);
        root->addLayout(actions);
        auto* help = new QLabel("The roulette overlay stays on top. Clear or lose a heart here to move the run along.");
        help->setStyleSheet("color:#757a83;font-size:10px;");
        root->addWidget(help);

        setStyleSheet(styleSheet() + QStringLiteral(
            "QPushButton{background:#23262d;border:1px solid #363b45;color:#deddd7;border-radius:5px;padding:11px 13px;font-size:10px;font-weight:700;letter-spacing:1px;}"
            "QPushButton:hover{border-color:#c5f36b;color:#c5f36b;}"
            "QPushButton#primary{background:#c5f36b;color:#171a14;border:0;} QPushButton#primary:hover{background:#d7ff7c;color:#171a14;}"));

        connect(clearButton_, &QPushButton::clicked, this, [this] { clearStage(); });
        connect(loseButton_, &QPushButton::clicked, this, [this] { loseHeart(); });
        connect(quitButton_, &QPushButton::clicked, this, [this] { close(); });
        connect(&process_, &QProcess::started, this, [this] { statusLabel_->setText("Native game running"); });
        connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            if (process_.error() == QProcess::FailedToStart)
                statusLabel_->setText("Could not start this native build. Check its path and permissions.");
        });
        connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int, QProcess::ExitStatus) {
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
        subtitleLabel_->setText(QString("%1 · %2/5 difficulty · pressure %3/5")
            .arg(qs(game.console), QString::number(game.difficulty), QString::number(stage.pressure)));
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
            statusLabel_->setText("Native game build is missing: attach a compiled game executable in the launcher.");
            return;
        }
        expectedExit_ = false;
        process_.setProgram(binary.absoluteFilePath());
        process_.setWorkingDirectory(binary.absolutePath());
        process_.start();
        statusLabel_->setText("Starting native game…");
    }
    void stopGame() {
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
        const auto entries = settings.value("library").toList();
        for (const auto& entry : entries) {
            const auto map = entry.toMap();
            rr::Game game;
            game.id = ss(map.value("id").toString());
            game.title = ss(map.value("title").toString());
            game.console = ss(map.value("console", "NES").toString());
            game.difficulty = map.value("difficulty", 1).toInt();
            game.romPath = ss(map.value("rom").toString());
            game.executablePath = ss(map.value("native").toString());
            if (!game.id.empty() && !game.romPath.empty()) games_.push_back(game);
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
            entries.push_back(map);
        }
        QSettings settings;
        settings.setValue("library", entries);
        settings.setValue("goal", goalSpin_->value());
        settings.setValue("lives", livesSpin_->value());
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
        auto* intro = new QLabel("Bring your own NES ROMs and attach native recompiled game builds. Spin through a custom run with one shared life pool.");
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
        auto* libraryHint = new QLabel("Imported ROMs stay in your local app-data folder."); libraryHint->setStyleSheet("color:#898e97;font-size:10px;");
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
        auto* libraryFooter = new QLabel("SUPPORTED INPUT: .NES   ·   NO ROMS ARE BUNDLED WITH RETRO ROULETTE");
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
        auto* seedLabel = new QLabel("RUN SEED"); seedLabel->setStyleSheet("color:#b9bbc0;font:9px monospace;letter-spacing:1px;");
        auto* seedRow = new QHBoxLayout;
        seedInput_ = new QLineEdit(generatedSeed()); seedInput_->setPlaceholderText("Any text makes a reproducible seed"); styleInput(seedInput_);
        auto* reroll = new QPushButton("↻"); reroll->setToolTip("Generate a new seed"); reroll->setStyleSheet("QPushButton{background:#23272e;border:1px solid #373d47;border-radius:4px;color:#c5f36b;padding:8px 10px;font-size:16px;}");
        seedRow->addWidget(seedInput_, 1); seedRow->addWidget(reroll); right->addWidget(seedLabel); right->addLayout(seedRow);
        auto* note = new QLabel("A ROM is source material, not a runnable port. Use NESRecomp and a title-specific native game project, then attach its built executable to play.");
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
        connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) { onItemChanged(item); });
        connect(goalSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) { goal_ = value; saveLibrary(); });
        connect(livesSpin_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) { lives_ = value; saveLibrary(); });
    }
    void styleInput(QWidget* widget) {
        widget->setStyleSheet("QSpinBox,QLineEdit{background:#111419;border:1px solid #353a44;border-radius:4px;color:#c5f36b;padding:8px;font:12px monospace;} QSpinBox::up-button,QSpinBox::down-button{width:18px;border:0;}");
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
            name->setFlags(name->flags() | Qt::ItemIsEditable);
            table_->setItem(row, 1, name);
            auto* difficulty = new QComboBox;
            for (int stars = 1; stars <= 5; ++stars) difficulty->addItem(QString("%1  %2").arg(QString(stars, QChar(0x2605)), QString(5 - stars, QChar(0x2606))), stars);
            difficulty->setCurrentIndex(std::clamp(game.difficulty, 1, 5) - 1);
            difficulty->setStyleSheet("QComboBox{background:#20242a;border:1px solid #343943;color:#e5c15b;border-radius:3px;padding:5px;font-size:10px;} QComboBox QAbstractItemView{background:#20242a;color:#fff;}");
            connect(difficulty, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, id = game.id, difficulty](int) {
                if (auto* itemGame = findGame(id)) { itemGame->difficulty = difficulty->currentData().toInt(); saveLibrary(); }
            });
            auto* console = new QTableWidgetItem(qs(game.console));
            console->setData(Qt::UserRole, qs(game.id));
            console->setForeground(QColor("#a3a9b1"));
            table_->setItem(row, 2, console);
            table_->setCellWidget(row, 3, difficulty);
            auto* runtime = new QWidget;
            auto* runtimeLayout = new QHBoxLayout(runtime);
            runtimeLayout->setContentsMargins(2, 1, 2, 1);
            runtimeLayout->setSpacing(4);
            auto* source = new QPushButton("GENERATE C");
            source->setToolTip("Run NESRecomp to emit C source. A title-specific native runner is still required.");
            source->setStyleSheet("QPushButton{background:#22262d;border:1px solid #414650;border-radius:3px;color:#aeb3bc;padding:6px;} QPushButton:hover{border-color:#8793a3;color:#fff;}");
            connect(source, &QPushButton::clicked, this, [this, id = game.id] { generateSources(id); });
            auto* attach = new QPushButton(game.executablePath.empty() ? "ATTACH EXE" : "NATIVE ✓");
            attach->setToolTip(game.executablePath.empty() ? "Choose this game's native recompiled executable" : qs(game.executablePath));
            attach->setStyleSheet(game.executablePath.empty()
                ? "QPushButton{background:#22262d;border:1px solid #414650;border-radius:3px;color:#b8bbc2;padding:6px;} QPushButton:hover{border-color:#c5f36b;color:#c5f36b;}"
                : "QPushButton{background:#273020;border:1px solid #48553a;border-radius:3px;color:#c5f36b;padding:6px;}");
            connect(attach, &QPushButton::clicked, this, [this, id = game.id] { attachExecutable(id); });
            runtimeLayout->addWidget(source);
            runtimeLayout->addWidget(attach);
            table_->setCellWidget(row, 4, runtime);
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
        auto* item = new QTableWidgetItem("No games yet — import an NES ROM you legally own to get started.");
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
    void onItemChanged(QTableWidgetItem* item) {
        if (!item || item->column() != 1) return;
        const auto id = ss(item->data(Qt::UserRole).toString());
        if (auto* game = findGame(id)) { game->title = ss(item->text().trimmed()); saveLibrary(); }
    }
    void importRoms() {
        const auto paths = QFileDialog::getOpenFileNames(this, "Import NES ROMs", QDir::homePath(),
            "NES ROMs (*.nes *.unf *.unif);;All files (*)");
        if (paths.isEmpty()) return;
        const QString romDirectory = appDataRoot() + "/roms";
        QDir().mkpath(romDirectory);
        QStringList failures;
        for (const auto& path : paths) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) { failures << QFileInfo(path).fileName() + ": cannot read file"; continue; }
            QCryptographicHash hash(QCryptographicHash::Sha256);
            while (!file.atEnd()) hash.addData(file.read(1024 * 1024));
            const QString id = hash.result().toHex().left(16);
            if (findGame(ss(id))) continue;
            const QFileInfo source(path);
            const QString destination = romDirectory + "/" + id + "." + source.suffix();
            if (source.canonicalFilePath() != QFileInfo(destination).canonicalFilePath() && !QFile::exists(destination)) {
                if (!QFile::copy(path, destination)) { failures << source.fileName() + ": could not copy into app data"; continue; }
            }
            rr::Game game;
            game.id = ss(id);
            game.title = ss(source.completeBaseName());
            game.console = "NES";
            game.difficulty = 1;
            game.romPath = ss(QFileInfo(destination).absoluteFilePath());
            games_.push_back(game);
        }
        std::sort(games_.begin(), games_.end(), [](const rr::Game& a, const rr::Game& b) { return a.title < b.title; });
        saveLibrary(); refreshTable();
        if (!failures.isEmpty()) QMessageBox::warning(this, "Some ROMs were not imported", failures.join('\n'));
    }
    void attachExecutable(const std::string& id) {
#ifdef Q_OS_WIN
        const QString filter = "Windows executables (*.exe);;All files (*)";
#else
        const QString filter = "Native executables (*);;All files (*)";
#endif
        const QString path = QFileDialog::getOpenFileName(this, "Attach native recompiled game", QDir::homePath(), filter);
        if (path.isEmpty()) return;
        if (auto* game = findGame(id)) { game->executablePath = ss(QFileInfo(path).absoluteFilePath()); saveLibrary(); refreshTable(); }
    }
    void generateSources(const std::string& id) {
        auto* game = findGame(id);
        if (!game) return;
        QString cli = QStandardPaths::findExecutable("nesrecomp");
#ifdef Q_OS_WIN
        if (cli.isEmpty()) cli = QStandardPaths::findExecutable("nesrecomp.exe");
#endif
        if (cli.isEmpty()) cli = QFileDialog::getOpenFileName(this, "Select NESRecomp CLI", QDir::homePath(), "NESRecomp executable (*)");
        if (cli.isEmpty()) return;
        const QString output = appDataRoot() + "/generated/" + qs(game->id);
        QDir().mkpath(QFileInfo(output).absolutePath());
        auto* dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle("NESRecomp · Generate native C");
        dialog->resize(650, 390);
        auto* layout = new QVBoxLayout(dialog);
        auto* heading = new QLabel("Generating static-recompiled source for " + qs(game->title));
        heading->setStyleSheet("font-weight:700;font-size:14px;");
        auto* outputView = new QPlainTextEdit;
        outputView->setReadOnly(true);
        outputView->setStyleSheet("background:#0d1014;color:#b5dc83;font:10px monospace;border:1px solid #343941;");
        auto* explanation = new QLabel("Important: NESRecomp generates C source. This is not a playable executable by itself; a title-specific port project must link it with the NESRecomp runner before you can attach the game binary.");
        explanation->setWordWrap(true);
        explanation->setStyleSheet("color:#a6aab0;font-size:10px;");
        auto* close = new QPushButton("CLOSE");
        close->setEnabled(false);
        layout->addWidget(heading); layout->addWidget(outputView, 1); layout->addWidget(explanation); layout->addWidget(close, 0, Qt::AlignRight);
        auto* process = new QProcess(dialog);
        connect(process, &QProcess::readyReadStandardOutput, dialog, [process, outputView] { outputView->appendPlainText(QString::fromLocal8Bit(process->readAllStandardOutput())); });
        connect(process, &QProcess::readyReadStandardError, dialog, [process, outputView] { outputView->appendPlainText(QString::fromLocal8Bit(process->readAllStandardError())); });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), dialog,
            [outputView, close](int code, QProcess::ExitStatus status) {
                outputView->appendPlainText(status == QProcess::NormalExit && code == 0
                    ? "\nC generation finished successfully. Integrate the output with a matching native game project, build it, then attach that executable in the library."
                    : QString("\nNESRecomp exited with code %1.").arg(code));
                close->setEnabled(true);
            });
        connect(process, &QProcess::errorOccurred, dialog, [outputView, close](QProcess::ProcessError) {
            outputView->appendPlainText("Could not start NESRecomp. Check the CLI path and platform compatibility."); close->setEnabled(true);
        });
        connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
        process->start(cli, {"build", "--rom", qs(game->romPath), "--output", output});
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
            QMessageBox::warning(this, "Native game builds needed",
                "Attach a title-specific native recompiled executable for each selected game before starting:\n\n" + missing.join("\n")); return;
        }
        if (seedInput_->text().trimmed().isEmpty()) seedInput_->setText(generatedSeed());
        saveLibrary();
        auto* run = new RunWindow(games_, selected, goalSpin_->value(), livesSpin_->value(), seedInput_->text().trimmed(), this);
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
    QLineEdit* seedInput_ = nullptr;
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
