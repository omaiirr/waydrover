#pragma once

#include "app_core.h"

#include <QMainWindow>
#include <optional>
#include <vector>

class QListWidget;
class QGroupBox;
class QLineEdit;
class QComboBox;
class QSpinBox;
class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QToolButton;
class QWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

private:
    void refreshDetection();
    void loadConfigIntoWidgets();
    waydrover::Config configFromWidgets() const;
    void saveWidgetsToConfig();
    void updateDoctor();
    void refreshLogView();
    void setStatus(const QString &text);
    std::optional<waydrover::Candidate> selectedCandidate() const;
    void updateSelectionUI();
    void addCandidateRow(const waydrover::Candidate &cand);
    bool installCandidates(const std::vector<waydrover::Candidate> &selected);
    void launchClient(const waydrover::Candidate &cand);
    void showInstallDialog();
    void pickManualClient();

    std::vector<waydrover::Candidate> candidates_;
    waydrover::Config cfg_;

    QListWidget *list_ = nullptr;
    QLabel *detailLabel_ = nullptr;
    QLabel *doctorLabel_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QPushButton *primaryBtn_ = nullptr;
    QPushButton *uninstallBtn_ = nullptr;
    QGroupBox *proxyCheck_ = nullptr;
    QLineEdit *proxyEdit_ = nullptr;
    QComboBox *triggerCombo_ = nullptr;
    QLineEdit *packetEdit_ = nullptr;
    QSpinBox *delaySpin_ = nullptr;
    QCheckBox *logCheck_ = nullptr;
    QToolButton *advancedToggle_ = nullptr;
    QWidget *advancedWidget_ = nullptr;
    QToolButton *diagnosticsToggle_ = nullptr;
    QWidget *diagnosticsWidget_ = nullptr;
    QPlainTextEdit *logView_ = nullptr;
};
