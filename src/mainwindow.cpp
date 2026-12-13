#include "mainwindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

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
    toggle->setStyleSheet("QToolButton { border: none; font-weight: 600; }");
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

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle("Waydrover");
    resize(720, 700);

    auto *central = new QWidget(this);
    auto *outer = new QVBoxLayout(central);
    outer->setContentsMargins(28, 22, 28, 18);
    outer->setSpacing(12);

    auto *inner = new QWidget(central);
    inner->setMaximumWidth(620);
    auto *layout = new QVBoxLayout(inner);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    outer->addWidget(inner, 0, Qt::AlignHCenter);

    auto *title = new QLabel("Waydrover", inner);
    title->setStyleSheet("font-size: 22px; font-weight: 600;");
    layout->addWidget(title);
    auto *subtitle = new QLabel(
        "Fix Discord voice / Go Live on networks that block it — "
        "per client, no root, nothing installed system-wide.", inner);
    subtitle->setWordWrap(true);
    subtitle->setStyleSheet("font-size: 13px;");
    layout->addWidget(subtitle);

    // Client picker ----------------------------------------------------------
    auto *clientBox = new QGroupBox("Your Discord client", inner);
    auto *clientLayout = new QVBoxLayout(clientBox);
    list_ = new QListWidget(clientBox);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setMinimumHeight(118);
    list_->setMaximumHeight(190);
    connect(list_, &QListWidget::currentRowChanged, this,
            [this](int) { updateSelectionUI(); });
    clientLayout->addWidget(list_);
    detailLabel_ = new QLabel(clientBox);
    detailLabel_->setWordWrap(true);
    detailLabel_->setStyleSheet("font-size: 12px;");
    clientLayout->addWidget(detailLabel_);
    auto *manualBtn = new QPushButton("Choose a different client binary…",
                                      clientBox);
    manualBtn->setFlat(true);
    connect(manualBtn, &QPushButton::clicked, this,
            [this] { pickManualClient(); });
    clientLayout->addWidget(manualBtn);
    layout->addWidget(clientBox);

    // Primary action -----------------------------------------------------------
    primaryBtn_ = new QPushButton("Launch Discord", inner);
    primaryBtn_->setObjectName("primaryButton");
    primaryBtn_->setMinimumHeight(46);
    primaryBtn_->setStyleSheet(
        "QPushButton#primaryButton { background: #5865F2; color: white;"
        " font-size: 15px; font-weight: 600; border: none; border-radius: 8px; }"
        "QPushButton#primaryButton:hover { background: #4752d8; }"
        "QPushButton#primaryButton:disabled { background: #6b7280; }");
    connect(primaryBtn_, &QPushButton::clicked, this, [this] {
        auto cand = selectedCandidate();
        if (!cand)
            return;
        saveWidgetsToConfig();
        if (!cand->isFlatpak() && !isInstalledForBinary(cand->binary)) {
            if (!installCandidates({*cand}))
                return; // install failed; error already shown
        }
        launchClient(*cand);
    });
    layout->addWidget(primaryBtn_);

    auto *secondaryRow = new QHBoxLayout();
    auto *installOthersBtn = new QPushButton("Install for other clients…", inner);
    auto *refreshBtn = new QPushButton("Refresh", inner);
    uninstallBtn_ = new QPushButton("Uninstall Waydrover for this client", inner);
    secondaryRow->addWidget(installOthersBtn);
    secondaryRow->addWidget(refreshBtn);
    secondaryRow->addWidget(uninstallBtn_);
    layout->addLayout(secondaryRow);
    connect(installOthersBtn, &QPushButton::clicked, this,
            [this] { showInstallDialog(); });
    connect(refreshBtn, &QPushButton::clicked, this, [this] {
        refreshDetection();
        updateDoctor();
        refreshLogView();
    });
    connect(uninstallBtn_, &QPushButton::clicked, this, [this] {
        auto cand = selectedCandidate();
        if (!cand)
            return;
        const UninstallResult res = uninstallFrom({cand->id}, false);
        setStatus("Removed Waydrover entries for " + cand->name + ".");
        (void)res;
        refreshDetection();
    });

    statusLabel_ = new QLabel(inner);
    statusLabel_->setWordWrap(true);
    layout->addWidget(statusLabel_);

    // Proxy (optional, off by default) ---------------------------------------
    auto *proxyBox = new QGroupBox("Use a proxy (optional)", inner);
    proxyBox->setCheckable(true);
    proxyBox->setChecked(false);
    auto *proxyLayout = new QVBoxLayout(proxyBox);
    proxyEdit_ = new QLineEdit(proxyBox);
    proxyEdit_->setPlaceholderText("socks5://127.0.0.1:1080");
    proxyEdit_->setEnabled(false);
    proxyLayout->addWidget(proxyEdit_);
    auto *proxyHint = new QLabel(
        "Most users don't need this — the voice fix works without a proxy. "
        "Only set this if Discord itself is unreachable without one.", proxyBox);
    proxyHint->setWordWrap(true);
    proxyHint->setStyleSheet("font-size: 12px;");
    proxyLayout->addWidget(proxyHint);
    connect(proxyBox, &QGroupBox::toggled, proxyEdit_,
            [this, proxyBox](bool on) {
                proxyEdit_->setEnabled(on);
                proxyBox->setChecked(on);
            });
    proxyCheck_ = proxyBox; // the checkable group box doubles as the toggle
    layout->addWidget(proxyBox);

    // Advanced (collapsed) -----------------------------------------------------
    advancedWidget_ = collapsibleSection(inner, &advancedToggle_, "Advanced settings");
    auto *advForm = new QFormLayout(advancedWidget_);
    triggerCombo_ = new QComboBox(advancedWidget_);
    triggerCombo_->addItem("Client default", "");
    triggerCombo_->addItem("74 — native clients (Phoenix/Electron)", "74");
    triggerCombo_->addItem("first — WebRTC clients (Vesktop…)", "first");
    advForm->addRow("UDP trigger", triggerCombo_);
    auto *packetRow = new QHBoxLayout();
    packetEdit_ = new QLineEdit(advancedWidget_);
    auto *packetBrowse = new QPushButton("Browse…", advancedWidget_);
    packetRow->addWidget(packetEdit_);
    packetRow->addWidget(packetBrowse);
    advForm->addRow("Packet file (optional)", packetRow);
    connect(packetBrowse, &QPushButton::clicked, this, [this] {
        const QString picked = QFileDialog::getOpenFileName(
            this, "Select packet file", QFileInfo(cfg_.path).absolutePath());
        if (!picked.isEmpty())
            packetEdit_->setText(picked);
    });
    delaySpin_ = new QSpinBox(advancedWidget_);
    delaySpin_->setRange(0, 10000);
    delaySpin_->setSuffix(" ms");
    advForm->addRow("Delay after injected bytes", delaySpin_);
    logCheck_ = new QCheckBox("Write waydrover.log", advancedWidget_);
    advForm->addRow("", logCheck_);
    layout->addWidget(advancedWidget_->parentWidget());

    auto *saveBtn = new QPushButton("Save settings", inner);
    connect(saveBtn, &QPushButton::clicked, this, [this] {
        saveWidgetsToConfig();
        setStatus("Settings saved to " + cfg_.path);
    });
    layout->addWidget(saveBtn);

    // Diagnostics (collapsed) --------------------------------------------------
    diagnosticsWidget_ = collapsibleSection(inner, &diagnosticsToggle_,
                                            "Diagnostics && log");
    auto *diagLayout = new QVBoxLayout(diagnosticsWidget_);
    doctorLabel_ = new QLabel(diagnosticsWidget_);
    doctorLabel_->setWordWrap(true);
    diagLayout->addWidget(doctorLabel_);
    logView_ = new QPlainTextEdit(diagnosticsWidget_);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(200);
    logView_->setMinimumHeight(110);
    diagLayout->addWidget(logView_);
    auto *logRefresh = new QPushButton("Refresh log", diagnosticsWidget_);
    diagLayout->addWidget(logRefresh);
    layout->addWidget(diagnosticsWidget_->parentWidget());
    connect(logRefresh, &QPushButton::clicked, this,
            [this] { refreshLogView(); });
    connect(diagnosticsToggle_, &QToolButton::toggled, this,
            [this](bool) { updateDoctor(); refreshLogView(); });

    setCentralWidget(central);

    cfg_ = loadConfig(resolvedConfigPath());
    loadConfigIntoWidgets();
    refreshDetection();
    updateDoctor();
    refreshLogView();
}

void MainWindow::addCandidateRow(const Candidate &cand)
{
    const bool installed = !cand.isFlatpak()
                           && isInstalledForBinary(cand.binary);
    auto *item = new QListWidgetItem(cand.name, list_);
    item->setToolTip(cand.describePath() + "\n" + cand.tierNote()
                     + (installed ? "\nWaydrover installed" : ""));
    if (installed)
        item->setText(cand.name + "  ·  installed");
    // store nothing else: row index == candidates_ index
}

std::optional<Candidate> MainWindow::selectedCandidate() const
{
    const int row = list_->currentRow();
    if (row < 0 || row >= static_cast<int>(candidates_.size()))
        return std::nullopt;
    return candidates_.at(static_cast<size_t>(row));
}

void MainWindow::updateSelectionUI()
{
    auto cand = selectedCandidate();
    if (!cand) {
        detailLabel_->setText("No Discord client detected yet. Use "
                              "“Choose a different client binary…” below "
                              "to point Waydrover at one.");
        primaryBtn_->setText("Choose a client to get started");
        primaryBtn_->setEnabled(false);
        uninstallBtn_->setEnabled(false);
        return;
    }
    detailLabel_->setText(cand->describePath());
    primaryBtn_->setEnabled(true);
    const bool installed = !cand->isFlatpak()
                           && isInstalledForBinary(cand->binary);
    primaryBtn_->setText(installed ? ("Launch " + cand->name)
                                   : ("Install && launch " + cand->name));
    uninstallBtn_->setEnabled(installed);
}

void MainWindow::refreshDetection()
{
    QString previousKey;
    if (auto current = selectedCandidate())
        previousKey = current->key();

    std::vector<Candidate> manual;
    for (const auto &c : candidates_)
        if (c.source.startsWith("manual:"))
            manual.push_back(c);

    candidates_ = detectClients();
    for (const auto &m : manual) {
        bool present = false;
        for (const auto &c : candidates_)
            if (c.key() == m.key()) { present = true; break; }
        if (!present)
            candidates_.push_back(m);
    }

    list_->clear();
    for (const auto &c : candidates_)
        addCandidateRow(c);

    int selectRow = -1;
    for (int i = 0; i < static_cast<int>(candidates_.size()); ++i) {
        if (candidates_[static_cast<size_t>(i)].key() == previousKey) {
            selectRow = i;
            break;
        }
    }
    if (selectRow < 0) {
        // prefer Phoenix, else the first detected client
        for (int i = 0; i < static_cast<int>(candidates_.size()); ++i) {
            if (candidates_[static_cast<size_t>(i)].id == "phoenix") {
                selectRow = i;
                break;
            }
        }
    }
    if (selectRow < 0 && !candidates_.empty())
        selectRow = 0;
    if (selectRow >= 0)
        list_->setCurrentRow(selectRow);
    updateSelectionUI();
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
    for (int i = 0; i < static_cast<int>(candidates_.size()); ++i) {
        if (candidates_[static_cast<size_t>(i)].key() == cand->key()) {
            list_->setCurrentRow(i);
            break;
        }
    }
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
    return true;
}

void MainWindow::showInstallDialog()
{
    if (candidates_.empty()) {
        QMessageBox::information(this, "Waydrover",
                                 "No clients detected. Use “Choose a "
                                 "different client binary…” first.");
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle("Install Waydrover for…");
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel("Tick the clients to install Waydrover "
                                 "for. Unticked clients stay untouched."));
    auto *picker = new QListWidget(&dialog);
    for (const auto &c : candidates_) {
        auto *item = new QListWidgetItem(c.name, picker);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
        item->setToolTip(c.describePath() + "\n" + c.tierNote());
    }
    layout->addWidget(picker);
    auto *buttons = new QHBoxLayout();
    auto *cancel = new QPushButton("Cancel", &dialog);
    auto *install = new QPushButton("Install for ticked clients", &dialog);
    install->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addWidget(install);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(install, &QPushButton::clicked, &dialog, &QDialog::accept);
    if (dialog.exec() != QDialog::Accepted)
        return;

    std::vector<Candidate> selected;
    for (int i = 0; i < picker->count(); ++i) {
        if (picker->item(i)->checkState() == Qt::Checked)
            selected.push_back(candidates_.at(static_cast<size_t>(i)));
    }
    if (selected.empty()) {
        setStatus("Nothing ticked — nothing installed.");
        return;
    }
    installCandidates(selected);
}

void MainWindow::launchClient(const Candidate &cand)
{
    const QList<int> pids = runningPidsFor(cand);
    if (!pids.isEmpty()) {
        const auto answer = QMessageBox::question(
            this, "Waydrover",
            cand.name + " is already running. Restart it through Waydrover?",
            QMessageBox::Yes | QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        stopPids(pids);
    }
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
              "check Diagnostics & log for the “first datagram” line.");
    refreshLogView();
}

void MainWindow::loadConfigIntoWidgets()
{
    proxyCheck_->setChecked(!normalizeProxy(cfg_.proxy).isEmpty());
    proxyEdit_->setEnabled(proxyCheck_->isChecked());
    proxyEdit_->setText(cfg_.proxy);
    const int tIdx = triggerCombo_->findData(cfg_.trigger);
    if (tIdx >= 0)
        triggerCombo_->setCurrentIndex(tIdx);
    packetEdit_->setText(cfg_.packet);
    delaySpin_->setValue(cfg_.delayMs);
    logCheck_->setChecked(cfg_.log);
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
