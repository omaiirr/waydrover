#pragma once

#include "app_core.h"

#include <QMainWindow>
#include <QPoint>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QToolButton;
class QVBoxLayout;
class QWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    void toggleMaximize();
    void updateMaxButton();
    void refreshDetection();
    void rebuildCards();
    void addCandidateCard(const waydrover::Candidate &cand);
    void loadConfigIntoWidgets();
    waydrover::Config configFromWidgets() const;
    void saveWidgetsToConfig();
    void updateDoctor();
    void refreshLogView();
    void setStatus(const QString &text);
    bool installCandidates(const std::vector<waydrover::Candidate> &selected);
    void launchClient(const waydrover::Candidate &cand);
    void launchAfterStop(const waydrover::Candidate &cand, int attemptsLeft,
                         bool escalated = false);
    void launchNow(const waydrover::Candidate &cand);
    void pickManualClient();

    std::vector<waydrover::Candidate> candidates_;
    waydrover::Config cfg_;
    bool loading_ = false; // true while populating widgets from cfg_

    QVBoxLayout *cardsLayout_ = nullptr;
    QWidget *titleBar_ = nullptr;
    QPushButton *maxBtn_ = nullptr;
    bool dragging_ = false;
    QPoint dragOffset_;
    QLabel *statusLabel_ = nullptr;
    QCheckBox *proxyCheck_ = nullptr;
    QLineEdit *proxyEdit_ = nullptr;
    QComboBox *triggerCombo_ = nullptr;
    QLineEdit *packetEdit_ = nullptr;
    QSpinBox *delaySpin_ = nullptr;
    QCheckBox *logCheck_ = nullptr;
    QToolButton *advancedToggle_ = nullptr;
    QToolButton *diagnosticsToggle_ = nullptr;
    QLabel *doctorLabel_ = nullptr;
    QPlainTextEdit *logView_ = nullptr;
};
