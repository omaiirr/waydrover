#include "app_core.h"
#include "mainwindow.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

#include <csignal>
#include <cstring>
#include <iostream>
#include <signal.h>
#include <thread>
#include <unistd.h>

#ifndef WAYDROVER_VERSION
#define WAYDROVER_VERSION "0.2.0"
#endif

using namespace waydrover;

namespace {

void printUsage(std::ostream &out)
{
    out << "Waydrover — Drover's UDP voice trick for Discord on Linux\n\n"
        << "Usage:\n"
        << "  waydrover                       Open the GUI\n"
        << "  waydrover gui                   Open the GUI\n"
        << "  waydrover detect                List detected Discord clients\n"
        << "  waydrover run [options] [client]\n"
        << "      --exe PATH        Client binary path (skips detection)\n"
        << "      --client ID       Client id (phoenix, discord, vesktop...)\n"
        << "      --pick            Choose the binary with a file dialog\n"
        << "      --proxy URL       --proxy-server value (overrides config)\n"
        << "      --no-proxy        Direct mode (no proxy flag)\n"
        << "      --trigger 74|first  UDP trigger mode\n"
        << "      --restart         Stop an already-running instance first\n"
        << "      --config PATH     Config file (default: waydrover.ini)\n"
        << "      -- <args...>      Passed through to the client\n"
        << "  waydrover install [--clients a,b | --yes | --exe PATH]\n"
        << "                                  Install desktop entries for the\n"
        << "                                  selected clients (interactive\n"
        << "                                  multi-select by number/id)\n"
        << "  waydrover uninstall [--clients a,b] [--purge]\n"
        << "  waydrover repair               Re-apply launch entries a client's\n"
        << "                                  self-updater reverted to stock\n"
        << "  waydrover watch                Run the background self-repair\n"
        << "                                  watcher (auto-starts at login)\n"
        << "  waydrover version              Print the version\n";
}

bool isTty()
{
    return ::isatty(STDIN_FILENO) && ::isatty(STDOUT_FILENO);
}

QString promptLine(const QString &prompt)
{
    std::cout << prompt.toStdString() << std::flush;
    std::string line;
    if (!std::getline(std::cin, line))
        return {};
    return QString::fromStdString(line).trimmed();
}

std::optional<QString> guiPickFile()
{
    if (!qEnvironmentVariable("WAYDROVER_NO_GUI_PICKER").isEmpty())
        return std::nullopt;
    if (qEnvironmentVariable("DISPLAY").isEmpty()
        && qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty())
        return std::nullopt;
    struct Tool { QString exe; QStringList args; };
    const Tool tools[] = {
        {"zenity", {"--file-selection", "--title=Select Discord client binary"}},
        {"kdialog", {"--getopenfilename", QDir::homePath()}},
    };
    for (const Tool &tool : tools) {
        if (QStandardPaths::findExecutable(tool.exe).isEmpty())
            continue;
        QProcess proc;
        proc.start(tool.exe, tool.args);
        if (!proc.waitForFinished(300000) || proc.exitCode() != 0)
            return std::nullopt;
        const QString out = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        if (!out.isEmpty())
            return out.split(QLatin1Char('\n')).first().trimmed();
        return std::nullopt; // cancelled
    }
    return std::nullopt;
}

std::optional<QString> promptForPath()
{
    if (auto picked = guiPickFile())
        return picked;
    if (!isTty())
        return std::nullopt;
    const QString typed = promptLine("Enter the full path to the Discord client binary: ");
    if (typed.isEmpty())
        return std::nullopt;
    QString cleaned = typed;
    if (cleaned.startsWith(QLatin1Char('"')) && cleaned.endsWith(QLatin1Char('"')))
        cleaned = cleaned.mid(1, cleaned.size() - 2);
    return cleaned;
}

void printCandidates(const std::vector<Candidate> &candidates)
{
    for (size_t i = 0; i < candidates.size(); ++i) {
        const auto &c = candidates[i];
        std::cout << "  " << (i + 1) << ") " << c.name.toStdString()
                  << " [" << c.id.toStdString() << "] — "
                  << c.describePath().toStdString()
                  << " (" << c.tierNote().toStdString();
        if (!c.extraArgs.isEmpty())
            std::cout << ", args: " << c.extraArgs.join(" ").toStdString();
        std::cout << ")\n";
    }
}

std::optional<Candidate> promptSelectOne(const std::vector<Candidate> &candidates)
{
    std::cout << "Detected clients:\n";
    printCandidates(candidates);
    std::cout << "  0) Enter a client path manually\n";
    while (true) {
        const QString answer = promptLine("Select a client (number or id): ");
        if (answer.isEmpty())
            return std::nullopt;
        if (answer == "0" || answer == "manual") {
            auto picked = promptForPath();
            if (!picked)
                return std::nullopt;
            QString error;
            auto cand = manualCandidate(*picked, QString(), &error);
            if (!cand) {
                std::cerr << "error: " << error.toStdString() << "\n";
                return std::nullopt;
            }
            return cand;
        }
        QString error;
        auto chosen = parseSelection(answer, candidates, &error);
        if (!chosen) {
            std::cerr << "error: " << error.toStdString() << "\n";
            continue;
        }
        if (chosen->size() == 1)
            return candidates.at(chosen->front());
        std::cout << "Please pick exactly one.\n";
        printCandidates(candidates);
        std::cout << "  0) Enter a client path manually\n";
    }
}

std::optional<std::vector<Candidate>> promptSelectMany(
    const std::vector<Candidate> &candidates)
{
    std::cout << "Detected clients — select which to install for "
                 "(e.g. 1,3 or phoenix,vesktop; 'all' for everything, "
                 "Enter for none):\n";
    printCandidates(candidates);
    std::cout << "  0) Enter a client path manually\n";
    while (true) {
        const QString answer = promptLine("Select clients to install for: ");
        if (answer.isEmpty())
            return std::vector<Candidate>{};
        if (answer == "0" || answer == "manual") {
            auto picked = promptForPath();
            if (!picked)
                return std::vector<Candidate>{};
            QString error;
            auto cand = manualCandidate(*picked, QString(), &error);
            if (!cand) {
                std::cerr << "error: " << error.toStdString() << "\n";
                return std::vector<Candidate>{};
            }
            return std::vector<Candidate>{*cand};
        }
        QString error;
        auto chosen = parseSelection(answer, candidates, &error);
        if (!chosen) {
            std::cerr << "error: " << error.toStdString() << "\n";
            continue;
        }
        std::vector<Candidate> out;
        for (int idx : *chosen)
            out.push_back(candidates.at(static_cast<size_t>(idx)));
        return out;
    }
}

struct CliOptions {
    QString exe;
    QString client;
    QString config;
    QString proxy;
    bool noProxy = false;
    QString trigger;
    bool restart = false;
    bool pick = false;
    bool yes = false;
    bool purge = false;
    QString clients;
    QStringList passthrough;
};

bool parseOptions(const QStringList &args, CliOptions &opts,
                  QString *positionalClient, QString &error)
{
    for (int i = 0; i < args.size(); ++i) {
        const QString arg = args.at(i);
        auto needValue = [&](const QString &flag) -> QString {
            if (i + 1 >= args.size()) {
                error = "missing value for " + flag;
                return {};
            }
            return args.at(++i);
        };
        if (arg == "--") {
            for (++i; i < args.size(); ++i)
                opts.passthrough.append(args.at(i));
            break;
        } else if (arg == "--exe") opts.exe = needValue(arg);
        else if (arg == "--client" || arg == "-c") opts.client = needValue(arg);
        else if (arg == "--config") opts.config = needValue(arg);
        else if (arg == "--proxy") opts.proxy = needValue(arg);
        else if (arg == "--trigger") opts.trigger = needValue(arg);
        else if (arg == "--clients") opts.clients = needValue(arg);
        else if (arg == "--no-proxy") opts.noProxy = true;
        else if (arg == "--restart") opts.restart = true;
        else if (arg == "--pick") opts.pick = true;
        else if (arg == "--yes" || arg == "-y") opts.yes = true;
        else if (arg == "--purge") opts.purge = true;
        else if (arg.startsWith("--exe=")) opts.exe = arg.mid(6);
        else if (arg.startsWith("--client=")) opts.client = arg.mid(9);
        else if (arg.startsWith("--config=")) opts.config = arg.mid(9);
        else if (arg.startsWith("--proxy=")) opts.proxy = arg.mid(8);
        else if (arg.startsWith("--trigger=")) opts.trigger = arg.mid(10);
        else if (arg.startsWith("--clients=")) opts.clients = arg.mid(10);
        else if (arg.startsWith(QLatin1Char('-'))) {
            error = "unknown option: " + arg;
            return false;
        } else if (positionalClient->isEmpty()) {
            *positionalClient = arg;
        } else {
            error = "unexpected argument: " + arg;
            return false;
        }
        if (!error.isEmpty())
            return false;
    }
    return true;
}

Config loadCliConfig(const CliOptions &opts)
{
    return loadConfig(opts.config.isEmpty() ? resolvedConfigPath() : opts.config);
}

int cmdDetect()
{
    const auto candidates = detectClients();
    if (candidates.empty()) {
        std::cout << "No Discord client detected.\n"
                  << "You can still launch one by path:\n"
                  << "  waydrover run --exe /path/to/client-binary\n";
        return 1;
    }
    std::cout << "Detected Discord clients:\n";
    printCandidates(candidates);
    return 0;
}

int cmdRun(const QStringList &args)
{
    CliOptions opts;
    QString positional;
    QString error;
    if (!parseOptions(args, opts, &positional, error)) {
        std::cerr << "error: " << error.toStdString() << "\n";
        return 2;
    }
    if (opts.client.isEmpty() && !positional.isEmpty())
        opts.client = positional;

    Config cfg = loadCliConfig(opts);
    const QString cfgDir = QFileInfo(cfg.path).absolutePath();

    std::optional<Candidate> cand;
    auto fail = [&error](const QString &msg) {
        std::cerr << "error: " << msg.toStdString() << "\n";
        return 1;
    };
    if (!opts.exe.isEmpty()) {
        cand = manualCandidate(opts.exe, cfgDir, &error);
        if (!cand) return fail(error);
    } else if (opts.pick) {
        auto picked = promptForPath();
        if (!picked) return fail("no client selected.");
        cand = manualCandidate(*picked, QString(), &error);
        if (!cand) return fail(error);
    } else {
        const QString want = opts.client.isEmpty() ? cfg.client : opts.client;
        const QString cfgExe = want.isEmpty() ? cfg.exe : QString();
        if (!cfgExe.isEmpty()) {
            cand = manualCandidate(cfgExe, cfgDir, &error);
            if (!cand) return fail(error);
        } else {
            const auto candidates = detectClients();
            if (!want.isEmpty()) {
                for (const auto &c : candidates)
                    if (c.id == want || c.name.toLower() == want.toLower())
                        cand = c;
                if (!cand) {
                    std::cerr << "warning: client '" << want.toStdString()
                              << "' not detected; falling back to manual selection.\n";
                }
            }
            if (!cand) {
                if (candidates.size() == 1 && want.isEmpty()) {
                    cand = candidates.front();
                } else if (candidates.size() > 1) {
                    if (isTty()) {
                        cand = promptSelectOne(candidates);
                        if (!cand) return fail("no client selected.");
                    } else {
                        std::cerr << "error: multiple clients detected; choose one:\n";
                        for (const auto &c : candidates)
                            std::cerr << "  " << c.id.toStdString()
                                      << ": " << c.describePath().toStdString() << "\n";
                        std::cerr << "  waydrover run --client <id>   (or --exe PATH)\n";
                        return 1;
                    }
                } else if (isTty()) {
                    auto picked = promptForPath();
                    if (!picked) return fail("no client selected.");
                    cand = manualCandidate(*picked, QString(), &error);
                    if (!cand) return fail(error);
                } else {
                    return fail("no Discord client detected.\n"
                                "Pass the binary path explicitly, e.g.:\n"
                                "  waydrover run --exe /path/to/client-binary");
                }
            }
        }
    }

    const QList<int> pids = runningPidsFor(*cand);
    if (!pids.isEmpty()) {
        if (opts.restart) {
            std::cerr << "waydrover: stopping running " << cand->name.toStdString()
                      << "...\n";
            stopPids(pids);
            for (int waited = 0; waited < 25 && !runningPidsFor(*cand).isEmpty();
                 ++waited)
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            stopPids(runningPidsFor(*cand));
            for (int pid : runningPidsFor(*cand))
                ::kill(pid, SIGKILL);
        } else {
            std::cerr << "error: " << cand->name.toStdString()
                      << " is already running (pids";
            for (int pid : pids) std::cerr << " " << pid;
            std::cerr << ").\nWaydrover must launch the client itself "
                         "(LD_PRELOAD cannot be applied to a running process). "
                         "Quit it first, or re-run with --restart.\n";
            return 1;
        }
    }

    if (!opts.proxy.isEmpty())
        cfg.proxy = opts.proxy;
    if (opts.noProxy)
        cfg.proxy.clear();
    const LaunchPlan plan = buildLaunchPlan(*cand, cfg, opts.trigger, opts.passthrough);
    if (!plan.error.isEmpty())
        return fail(plan.error);

    // Heal a desktop override a client's self-updater reverted since the
    // last launch, so this menu click still routes through Waydrover.
    repairInstalls();

    std::cerr << "waydrover: launching " << cand->name.toStdString() << " ("
              << cand->describePath().toStdString() << ", trigger="
              << plan.env.value("WAYDROVER_TRIGGER").toStdString() << ")\n";
    QString execError;
    const int rc = runLaunchPlanAndWait(plan, &execError);
    if (rc < 0) {
        std::cerr << "error: cannot execute " << plan.argv.first().toStdString()
                  << ": " << execError.toStdString() << "\n";
        return 127;
    }
    // Sunbird's installer rewrites its stock .desktop during startup (when
    // its launcher CRC changes), which would silently drop us from the menu
    // on the next launch. The client has now exited, so put our override
    // back — that makes close-and-reopen keep working.
    repairInstalls();
    return rc;
}

int cmdInstall(const QStringList &args)
{
    CliOptions opts;
    QString positional;
    QString error;
    if (!parseOptions(args, opts, &positional, error)) {
        std::cerr << "error: " << error.toStdString() << "\n";
        return 2;
    }
    Config cfg = loadCliConfig(opts);
    const QString cfgDir = QFileInfo(cfg.path).absolutePath();

    std::vector<Candidate> selected;
    if (!opts.exe.isEmpty()) {
        auto cand = manualCandidate(opts.exe, cfgDir, &error);
        if (!cand) {
            std::cerr << "error: " << error.toStdString() << "\n";
            return 1;
        }
        selected = {*cand};
    } else if (!cfg.exe.isEmpty() && opts.clients.isEmpty()) {
        auto cand = manualCandidate(cfg.exe, cfgDir, &error);
        if (cand)
            selected = {*cand};
    }
    if (selected.empty()) {
        const auto candidates = detectClients();
        if (!opts.clients.isEmpty()) {
            if (candidates.empty()) {
                std::cerr << "error: no clients detected; pass --exe PATH.\n";
                return 1;
            }
            auto chosen = parseSelection(opts.clients, candidates, &error);
            if (!chosen) {
                std::cerr << "error: " << error.toStdString() << "\n";
                return 1;
            }
            for (int idx : *chosen)
                selected.push_back(candidates.at(static_cast<size_t>(idx)));
        } else if (candidates.empty()) {
            if (isTty()) {
                auto picked = promptForPath();
                if (picked) {
                    auto cand = manualCandidate(*picked, QString(), &error);
                    if (!cand) {
                        std::cerr << "error: " << error.toStdString() << "\n";
                        return 1;
                    }
                    selected = {*cand};
                }
            }
            if (selected.empty()) {
                std::cerr << "error: no Discord client detected.\n"
                          << "Pass the binary path explicitly, e.g.:\n"
                          << "  waydrover install --exe /path/to/client-binary\n";
                return 1;
            }
        } else if (opts.yes) {
            selected = candidates;
        } else if (isTty()) {
            auto chosen = promptSelectMany(candidates);
            if (!chosen)
                return 0;
            selected = *chosen;
        } else {
            std::cerr << "error: multiple clients detected and stdin is not a TTY.\n"
                      << "Choose a subset with --clients phoenix,vesktop "
                         "(or --yes for all).\n";
            return 1;
        }
    }
    if (selected.empty()) {
        std::cout << "Nothing selected — nothing installed.\n";
        return 0;
    }

    const InstallResult res = installTo(
        selected, QCoreApplication::applicationFilePath(), findShimPath(), cfg.path);
    if (!res.error.isEmpty()) {
        std::cerr << "error: " << res.error.toStdString() << "\n";
        return 1;
    }
    for (const QString &name : res.installed)
        std::cout << "installed: " << name.toStdString() << "\n";
    for (const QString &name : res.skippedFlatpak)
        std::cout << "warning: skipped Flatpak client " << name.toStdString()
                  << " (sandbox blocks LD_PRELOAD)\n";
    std::cout << "Launch the client(s) from your app menu as usual — they now "
                 "start through Waydrover.\nConfig: "
              << (installedDirPath() + "/waydrover.ini").toStdString() << "\n";
    ensureWatchRunning();
    return 0;
}

int cmdRepair()
{
    const int n = repairInstalls();
    if (n > 0)
        std::cout << "re-applied Waydrover launch entries for " << n
                  << " client(s).\n";
    else
        std::cout << "nothing to repair (no drift, or nothing installed).\n";
    return 0;
}

volatile sig_atomic_t g_watchStop = 0;

void watchSignalHandler(int)
{
    g_watchStop = 1;
}

// Background self-repair daemon: starts at login (waydrover-watch.desktop)
// and polls cheaply; whenever a client updater rewrites its desktop or
// autostart entry back to stock, repairInstalls() puts our override back
// within about a second so the next menu click / reboot still works.
int cmdWatch()
{
    const QString instDir = installedDirPath();
    if (!QFileInfo::exists(instDir + "/waydrover")
        || !QFileInfo::exists(instDir + "/drover.so"))
        return 0;
    QDir().mkpath(instDir);
    QLockFile lock(instDir + "/watch.lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return 0; // another watcher is already running

    struct sigaction sa;
    struct sigaction oldTerm, oldInt, oldHup;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = watchSignalHandler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, &oldTerm);
    sigaction(SIGINT, &sa, &oldInt);
    sigaction(SIGHUP, &sa, &oldHup);
    g_watchStop = 0;

    repairInstalls();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, [] {
        if (g_watchStop != 0
            || !QFileInfo::exists(installedDirPath() + "/installed.json")) {
            QCoreApplication::quit();
            return;
        }
        repairInstalls();
    });
    timer.start(1000);
    return QCoreApplication::exec();
}

int cmdVersion()
{
    std::cout << "waydrover " << WAYDROVER_VERSION << "\n";
    return 0;
}

int cmdUninstall(const QStringList &args)
{
    CliOptions opts;
    QString positional;
    QString error;
    if (!parseOptions(args, opts, &positional, error)) {
        std::cerr << "error: " << error.toStdString() << "\n";
        return 2;
    }
    QStringList ids;
    if (!opts.clients.isEmpty())
        ids = opts.clients.split(QLatin1Char(','), Qt::SkipEmptyParts);
    const UninstallResult res = uninstallFrom(ids, opts.purge);
    if (!res.error.isEmpty()) {
        std::cerr << "error: " << res.error.toStdString() << "\n";
        return 1;
    }
    for (const QString &name : res.removed)
        std::cout << "removed: " << name.toStdString() << "\n";
    for (const QString &name : res.restored)
        std::cout << "restored: " << name.toStdString() << "\n";
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    QStringList args;
    for (int i = 1; i < argc; ++i)
        args.append(QString::fromLocal8Bit(argv[i]));

    const bool guiMode = args.isEmpty() || args.first() == "gui"
                         || args.first() == "--gui";
    if (guiMode) {
        QApplication app(argc, argv);
        QApplication::setStyle("Fusion");
        QApplication::setApplicationName("Waydrover");
        QApplication::setOrganizationName("Waydrover");
        // Wayland app_id -> taskbar/alt-tab identify us via waydrover.desktop
        // + the hicolor icons; the embedded icon covers the window icon
        // (titlebar/alt-tab) regardless of theme installation state.
        QApplication::setDesktopFileName(QStringLiteral("waydrover"));
        QApplication::setWindowIcon(QIcon(QStringLiteral(":/waydrover.png")));
        MainWindow window;
        window.show();
        ensureWatchRunning();
        return app.exec();
    }

    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("Waydrover");
    QCoreApplication::setApplicationVersion(QStringLiteral(WAYDROVER_VERSION));

    const QString command = args.first();
    const QStringList rest = args.mid(1);
    if (command == "--help" || command == "-h" || command == "help") {
        printUsage(std::cout);
        return 0;
    }
    if (command == "version" || command == "--version" || command == "-V")
        return cmdVersion();
    if (command == "detect")
        return cmdDetect();
    if (command == "run")
        return cmdRun(rest);
    if (command == "install")
        return cmdInstall(rest);
    if (command == "uninstall")
        return cmdUninstall(rest);
    if (command == "repair")
        return cmdRepair();
    if (command == "watch" || command == "daemon")
        return cmdWatch();
    if (command.startsWith(QLatin1Char('-'))
        || classifyClient({command}).isEmpty() == false) {
        // bare `waydrover --exe ...` / `waydrover vesktop` mean `run`
        return cmdRun(args);
    }
    std::cerr << "error: unknown command: " << command.toStdString() << "\n\n";
    printUsage(std::cerr);
    return 2;
}
