#include "mainwindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

#include <csignal>
#include <unistd.h>

using namespace waydrover;

namespace {

// A collapsible section: toggle button + content widget, hidden by default.
QWidget *collapsibleSection(QWidget *parent, QToolButton **toggleOut,
                            const QString &title)
{
    auto *wrap = new QWidget(parent);
    auto *layout = new QVBoxLayout(wrap);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto *toggle = new QToolButton(wrap);
    toggle->setText(title);
    toggle->setCheckable(true);
    toggle->setChecked(false);
    toggle->setArrowType(Qt::RightArrow);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setStyleSheet("QToolButton { border: none; padding: 2px 4px; }");
    layout->addWidget(toggle);

    auto *content = new QWidget(wrap);
    content->setVisible(false);
    layout->addWidget(content);

    QObject::connect(toggle, &QToolButton::toggled, content,
                     [toggle, content](bool expanded) {
                         content->setVisible(expanded);
                         toggle->setArrowType(expanded ? Qt::DownArrow
                                                       : Qt::RightArrow);
                     });
    *toggleOut = toggle;
    return content;
}

QPushButton *cardButton(const QString &text, QWidget *parent)
{
    auto *btn = new QPushButton(text, parent);
    btn->setObjectName("primaryButton");
    QFont font = btn->font();
    font.setBold(true);
    btn->setFont(font);
    return btn;
}

bool isInTitleBar(QWidget *widget, QWidget *titleBar)
{
    for (QObject *o = widget; o; o = o->parent()) {
        if (o == titleBar)
            return true;
        if (qobject_cast<QPushButton *>(o))
            return false;
    }
    return false;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle("Waydrover");
    setWindowIcon(QIcon(QStringLiteral(":/waydrover.png")));
    resize(640, 600);
    setMinimumSize(520, 400);

    // Frameless window with a custom titlebar (below). The fixed
    // near-black + blurple-hint scheme is deliberate: it must look the
    // same regardless of the user's desktop color scheme.
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);

    auto *central = new QWidget(this);
    central->setObjectName("central");
    central->setStyleSheet(R"(
QWidget#central { background: #101114; color: #e8e9eb; border: 1px solid #2c3038; }
QWidget#titleBar { background: #0b0c0f; border-bottom: 1px solid #23262e; }
QLabel#titleLabel { color: #e8e9eb; font-weight: 600; font-size: 13px; }
QLabel#statusLabel { color: #9aa3ad; }
QFrame#clientCard { background: #1a1c21; border: 1px solid #2c3038; border-radius: 10px; }
QLabel#iconPlate { background: #23262e; border-radius: 9px; }
QLabel#badge { background: #5865f2; color: #ffffff; border-radius: 7px;
               padding: 1px 7px; font-size: 11px; font-weight: 600; }
QPushButton { background: #262a33; color: #e8e9eb; border: 1px solid #333845;
              border-radius: 7px; padding: 5px 12px; }
QPushButton:hover { background: #2f3440; }
QPushButton:pressed { background: #1f222a; }
QPushButton:disabled { color: #6b7280; }
QPushButton#primaryButton { background: #5865f2; border-color: #5865f2; color: #ffffff; }
QPushButton#primaryButton:hover { background: #4752d8; }
QPushButton#winBtn { background: transparent; border: none; border-radius: 6px;
                     color: #c9ced6; font-size: 14px; padding: 2px 9px; }
QPushButton#winBtn:hover { background: #262a33; color: #ffffff; }
QPushButton#closeBtn:hover { background: #5865f2; color: #ffffff; }
QLineEdit, QComboBox, QSpinBox, QPlainTextEdit {
    background: #17191d; border: 1px solid #2c3038; border-radius: 6px;
    color: #e8e9eb; padding: 3px 6px; selection-background-color: #5865f2; }
QComboBox::drop-down { border: none; }
QCheckBox { color: #e8e9eb; }
QScrollArea { border: none; background: transparent; }
QScrollArea > QWidget > QWidget { background: transparent; }
QScrollBar:vertical { background: #101114; width: 10px; margin: 0; border: none; }
QScrollBar::handle:vertical { background: #2c3038; border-radius: 5px; min-height: 24px; }
QScrollBar::handle:vertical:hover { background: #3a3f4a; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; border: none; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
)");
    auto *outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 12);
    outer->setSpacing(0);

    // Custom titlebar ------------------------------------------------------------
    titleBar_ = new QWidget(central);
    titleBar_->setObjectName("titleBar");
    titleBar_->setFixedHeight(38);
    auto *titleRow = new QHBoxLayout(titleBar_);
    titleRow->setContentsMargins(10, 0, 6, 0);
    titleRow->setSpacing(6);
    auto *titleIcon = new QLabel(titleBar_);
    titleIcon->setPixmap(QIcon(QStringLiteral(":/waydrover.png")).pixmap(18, 18));
    titleRow->addWidget(titleIcon);
    auto *titleLabel = new QLabel("Waydrover", titleBar_);
    titleLabel->setObjectName("titleLabel");
    titleRow->addWidget(titleLabel);
    titleRow->addStretch();
    auto *refreshBtn = new QPushButton(QStringLiteral("⟳"), titleBar_);
    refreshBtn->setObjectName("winBtn");
    refreshBtn->setToolTip("Re-detect Discord clients");
    connect(refreshBtn, &QPushButton::clicked, this, [this] {
        refreshDetection();
        updateDoctor();
        refreshLogView();
    });
    titleRow->addWidget(refreshBtn);
    auto *minBtn = new QPushButton(QStringLiteral("—"), titleBar_);
    minBtn->setObjectName("winBtn");
    minBtn->setToolTip("Minimize");
    connect(minBtn, &QPushButton::clicked, this,
            [this] { showMinimized(); });
    titleRow->addWidget(minBtn);
    maxBtn_ = new QPushButton(QStringLiteral("▢"), titleBar_);
    maxBtn_->setObjectName("winBtn");
    maxBtn_->setToolTip("Maximize");
    connect(maxBtn_, &QPushButton::clicked, this,
            [this] { toggleMaximize(); });
    titleRow->addWidget(maxBtn_);
    auto *closeBtn = new QPushButton(QStringLiteral("✕"), titleBar_);
    closeBtn->setObjectName("winBtn");
    closeBtn->setProperty("closeBtn", true);
    closeBtn->setStyleSheet("QPushButton#closeBtn:hover { background: #5865f2; color: #ffffff; }");
    closeBtn->setToolTip("Close");
    connect(closeBtn, &QPushButton::clicked, this,
            [this] { close(); });
    titleRow->addWidget(closeBtn);
    outer->addWidget(titleBar_);

    auto *content = new QWidget(central);
    auto *inner = new QVBoxLayout(content);
    inner->setContentsMargins(16, 12, 16, 0);
    inner->setSpacing(10);
    outer->addWidget(content, 1);

    // Client cards ---------------------------------------------------------------
    auto *scroll = new QScrollArea(content);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *cardsHost = new QWidget(scroll);
    cardsLayout_ = new QVBoxLayout(cardsHost);
    cardsLayout_->setContentsMargins(2, 2, 2, 2);
    cardsLayout_->setSpacing(8);
    cardsLayout_->addStretch();
    scroll->setWidget(cardsHost);
    inner->addWidget(scroll, 1);

    auto *manualBtn = new QPushButton("+  Custom client binary…", content);
    manualBtn->setFlat(true);
    manualBtn->setToolTip("Point Waydrover at a client binary that "
                          "detection missed");
    connect(manualBtn, &QPushButton::clicked, this,
            [this] { pickManualClient(); });
    inner->addWidget(manualBtn, 0, Qt::AlignLeft);

    statusLabel_ = new QLabel(content);
    statusLabel_->setObjectName("statusLabel");
    statusLabel_->setWordWrap(true);
    inner->addWidget(statusLabel_);

    // Proxy row (one slim line) --------------------------------------------------
    auto *proxyRow = new QHBoxLayout();
    proxyRow->setSpacing(8);
    proxyCheck_ = new QCheckBox("Proxy", content);
    proxyCheck_->setToolTip(
        "Route the client's TCP traffic through a proxy (--proxy-server). "
        "Most users don't need this — the voice fix works without one.");
    proxyEdit_ = new QLineEdit(content);
    proxyEdit_->setPlaceholderText("socks5://127.0.0.1:1080");
    proxyEdit_->setEnabled(false);
    proxyRow->addWidget(proxyCheck_);
    proxyRow->addWidget(proxyEdit_, 1);
    inner->addLayout(proxyRow);
    connect(proxyCheck_, &QCheckBox::toggled, this, [this](bool on) {
        proxyEdit_->setEnabled(on);
        saveWidgetsToConfig();
    });
    connect(proxyEdit_, &QLineEdit::editingFinished, this,
            [this] { saveWidgetsToConfig(); });

    // Advanced (collapsed) ---------------------------------------------------------
    {
        auto *advContent = collapsibleSection(content, &advancedToggle_,
                                              "Advanced settings");
        auto *advForm = new QFormLayout(advContent);
        triggerCombo_ = new QComboBox(advContent);
        triggerCombo_->addItem("Client default", "");
        triggerCombo_->addItem("74 — native clients (Phoenix/Electron)", "74");
        triggerCombo_->addItem("first — WebRTC clients (Vesktop…)", "first");
        advForm->addRow("UDP trigger", triggerCombo_);
        connect(triggerCombo_, &QComboBox::currentIndexChanged, this,
                [this](int) { saveWidgetsToConfig(); });
        auto *packetRow = new QHBoxLayout();
        packetEdit_ = new QLineEdit(advContent);
        auto *packetBrowse = new QPushButton("Browse…", advContent);
        packetRow->addWidget(packetEdit_);
        packetRow->addWidget(packetBrowse);
        advForm->addRow("Packet file (optional)", packetRow);
        connect(packetEdit_, &QLineEdit::editingFinished, this,
                [this] { saveWidgetsToConfig(); });
        connect(packetBrowse, &QPushButton::clicked, this, [this] {
            const QString picked = QFileDialog::getOpenFileName(
                this, "Select packet file",
                QFileInfo(cfg_.path).absolutePath());
            if (!picked.isEmpty()) {
                packetEdit_->setText(picked);
                saveWidgetsToConfig();
            }
        });
        delaySpin_ = new QSpinBox(advContent);
        delaySpin_->setRange(0, 10000);
        delaySpin_->setSuffix(" ms");
        advForm->addRow("Delay after injected bytes", delaySpin_);
        connect(delaySpin_, &QSpinBox::valueChanged, this,
                [this](int) { saveWidgetsToConfig(); });
        logCheck_ = new QCheckBox("Write waydrover.log", advContent);
        advForm->addRow("", logCheck_);
        connect(logCheck_, &QCheckBox::toggled, this,
                [this](bool) { saveWidgetsToConfig(); });
        inner->addWidget(advContent->parentWidget());
    }

    // Diagnostics (collapsed) ------------------------------------------------------
    {
        auto *diagContent = collapsibleSection(content, &diagnosticsToggle_,
                                               "Diagnostics && log");
        auto *diagLayout = new QVBoxLayout(diagContent);
        doctorLabel_ = new QLabel(diagContent);
        doctorLabel_->setWordWrap(true);
        diagLayout->addWidget(doctorLabel_);
        logView_ = new QPlainTextEdit(diagContent);
        logView_->setReadOnly(true);
        logView_->setMaximumBlockCount(200);
        logView_->setMinimumHeight(110);
        diagLayout->addWidget(logView_);
        auto *logRefresh = new QPushButton("Refresh log", diagContent);
        diagLayout->addWidget(logRefresh, 0, Qt::AlignLeft);
        connect(logRefresh, &QPushButton::clicked, this,
                [this] { refreshLogView(); });
        inner->addWidget(diagContent->parentWidget());
    }
    connect(diagnosticsToggle_, &QToolButton::toggled, this, [this](bool) {
        updateDoctor();
        refreshLogView();
    });

    qApp->installEventFilter(this);
    setCentralWidget(central);

    cfg_ = loadConfig(resolvedConfigPath());
    loadConfigIntoWidgets();
    refreshDetection();
    updateDoctor();
    refreshLogView();

    // Some clients (Sunbird) rewrite their own .desktop entry to stock as
    // part of an update, which silently drops Waydrover from the menu on the
    // next launch. Re-assert our overrides at startup and periodically while
    // the window is open so a GUI-launched session heals itself too.
    repairInstalls();
    auto *heal = new QTimer(this);
    connect(heal, &QTimer::timeout, this, [this] {
        if (repairInstalls() > 0) {
            setStatus("Re-applied launch entries after a client update.");
            refreshDetection();
        }
    });
    heal->start(15000);
}

void MainWindow::toggleMaximize()
{
    if (isMaximized())
        showNormal();
    else
        showMaximized();
    updateMaxButton();
}

void MainWindow::updateMaxButton()
{
    if (!maxBtn_)
        return;
    const bool maximized = isMaximized();
    maxBtn_->setText(maximized ? QStringLiteral("❐")
                               : QStringLiteral("▢"));
    maxBtn_->setToolTip(maximized ? "Restore" : "Maximize");
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    auto *widget = qobject_cast<QWidget *>(obj);
    if (!widget || widget->window() != this)
        return QMainWindow::eventFilter(obj, event);

    const auto *mouse = static_cast<QMouseEvent *>(event);
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        if (mouse->button() != Qt::LeftButton)
            break;
        const QPoint global = mouse->globalPosition().toPoint();
        const QRect rect = geometry();
        if (!isMaximized()) {
            const int m = 8;
            Qt::Edges edges;
            if (global.x() <= rect.left() + m)
                edges |= Qt::LeftEdge;
            if (global.x() >= rect.right() - m)
                edges |= Qt::RightEdge;
            if (global.y() <= rect.top() + m)
                edges |= Qt::TopEdge;
            if (global.y() >= rect.bottom() - m)
                edges |= Qt::BottomEdge;
            if (edges != Qt::Edges()) {
                if (auto *handle = windowHandle()) {
                    handle->startSystemResize(edges);
                    return true;
                }
            }
        }
        if (titleBar_ && isInTitleBar(widget, titleBar_)) {
            const QString platform = QGuiApplication::platformName();
            if (auto *handle = windowHandle();
                (platform.startsWith(QStringLiteral("wayland"))
                 || platform == QStringLiteral("xcb"))
                && handle) {
                handle->startSystemMove();
                return true;
            }
            // Manual fallback (offscreen/no-WM platforms): track the drag.
            dragging_ = true;
            dragOffset_ = global - pos();
            return true;
        }
        break;
    }
    case QEvent::MouseMove:
        if (dragging_) {
            move(mouse->globalPosition().toPoint() - dragOffset_);
            return true;
        }
        break;
    case QEvent::MouseButtonRelease:
        dragging_ = false;
        break;
    case QEvent::MouseButtonDblClick:
        if (mouse->button() == Qt::LeftButton && titleBar_
            && isInTitleBar(widget, titleBar_)) {
            toggleMaximize();
            return true;
        }
        break;
    default:
        break;
    }
    return QMainWindow::eventFilter(obj, event);
}

void MainWindow::addCandidateCard(const Candidate &cand)
{
    const bool flatpak = cand.isFlatpak();
    const bool installed = !flatpak && isInstalledForBinary(cand.binary);
    const bool running = !runningPidsFor(cand).isEmpty();

    // Card/plate/badge colors come from the central fixed stylesheet.
    auto *card = new QFrame();
    card->setObjectName("clientCard");
    auto *row = new QHBoxLayout(card);
    row->setContentsMargins(12, 10, 12, 10);
    row->setSpacing(12);

    // Uniform icon plate so each client's own (differently styled, some
    // dark-on-dark) theme icon sits on the same neutral background.
    auto *iconPlate = new QLabel(card);
    iconPlate->setObjectName("iconPlate");
    const QIcon icon = QIcon::fromTheme(cand.icon.isEmpty()
                                            ? QStringLiteral("discord")
                                            : cand.icon);
    iconPlate->setPixmap((icon.isNull()
                              ? QIcon::fromTheme("application-x-executable")
                              : icon)
                             .pixmap(26, 26));
    iconPlate->setAlignment(Qt::AlignCenter);
    iconPlate->setFixedSize(40, 40);
    row->addWidget(iconPlate, 0, Qt::AlignTop);

    auto *texts = new QVBoxLayout();
    texts->setSpacing(2);
    auto *nameRow = new QHBoxLayout();
    nameRow->setSpacing(8);
    auto *nameLabel = new QLabel(cand.name, card);
    QFont nameFont = nameLabel->font();
    nameFont.setBold(true);
    nameLabel->setFont(nameFont);
    nameRow->addWidget(nameLabel);
    if (installed) {
        auto *badge = new QLabel("Installed", card);
        badge->setObjectName("badge");
        nameRow->addWidget(badge, 0, Qt::AlignVCenter);
    }
    nameRow->addStretch();
    texts->addLayout(nameRow);

    QString meta = QString("trigger %1").arg(cand.trigger);
    if (flatpak)
        meta += " · unsupported: sandbox blocks LD_PRELOAD";
    else if (!installed)
        meta += " · not installed";
    if (running)
        meta += " · running";
    // Path on its own line (elided; full text in tooltip) so the short
    // status line below never garbles into the path.
    const QString pathText = QFontMetrics(nameLabel->font()).elidedText(
        cand.describePath(), Qt::ElideMiddle, 300);
    auto *pathLabel = new QLabel(pathText, card);
    pathLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    pathLabel->setToolTip(cand.describePath() + "\n" + cand.tierNote()
                          + (installed ? "\nWaydrover installed" : ""));
    texts->addWidget(pathLabel);
    auto *metaLabel = new QLabel(meta, card);
    QFont metaFont = metaLabel->font();
    metaFont.setPointSize(qMax(8, metaFont.pointSize() - 1));
    metaLabel->setFont(metaFont);
    texts->addWidget(metaLabel);
    row->addLayout(texts, 1);

    auto *buttons = new QVBoxLayout();
    buttons->setSpacing(6);
    // "&" must be escaped as "&&" in button text or Qt renders it as a
    // mnemonic underscore ("Install _launch").
    const QString primaryText =
        flatpak ? QStringLiteral("Launch")
                : running ? QStringLiteral("Restart && launch")
                          : installed ? QStringLiteral("Launch")
                                      : QStringLiteral("Install && launch");
    auto *primaryBtn = cardButton(primaryText, card);
    primaryBtn->setEnabled(!flatpak);
    primaryBtn->setDefault(true);
    connect(primaryBtn, &QPushButton::clicked, this, [this, cand] {
        saveWidgetsToConfig();
        if (!isInstalledForBinary(cand.binary)) {
            if (!installCandidates({cand}))
                return;
        }
        launchClient(cand);
    });
    buttons->addWidget(primaryBtn);

    auto *toggleBtn = new QPushButton(installed ? "Uninstall" : "Install",
                                      card);
    toggleBtn->setEnabled(!flatpak);
    connect(toggleBtn, &QPushButton::clicked, this, [this, cand] {
        if (isInstalledForBinary(cand.binary)) {
            uninstallFrom({cand.id}, false);
            setStatus("Removed Waydrover entries for " + cand.name + ".");
            refreshDetection();
        } else {
            installCandidates({cand});
        }
    });
    buttons->addWidget(toggleBtn);
    row->addLayout(buttons);

    cardsLayout_->insertWidget(cardsLayout_->count() - 1, card);
}

void MainWindow::rebuildCards()
{
    // clear all but the trailing stretch
    while (cardsLayout_->count() > 1) {
        QLayoutItem *item = cardsLayout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    if (candidates_.empty()) {
        auto *empty = new QLabel(
            "No Discord client detected yet. "
            "Use “Custom client binary…” below to point Waydrover at one.",
            this);
        empty->setWordWrap(true);
        cardsLayout_->insertWidget(0, empty);
        return;
    }
    for (const auto &cand : candidates_)
        addCandidateCard(cand);
}

void MainWindow::refreshDetection()
{
    std::vector<Candidate> manual;
    for (const auto &c : candidates_)
        if (c.source.startsWith("manual:"))
            manual.push_back(c);

    candidates_ = detectClients();
    for (const auto &m : manual) {
        bool present = false;
        for (const auto &c : candidates_)
            if (c.key() == m.key()) {
                present = true;
                break;
            }
        if (!present)
            candidates_.push_back(m);
    }
    rebuildCards();
}

void MainWindow::pickManualClient()
{
    const QString picked = QFileDialog::getOpenFileName(
        this, "Select Discord client binary",
        QFileInfo(cfg_.path).absolutePath());
    if (picked.isEmpty())
        return;
    QString error;
    auto cand = manualCandidate(picked, QString(), &error);
    if (!cand) {
        QMessageBox::warning(this, "Waydrover", error);
        return;
    }
    bool exists = false;
    for (auto &existing : candidates_) {
        if (existing.key() == cand->key()) {
            existing = *cand;
            exists = true;
            break;
        }
    }
    if (!exists)
        candidates_.push_back(*cand);
    refreshDetection();
    setStatus("Client added: " + cand->name);
}

bool MainWindow::installCandidates(const std::vector<Candidate> &selected)
{
    saveWidgetsToConfig();
    const InstallResult res = installTo(
        selected, QCoreApplication::applicationFilePath(), findShimPath(),
        cfg_.path);
    if (!res.error.isEmpty()) {
        QMessageBox::warning(this, "Waydrover", res.error);
        setStatus("Install failed: " + res.error);
        return false;
    }
    QStringList names;
    for (const auto &c : selected)
        names.append(c.name);
    QString msg = "Installed for: " + names.join(", ");
    if (!res.skippedFlatpak.isEmpty())
        msg += "  ·  skipped Flatpak: " + res.skippedFlatpak.join(", ");
    setStatus(msg);
    refreshDetection();
    updateDoctor();
    ensureWatchRunning();
    return true;
}

void MainWindow::launchClient(const Candidate &cand)
{
    if (!runningPidsFor(cand).isEmpty()) {
        stopPids(runningPidsFor(cand));
        setStatus("Restarting " + cand.name + " through Waydrover…");
        launchAfterStop(cand, 6);
        return;
    }
    launchNow(cand);
}

void MainWindow::launchAfterStop(const Candidate &cand, int attemptsLeft,
                                 bool escalated)
{
    const QList<int> pids = runningPidsFor(cand);
    if (!pids.isEmpty() && attemptsLeft > 0) {
        QTimer::singleShot(400, this,
                           [this, cand, attemptsLeft, escalated] {
                               launchAfterStop(cand, attemptsLeft - 1, escalated);
                           });
        return;
    }
    if (!pids.isEmpty() && !escalated) {
        // Old instance is taking too long to die (Phoenix shutdown can
        // exceed the poll window). Launching now would make the new
        // instance single-instance-hand-off to the non-preloaded old one
        // and exit immediately — kill it and poll again.
        for (int pid : pids)
            ::kill(pid, SIGKILL);
        setStatus("Forcing " + cand.name + " to quit, then relaunching…");
        launchAfterStop(cand, 10, true);
        return;
    }
    launchNow(cand);
}

void MainWindow::launchNow(const Candidate &cand)
{
    saveWidgetsToConfig();
    const LaunchPlan plan = buildLaunchPlan(cand, cfg_, QString(), {});
    if (!plan.error.isEmpty()) {
        QMessageBox::warning(this, "Waydrover", plan.error);
        return;
    }
    QString error;
    const int pid = launchCandidate(plan, &error);
    if (pid < 0) {
        QMessageBox::warning(this, "Waydrover", error);
        return;
    }
    setStatus("Launched " + cand.name + " through Waydrover (pid "
              + QString::number(pid) + "). Join a voice channel, then "
              "open Diagnostics && log for the “first datagram” line.");
    refreshLogView();
    QTimer::singleShot(1200, this, [this] { rebuildCards(); });
}

void MainWindow::loadConfigIntoWidgets()
{
    // Widget setters fire the auto-save connections; suppress them while
    // populating so opening the window never rewrites the config with
    // half-initialised widget values.
    loading_ = true;
    proxyCheck_->setChecked(!normalizeProxy(cfg_.proxy).isEmpty());
    proxyEdit_->setEnabled(proxyCheck_->isChecked());
    proxyEdit_->setText(cfg_.proxy);
    const int tIdx = triggerCombo_->findData(cfg_.trigger);
    if (tIdx >= 0)
        triggerCombo_->setCurrentIndex(tIdx);
    packetEdit_->setText(cfg_.packet);
    delaySpin_->setValue(cfg_.delayMs);
    logCheck_->setChecked(cfg_.log);
    loading_ = false;
}

Config MainWindow::configFromWidgets() const
{
    Config cfg = cfg_;
    cfg.proxy = proxyCheck_->isChecked() ? proxyEdit_->text().trimmed()
                                         : QString();
    cfg.trigger = triggerCombo_->currentData().toString();
    cfg.packet = packetEdit_->text().trimmed();
    cfg.delayMs = delaySpin_->value();
    cfg.log = logCheck_->isChecked();
    return cfg;
}

void MainWindow::saveWidgetsToConfig()
{
    if (loading_)
        return;
    cfg_ = configFromWidgets();
    QString error;
    if (!saveConfig(cfg_, &error))
        QMessageBox::warning(this, "Waydrover",
                             "Could not save settings: " + error);
}

void MainWindow::updateDoctor()
{
    const QString distro = osReleaseValue("PRETTY_NAME").isEmpty()
                               ? osReleaseValue("NAME")
                               : osReleaseValue("PRETTY_NAME");
    const QString shim = findShimPath();
    doctorLabel_->setText(
        QString("Distro: %1 · glibc %2 · shim: %3 %4\nConfig: %5")
            .arg(distro.isEmpty() ? "unknown" : distro,
                 glibcVersion(),
                 shim,
                 QFileInfo::exists(shim) ? "(found)" : "(MISSING — run make)",
                 cfg_.path));
}

void MainWindow::refreshLogView()
{
    const QString logPath =
        QFileInfo(cfg_.path).absolutePath() + "/waydrover.log";
    QFile file(logPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        logView_->setPlainText("(no waydrover.log yet — launch a client "
                               "through Waydrover and join a voice channel)");
        return;
    }
    const QStringList lines = QString::fromUtf8(file.readAll())
                                  .split(QLatin1Char('\n'));
    const int from = qMax(0, lines.size() - 200);
    logView_->setPlainText(lines.mid(from).join(QLatin1Char('\n')));
    logView_->verticalScrollBar()->setValue(
        logView_->verticalScrollBar()->maximum());
}

void MainWindow::setStatus(const QString &text)
{
    statusLabel_->setText(text);
}
