#pragma once

#include <QPair>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

namespace waydrover {

// ---------------------------------------------------------------------------
// Config (waydrover.ini, [drover] section — same format as the Windows fork)
// ---------------------------------------------------------------------------

struct Config {
    QString exe;      // manual client path (overrides detection)
    QString client;   // default client id
    QString proxy;    // passed as --proxy-server; empty/direct/none = direct
    QString trigger;  // "" (auto) | "74" | "first"
    QString packet;   // packed file replayed before the first datagram
    int delayMs = 50;
    bool log = true;
    QString path;     // file this config was loaded from / will save to
};

Config loadConfig(const QString &path);
bool saveConfig(const Config &cfg, QString *error = nullptr);
QString resolvedConfigPath(const QString &explicitPath = QString());
QString normalizeProxy(QString raw);

// ---------------------------------------------------------------------------
// Clients
// ---------------------------------------------------------------------------

struct Candidate {
    QString id;          // phoenix | discord | vesktop | custom-...
    QString name;
    QString binary;      // native binary path (empty for Flatpak)
    QString flatpakId;
    QString desktopPath; // .desktop file it came from (may be empty)
    QString desktopId;   // filename, e.g. vesktop.desktop
    QString icon;
    QString trigger = QStringLiteral("74");
    QString source;
    QStringList extraArgs;  // args that followed the binary in Exec=
    QString gateBinary;     // real exe /proc/self/exe will show (empty = binary);
                            // differs for launcher scripts like Sunbird, which
                            // exec the Phoenix binary after preloading their own .so

    bool isFlatpak() const { return !flatpakId.isEmpty(); }
    QString describePath() const;
    QString tierNote() const;
    QStringList launchTokens() const;  // argv prefix to launch natively
    QString key() const;               // dedupe/selection identity
};

QString classifyClient(const QStringList &texts);
std::optional<Candidate> candidateFromDesktop(const QString &path);
std::vector<Candidate> detectClients();
std::vector<Candidate> dedupeCandidates(std::vector<Candidate> candidates);

std::optional<Candidate> manualCandidate(const QString &pathValue,
                                         const QString &baseDir,
                                         QString *error = nullptr);

// Returns indices into candidates, or nullopt + error.
std::optional<std::vector<int>> parseSelection(const QString &text,
                                               const std::vector<Candidate> &candidates,
                                               QString *error = nullptr);

// ---------------------------------------------------------------------------
// Desktop entry rewriting (install/uninstall)
// ---------------------------------------------------------------------------

QString desktopQuote(const QString &arg);
QString desktopExecLine(const QStringList &tokens);
QString rewriteDesktopEntry(const QString &text, const QStringList &tokens);
QString templateDesktopEntry(const Candidate &cand, const QStringList &tokens);
QString installedDirPath();
QString appsDirPath();
void refreshDesktopDatabase(const QString &appsDir);

struct InstallResult {
    QStringList installed;
    QStringList skippedFlatpak;
    QString error;
};
InstallResult installTo(const std::vector<Candidate> &selected,
                        const QString &launcherBinary,
                        const QString &shimSource,
                        const QString &configSource);

// True if a desktop override is installed for this exact binary.
bool isInstalledForBinary(const QString &binaryPath);

struct UninstallResult {
    QStringList removed;
    QStringList restored;
    QString error;
};
UninstallResult uninstallFrom(const QStringList &onlyClientIds,
                              bool purge);

// ---------------------------------------------------------------------------
// Running
// ---------------------------------------------------------------------------

QString findShimPath();
QString preloadSafeShimPath(const QString &shim);
QList<int> runningPidsFor(const Candidate &cand);
bool stopPids(const QList<int> &pids);

struct LaunchPlan {
    QStringList argv;
    QProcessEnvironment env;
    QString error;
};
LaunchPlan buildLaunchPlan(const Candidate &cand, const Config &cfg,
                           const QString &triggerOverride,
                           const QStringList &passthrough);
// Launch without replacing this process (GUI). Returns child pid or -1.
int launchCandidate(const LaunchPlan &plan, QString *error = nullptr);
// Replace this process (CLI `run`). Only returns on failure.
bool execLaunchPlan(const LaunchPlan &plan, QString *error = nullptr);

// ---------------------------------------------------------------------------
// System info (Doctor view / diagnostics)
// ---------------------------------------------------------------------------

QString osReleaseValue(const QString &key);
QString glibcVersion();

} // namespace waydrover
