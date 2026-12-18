#include "app_core.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>

#include <gnu/libc-version.h>
#include <signal.h>
#include <spawn.h>
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <csignal>
#include <cstring>
#include <thread>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace waydrover {
namespace {

struct Spec {
    QString id;
    QString display;
    QStringList binaryNames;
    QStringList knownPaths;
    QString trigger;
};

const std::vector<Spec> &specs()
{
    static const std::vector<Spec> s = {
        {"phoenix", "Discord Phoenix",
         {"discord-phoenix", "DiscordPhoenix", "discordphoenix"},
         {"~/.local/opt/discord-phoenix/bin/discord-phoenix",
          "~/.local/opt/DiscordPhoenix/DiscordPhoenix",
          "~/.local/share/DiscordPhoenix/app/DiscordPhoenix",
          "/opt/discord-phoenix/bin/discord-phoenix",
          "/opt/DiscordPhoenix/DiscordPhoenix"},
         "74"},
        {"phoenix-sunbird", "Discord Phoenix via Sunbird",
         {},
         {"~/.local/share/sunbird/sunbird"},
         "74"},
        {"discord-canary", "Discord Canary",
         {"discord-canary", "DiscordCanary"},
         {"/usr/share/discord-canary/DiscordCanary",
          "/opt/DiscordCanary/DiscordCanary"},
         "74"},
        {"discord-ptb", "Discord PTB",
         {"discord-ptb", "DiscordPTB"},
         {"/usr/share/discord-ptb/DiscordPTB", "/opt/DiscordPTB/DiscordPTB"},
         "74"},
        {"discord", "Discord",
         {"discord", "Discord"},
         {"/usr/share/discord/Discord", "/opt/Discord/Discord",
          "~/.local/share/discord/app-*/Discord"},
         "74"},
        {"vesktop", "Vesktop",
         {"vesktop", "Vesktop"},
         {"/opt/vesktop/vesktop", "~/.local/opt/vesktop/vesktop",
          "/usr/bin/vesktop"},
         "first"},
        {"equibop", "Equibop",
         {"equibop", "Equibop"},
         {"/opt/equibop/equibop", "/usr/bin/equibop"},
         "first"},
        {"legcord", "LegCord",
         {"legcord", "LegCord"},
         {"/usr/bin/legcord"},
         "first"},
        {"goofcord", "GoofCord",
         {"goofcord", "GoofCord"},
         {"/usr/bin/goofcord"},
         "first"},
        {"dorion", "Dorion",
         {"dorion", "Dorion"},
         {"/usr/bin/dorion", "/opt/dorion/dorion"},
         "first"},
    };
    return s;
}

QString defaultTriggerForId(const QString &cid)
{
    for (const auto &s : specs())
        if (s.id == cid)
            return s.trigger;
    return QStringLiteral("74");
}

QString slugify(QString text)
{
    text = text.toLower();
    QString out;
    bool lastDash = true; // suppress leading dash
    for (QChar c : text) {
        if (c.isLetterOrNumber()) {
            out += c;
            lastDash = false;
        } else if (!lastDash) {
            out += QLatin1Char('-');
            lastDash = true;
        }
    }
    while (out.endsWith(QLatin1Char('-')))
        out.chop(1);
    return out.isEmpty() ? QStringLiteral("client") : out;
}

QString expandPath(const QString &value, const QString &baseDir = QString())
{
    QString p = value.trimmed();
    if (p.startsWith(QLatin1String("~/")))
        p = QDir::homePath() + p.mid(1);
    else if (p == QLatin1String("~"))
        p = QDir::homePath();
    p = QDir::fromNativeSeparators(p);
    if (!p.isEmpty() && !QFileInfo(p).isAbsolute() && !baseDir.isEmpty())
        p = QDir(baseDir).filePath(p);
    return QDir::cleanPath(p);
}

std::vector<QString> globPath(const QString &pattern)
{
    const QString expanded = expandPath(pattern);
    const QStringList parts = expanded.split(QLatin1Char('/'));
    std::vector<QString> current;
    int start = 0;
    if (expanded.startsWith(QLatin1Char('/'))) {
        current.push_back(QStringLiteral("/"));
    } else {
        current.push_back(QStringLiteral("."));
        start = 0;
    }
    for (int i = start; i < parts.size(); ++i) {
        const QString segment = parts[i];
        if (segment.isEmpty())
            continue;
        std::vector<QString> next;
        for (const QString &dir : current) {
            if (segment.contains(QLatin1Char('*'))
                || segment.contains(QLatin1Char('?'))
                || segment.contains(QLatin1Char('['))) {
                const QFileInfoList entries = QDir(dir).entryInfoList(
                    {segment}, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
                for (const QFileInfo &info : entries)
                    next.push_back(info.filePath());
            } else {
                next.push_back(QDir(dir).filePath(segment));
            }
        }
        current = std::move(next);
        if (current.empty())
            break;
    }
    std::vector<QString> files;
    for (const QString &p : current) {
        const QFileInfo info(p);
        if (info.isFile())
            files.push_back(info.filePath());
    }
    std::sort(files.begin(), files.end());
    return files;
}

QStringList desktopDirs()
{
    QStringList dirs;
    auto add = [&dirs](const QString &d) {
        if (!d.isEmpty() && !dirs.contains(d))
            dirs.append(d);
    };
    const QString xdgHome = qEnvironmentVariable("XDG_DATA_HOME");
    if (!xdgHome.isEmpty())
        add(xdgHome + "/applications");
    add(QDir::homePath() + "/.local/share/applications");
    const QString xdgDirs = qEnvironmentVariable("XDG_DATA_DIRS");
    for (const QString &part : xdgDirs.split(QLatin1Char(':'), Qt::SkipEmptyParts))
        add(part + "/applications");
    add("/usr/local/share/applications");
    add("/usr/share/applications");
    add(QDir::homePath() + "/.local/share/flatpak/exports/share/applications");
    add("/var/lib/flatpak/exports/share/applications");
    return dirs;
}

QString canonicalOrSelf(const QString &path)
{
    const QFileInfo info(path);
    const QString canon = info.canonicalFilePath();
    return canon.isEmpty() ? QDir::cleanPath(path) : canon;
}

void tokenizeDesktopExec(const QString &value, QStringList &tokens)
{
    tokens.clear();
    QString current;
    bool inToken = false;
    QChar quote;
    for (int i = 0; i < value.size(); ++i) {
        const QChar c = value[i];
        if (!quote.isNull()) {
            if (c == quote) {
                quote = QChar();
            } else if (c == QLatin1Char('\\') && quote == QLatin1Char('"')
                       && i + 1 < value.size()) {
                current += value[++i];
                inToken = true;
            } else {
                current += c;
                inToken = true;
            }
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            inToken = true;
        } else if (c == QLatin1Char('\\') && i + 1 < value.size()) {
            current += value[++i];
            inToken = true;
        } else if (c.isSpace()) {
            if (inToken || !current.isEmpty()) {
                tokens.append(current);
                current.clear();
                inToken = false;
            }
        } else {
            current += c;
            inToken = true;
        }
    }
    if (inToken || !current.isEmpty())
        tokens.append(current);
    static const QSet<QString> fieldCodes = {
        "%f", "%F", "%u", "%U", "%d", "%D", "%n", "%N", "%i", "%c", "%k", "%v", "%m"};
    tokens.removeAll(QStringLiteral(""));
    QStringList filtered;
    for (const QString &t : tokens)
        if (!fieldCodes.contains(t))
            filtered.append(t);
    tokens = filtered;
}

QMap<QString, QString> parseDesktopMeta(const QString &path)
{
    QMap<QString, QString> data;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return data;
    QTextStream in(&file);
    bool inEntry = false;
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.startsWith(QLatin1Char('['))) {
            inEntry = line == QLatin1String("[Desktop Entry]");
            continue;
        }
        if (!inEntry || line.startsWith(QLatin1Char('#')))
            continue;
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq >= 0)
            data[line.left(eq).trimmed()] = line.mid(eq + 1).trimmed();
    }
    return data;
}

void mergeDesktopMetadata(Candidate &keep, const Candidate &drop)
{
    if (keep.desktopPath.isEmpty() && !drop.desktopPath.isEmpty()) {
        keep.desktopPath = drop.desktopPath;
        keep.desktopId = drop.desktopId;
    }
    if (keep.icon.isEmpty())
        keep.icon = drop.icon;
    if (keep.extraArgs.isEmpty())
        keep.extraArgs = drop.extraArgs;
    if (keep.gateBinary.isEmpty())
        keep.gateBinary = drop.gateBinary;
    if (drop.flatpakId.isEmpty() && !keep.flatpakId.isEmpty()) {
        // keep is native; nothing to do
    }
}

QString readTextFile(const QString &path, bool *ok = nullptr)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (ok) *ok = false;
        return {};
    }
    if (ok) *ok = true;
    return QString::fromUtf8(file.readAll());
}

bool writeTextFile(const QString &path, const QString &text, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    file.write(text.toUtf8());
    return true;
}

// Sunbird-style launchers are shell scripts that preload their own .so and
// then exec the real Phoenix binary, so /proc/self/exe of the running client
// is the Phoenix binary, not the script. Find that binary: first from the
// script's own discord='...' assignment, then from well-known Phoenix paths.
void resolveGateBinary(Candidate &cand)
{
    if (!cand.gateBinary.isEmpty() || cand.binary.isEmpty()
        || cand.isFlatpak())
        return;
    const bool isSunbird =
        cand.id == QStringLiteral("phoenix-sunbird")
        || QFileInfo(cand.binary).fileName().compare(
               QStringLiteral("sunbird"), Qt::CaseInsensitive) == 0;
    if (!isSunbird)
        return;
    const QString text = readTextFile(cand.binary);
    if (text.startsWith(QLatin1String("#!"))) {
        static const QRegularExpression re(
            QStringLiteral("discord\\s*=\\s*(?:'([^']+)'|\"([^\"]+)\"|([^\\s;]+))"));
        const QRegularExpressionMatch m = re.match(text);
        if (m.hasMatch()) {
            const QString hit = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
            const QString path = expandPath(hit.isEmpty() ? m.captured(3) : hit);
            if (!path.isEmpty() && QFileInfo::exists(path)) {
                cand.gateBinary = path;
                return;
            }
        }
    }
    for (const Spec &spec : specs()) {
        if (spec.id != QStringLiteral("phoenix"))
            continue;
        for (const QString &pattern : spec.knownPaths)
            for (const QString &hit : globPath(pattern))
                if (QFileInfo(hit).isExecutable()) {
                    cand.gateBinary = hit;
                    return;
                }
    }
}

QJsonObject loadManifest(const QString &instDir)
{
    bool ok = false;
    const QString text = readTextFile(instDir + "/installed.json", &ok);
    if (!ok)
        return QJsonObject{{"desktop_files", QJsonArray{}}};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    if (doc.isObject())
        return doc.object();
    return QJsonObject{{"desktop_files", QJsonArray{}}};
}

bool saveManifest(const QString &instDir, const QJsonObject &manifest)
{
    QString error;
    return writeTextFile(instDir + "/installed.json",
                         QString::fromUtf8(
                             QJsonDocument(manifest).toJson(QJsonDocument::Indented)),
                         &error);
}

} // namespace

// ---------------------------------------------------------------------------
// Candidate
// ---------------------------------------------------------------------------

QString Candidate::describePath() const
{
    if (isFlatpak())
        return "flatpak:" + flatpakId;
    return binary;
}

QString Candidate::tierNote() const
{
    if (isFlatpak())
        return "flatpak (unsupported: sandbox blocks LD_PRELOAD)";
    return "trigger=" + trigger;
}

QStringList Candidate::launchTokens() const
{
    if (isFlatpak())
        return {"flatpak", "run", flatpakId};
    return {binary};
}

QString Candidate::key() const
{
    const QString target = isFlatpak() ? flatpakId : canonicalOrSelf(binary);
    return id + "|" + target;
}

// ---------------------------------------------------------------------------
// Classification / detection
// ---------------------------------------------------------------------------

QString classifyClient(const QStringList &texts)
{
    static const QVector<QPair<QStringList, QString>> rules = {
        {{"sunbird"}, "phoenix-sunbird"},
        {{"phoenix", "libdiscord"}, "phoenix"},
        {{"canary"}, "discord-canary"},
        {{"ptb"}, "discord-ptb"},
        {{"vesktop", "vencord"}, "vesktop"},
        {{"equibop", "equicord"}, "equibop"},
        {{"legcord"}, "legcord"},
        {{"goofcord"}, "goofcord"},
        {{"dorion"}, "dorion"},
        {{"discord", "discrd"}, "discord"},
    };
    const QString hay = texts.join(QLatin1Char(' ')).toLower();
    for (const auto &rule : rules)
        for (const QString &needle : rule.first)
            if (hay.contains(needle))
                return rule.second;
    return {};
}

std::optional<Candidate> candidateFromDesktop(const QString &path)
{
    const QMap<QString, QString> meta = parseDesktopMeta(path);
    if (meta.value("Hidden").toLower() == "true")
        return std::nullopt;
    if (meta.value("NoDisplay").toLower() == "true")
        // Handler-only entries (e.g. com.discord.libdiscord.desktop, the
        // discord:// scheme handler) are never the menu entry the user
        // clicks. Letting one win detection writes install overrides to
        // an invisible file while the visible entry stays untouched.
        return std::nullopt;
    const QString execValue = meta.value("Exec");
    const QString name = meta.value("Name").isEmpty()
                             ? QFileInfo(path).completeBaseName()
                             : meta.value("Name");

    QStringList tokens;
    QString flatpakId;
    tokenizeDesktopExec(execValue, tokens);
    // strip leading env assignments
    while (!tokens.isEmpty() && tokens.first() == "env") {
        tokens.removeFirst();
        while (!tokens.isEmpty() && tokens.first().contains(QLatin1Char('='))
               && !tokens.first().startsWith(QLatin1Char('/')))
            tokens.removeFirst();
    }
    if (tokens.size() >= 3 && tokens.at(0) == "flatpak" && tokens.at(1) == "run") {
        int idx = 2;
        while (idx < tokens.size() && tokens.at(idx).startsWith(QLatin1Char('-')))
            ++idx;
        if (idx < tokens.size())
            flatpakId = tokens.at(idx);
    }
    if (tokens.contains("--no-runtime"))
        return std::nullopt; // Sunbird gate-only entry: launches no client

    const QString cid = classifyClient({QFileInfo(path).fileName(), name, execValue});
    if (cid.isEmpty())
        return std::nullopt;

    Candidate cand;
    cand.id = cid;
    cand.name = name;
    cand.desktopPath = path;
    cand.desktopId = QFileInfo(path).fileName();
    cand.icon = meta.value("Icon");
    cand.trigger = defaultTriggerForId(cid);
    cand.source = "desktop:" + path;

    if (!flatpakId.isEmpty()) {
        cand.flatpakId = flatpakId;
        return cand;
    }
    if (tokens.isEmpty())
        return std::nullopt;

    // Our own installed override: Exec=<waydrover> run --exe <binary> ...
    if (QFileInfo(tokens.at(0)).fileName() == "waydrover" && tokens.contains("--exe")) {
        const int idx = tokens.indexOf("--exe") + 1;
        if (idx >= tokens.size())
            return std::nullopt;
        cand.binary = expandPath(tokens.at(idx));
        const int tIdx = tokens.indexOf("--trigger");
        if (tIdx >= 0 && tIdx + 1 < tokens.size()
            && (tokens.at(tIdx + 1) == "74" || tokens.at(tIdx + 1) == "first"))
            cand.trigger = tokens.at(tIdx + 1);
        // Passthrough args we installed after "--" (field codes were
        // already stripped by the tokenizer) are the client's extraArgs.
        const int dashIdx = tokens.indexOf(QStringLiteral("--"));
        if (dashIdx >= 0 && dashIdx + 1 < tokens.size())
            cand.extraArgs = tokens.mid(dashIdx + 1);
        if (!QFileInfo::exists(cand.binary))
            return std::nullopt;
        return cand;
    }

    const QString token0 = tokens.at(0);
    QString binary = expandPath(token0);
    if (!token0.contains(QLatin1Char('/'))) {
        const QString found = QStandardPaths::findExecutable(token0);
        if (found.isEmpty())
            return std::nullopt;
        binary = found;
    } else if (!QFileInfo::exists(binary)) {
        return std::nullopt;
    }
    cand.binary = binary;
    cand.extraArgs = tokens.mid(1);
    return cand;
}

std::vector<Candidate> dedupeCandidates(std::vector<Candidate> candidates)
{
    // Wrapper scripts that exec another candidate's binary (e.g.
    // /usr/bin/vesktop -> /opt/vesktop/vesktop): keep the real binary.
    for (auto it = candidates.begin(); it != candidates.end();) {
        bool drop = false;
        if (!it->binary.isEmpty() && it->flatpakId.isEmpty()) {
            const QFileInfo info(it->binary);
            if (info.isFile() && info.size() <= 16384) {
                const QString text = readTextFile(it->binary);
                if (text.startsWith("#!")) {
                    for (auto &other : candidates) {
                        if (&other == &*it || other.id != it->id
                            || other.binary.isEmpty())
                            continue;
                        if (text.contains(other.binary)) {
                            mergeDesktopMetadata(other, *it);
                            drop = true;
                            break;
                        }
                    }
                }
            }
        }
        if (drop)
            it = candidates.erase(it);
        else
            ++it;
    }
    // Sunbird launcher entries stay separate candidates (phoenix-sunbird):
    // launching through Sunbird preloads libphoenix.so, launching the raw
    // binary does not. The user picks per entry at install time.
    return candidates;
}

std::vector<Candidate> detectClients()
{
    std::map<QString, Candidate> found;
    auto add = [&found](const Candidate &cand) {
        const QString k = cand.key();
        auto it = found.find(k);
        if (it == found.end()) {
            found.emplace(k, cand);
            return;
        }
        mergeDesktopMetadata(it->second, cand);
        if (it->second.flatpakId.isEmpty() && !cand.flatpakId.isEmpty()) {
            it->second.flatpakId = cand.flatpakId;
            it->second.binary.clear();
        }
    };

    for (const QString &dir : desktopDirs()) {
        const QFileInfoList entries =
            QDir(dir).entryInfoList({"*.desktop"}, QDir::Files);
        for (const QFileInfo &info : entries)
            if (auto cand = candidateFromDesktop(info.filePath()))
                add(*cand);
    }

    for (const Spec &spec : specs()) {
        for (const QString &bname : spec.binaryNames) {
            const QString hit = QStandardPaths::findExecutable(bname);
            if (!hit.isEmpty())
                add(Candidate{spec.id, spec.display, hit, {}, {}, {}, {},
                              spec.trigger, "path:" + hit, {}});
        }
        for (const QString &pattern : spec.knownPaths) {
            for (const QString &hit : globPath(pattern)) {
                if (QFileInfo(hit).isExecutable())
                    add(Candidate{spec.id, spec.display, hit, {}, {}, {}, {},
                                  spec.trigger, "known:" + hit, {}});
            }
        }
    }

    QVector<Candidate> all;
    for (auto &[k, v] : found)
        all.append(v);
    std::vector<Candidate> deduped = dedupeCandidates(
        std::vector<Candidate>(all.begin(), all.end()));
    for (auto &cand : deduped)
        resolveGateBinary(cand);

    const auto orderOf = [](const QString &cid) {
        const auto &s = specs();
        for (size_t i = 0; i < s.size(); ++i)
            if (s[i].id == cid)
                return static_cast<int>(i);
        return 99;
    };
    std::sort(deduped.begin(), deduped.end(),
              [&orderOf](const Candidate &a, const Candidate &b) {
                  const int oa = orderOf(a.id), ob = orderOf(b.id);
                  if (oa != ob) return oa < ob;
                  return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
              });
    return deduped;
}

std::optional<Candidate> manualCandidate(const QString &pathValue,
                                         const QString &baseDir,
                                         QString *error)
{
    const QString binary = expandPath(pathValue, baseDir);
    const QFileInfo info(binary);
    if (info.isDir()) {
        if (error) *error = "path is a directory, not a binary: " + binary;
        return std::nullopt;
    }
    if (!info.exists()) {
        if (error) *error = "client binary not found: " + binary;
        return std::nullopt;
    }
    Candidate cand;
    cand.binary = binary;
    cand.name = info.completeBaseName().isEmpty() ? info.fileName()
                                                  : info.completeBaseName();
    QString cid = classifyClient({info.fileName(), binary});
    if (cid.isEmpty())
        cid = "custom-" + slugify(info.fileName());
    cand.id = cid;
    cand.trigger = defaultTriggerForId(cid);
    cand.source = "manual:" + binary;
    resolveGateBinary(cand);
    return cand;
}

std::optional<std::vector<int>> parseSelection(
    const QString &text, const std::vector<Candidate> &candidates,
    QString *error)
{
    const QString trimmed = text.trimmed().toLower();
    std::vector<int> result;
    if (trimmed.isEmpty() || trimmed == "none")
        return result;
    if (trimmed == "all") {
        for (int i = 0; i < static_cast<int>(candidates.size()); ++i)
            result.push_back(i);
        return result;
    }
    const QStringList tokens =
        trimmed.split(QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
    for (const QString &token : tokens) {
        int match = -1;
        bool ok = false;
        const int num = token.toInt(&ok);
        if (ok && num >= 1 && num <= static_cast<int>(candidates.size()))
            match = num - 1;
        if (match < 0) {
            for (int i = 0; i < static_cast<int>(candidates.size()); ++i) {
                if (candidates[i].id == token
                    || slugify(candidates[i].name) == token) {
                    match = i;
                    break;
                }
            }
        }
        if (match < 0) {
            if (error) {
                QStringList ids;
                for (const auto &c : candidates) ids.append(c.id);
                *error = QString("unknown selection '%1'. Use numbers or one of: %2")
                             .arg(token, ids.join(", "));
            }
            return std::nullopt;
        }
        if (std::find(result.begin(), result.end(), match) == result.end())
            result.push_back(match);
    }
    return result;
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

Config loadConfig(const QString &path)
{
    Config cfg;
    cfg.path = path;
    cfg.packet = "drover-packet.bin";
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return cfg;
    QTextStream in(&file);
    bool inSection = false;
    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char(';'))
            || line.startsWith(QLatin1Char('#')))
            continue;
        if (line.startsWith(QLatin1Char('['))) {
            inSection = line.compare("[drover]", Qt::CaseInsensitive) == 0;
            continue;
        }
        if (!inSection)
            continue;
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString key = line.left(eq).trimmed().toLower();
        const QString value = line.mid(eq + 1).trimmed();
        if (key == "exe" || key == "path" || key == "binary")
            cfg.exe = value;
        else if (key == "client")
            cfg.client = value;
        else if (key == "proxy")
            cfg.proxy = value;
        else if (key == "trigger")
            cfg.trigger = value;
        else if (key == "packet")
            cfg.packet = value;
        else if (key == "delay_ms" || key == "delay")
            cfg.delayMs = value.toInt();
        else if (key == "log")
            cfg.log = !(value == "0" || value.compare("off", Qt::CaseInsensitive) == 0
                        || value.compare("false", Qt::CaseInsensitive) == 0);
    }
    return cfg;
}

bool saveConfig(const Config &cfg, QString *error)
{
    const QString path = cfg.path.isEmpty() ? resolvedConfigPath() : cfg.path;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QString text;
    text += "[drover]\n";
    if (!cfg.exe.isEmpty())
        text += "exe = " + cfg.exe + "\n";
    if (!cfg.client.isEmpty())
        text += "client = " + cfg.client + "\n";
    if (!cfg.proxy.isEmpty())
        text += "proxy = " + cfg.proxy + "\n";
    text += "; trigger = 74|first (empty = per-client default)\n";
    if (!cfg.trigger.isEmpty())
        text += "trigger = " + cfg.trigger + "\n";
    text += "packet = " + (cfg.packet.isEmpty() ? QString("drover-packet.bin")
                                                : cfg.packet) + "\n";
    text += "delay_ms = " + QString::number(cfg.delayMs) + "\n";
    text += QString("log = %1\n").arg(cfg.log ? 1 : 0);
    return writeTextFile(path, text, error);
}

QString resolvedConfigPath(const QString &explicitPath)
{
    if (!explicitPath.isEmpty())
        return expandPath(explicitPath);
    const QString env = qEnvironmentVariable("WAYDROVER_CONFIG").isEmpty()
                            ? qEnvironmentVariable("DROVER_CONFIG")
                            : qEnvironmentVariable("WAYDROVER_CONFIG");
    if (!env.isEmpty())
        return expandPath(env);
    const QString exeDir =
        QFileInfo(QCoreApplication::applicationFilePath()).absolutePath();
    const QString primary = exeDir + "/waydrover.ini";
    if (QFileInfo::exists(primary))
        return primary;
    const QString fallback = exeDir + "/drover.ini";
    if (QFileInfo::exists(fallback))
        return fallback;
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
           + "/waydrover/waydrover.ini";
}

namespace {

// Percent-encode one userinfo component (user or password) for a URL.
// Keeps unreserved + sub-delims and already-valid %XX sequences; encodes
// everything else (@ : / ? # space controls, non-ASCII bytes, bare %).
QString encodeUserinfoPart(const QString &part)
{
    const QByteArray utf8 = part.toUtf8();
    const auto isHex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')
               || (c >= 'A' && c <= 'F');
    };
    QString out;
    for (int i = 0; i < utf8.size(); ++i) {
        const char c = utf8.at(i);
        if (c == '%' && i + 2 < utf8.size() && isHex(utf8.at(i + 1))
            && isHex(utf8.at(i + 2))) {
            out += QLatin1Char('%');
            out += QLatin1Char(utf8.at(i + 1));
            out += QLatin1Char(utf8.at(i + 2));
            i += 2;
            continue;
        }
        const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                          || (c >= '0' && c <= '9')
                          || c == '-' || c == '.' || c == '_' || c == '~'
                          || c == '!' || c == '$' || c == '&' || c == '\''
                          || c == '(' || c == ')' || c == '*' || c == '+'
                          || c == ',' || c == ';' || c == '=';
        if (keep) {
            out += QLatin1Char(c);
        } else {
            out += QLatin1Char('%');
            out += QStringLiteral("%1")
                       .arg(static_cast<unsigned char>(c), 2, 16,
                            QLatin1Char('0'))
                       .toUpper();
        }
    }
    return out;
}

} // namespace

QString normalizeProxy(QString raw)
{
    raw = raw.trimmed();
    if (raw.isEmpty() || raw.compare("direct", Qt::CaseInsensitive) == 0
        || raw.compare("none", Qt::CaseInsensitive) == 0)
        return {};
    if (!raw.contains("://"))
        raw = "http://" + raw;
    if (raw.startsWith("https://", Qt::CaseInsensitive))
        raw = "http://" + raw.mid(8);
    const int schemeEnd = raw.indexOf(QLatin1String("://"));
    const QString scheme = raw.left(schemeEnd);
    const QString rest = raw.mid(schemeEnd + 3);
    const int slash = rest.indexOf(QLatin1Char('/'));
    const QString authority =
        slash < 0 ? rest : rest.left(slash);
    const QString tail = slash < 0 ? QString() : rest.mid(slash);
    const int at = authority.lastIndexOf(QLatin1Char('@'));
    if (at < 0)
        return scheme + "://" + authority + tail;
    const QString userinfo = authority.left(at);
    const QString host = authority.mid(at + 1);
    const int colon = userinfo.indexOf(QLatin1Char(':'));
    QString encoded;
    if (colon < 0) {
        encoded = encodeUserinfoPart(userinfo);
    } else {
        encoded = encodeUserinfoPart(userinfo.left(colon)) + QLatin1Char(':')
                  + encodeUserinfoPart(userinfo.mid(colon + 1));
    }
    return scheme + "://" + encoded + QLatin1Char('@') + host + tail;
}

// ---------------------------------------------------------------------------
// Desktop rewriting / install / uninstall
// ---------------------------------------------------------------------------

QString desktopQuote(const QString &arg)
{
    if (arg == QStringLiteral("%U") || arg == QStringLiteral("%u")
        || arg == QStringLiteral("%F") || arg == QStringLiteral("%f"))
        return arg; // field codes must survive verbatim, not %% escapes
    QString escaped = arg;
    escaped.replace(QLatin1Char('%'), QStringLiteral("%%"));
    if (escaped.contains(QLatin1Char(' ')) || escaped.contains(QLatin1Char('\t'))
        || escaped.contains(QLatin1Char('"')) || escaped.contains(QLatin1Char('\''))
        || escaped.contains(QLatin1Char('\\')) || escaped.isEmpty()) {
        QString inner = escaped;
        inner.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        inner.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        inner.replace(QLatin1Char('$'), QStringLiteral("\\$"));
        return "\"" + inner + "\"";
    }
    return escaped;
}

QString desktopExecLine(const QStringList &tokens)
{
    QStringList quoted;
    for (const QString &t : tokens)
        quoted.append(desktopQuote(t));
    return "Exec=" + quoted.join(QLatin1Char(' '));
}

QString rewriteDesktopEntry(const QString &text, const QStringList &tokens)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    QStringList out;
    bool inEntry = false;
    bool execDone = false;
    bool tagged = false;
    for (const QString &line : lines) {
        const QString stripped = line.trimmed();
        if (stripped.startsWith(QLatin1Char('['))) {
            if (inEntry && !execDone) {
                out.append(desktopExecLine(tokens));
                execDone = true;
            }
            inEntry = stripped == "[Desktop Entry]";
            out.append(line);
            continue;
        }
        if (inEntry && line.startsWith("Exec=")) {
            if (!execDone) {
                out.append(desktopExecLine(tokens));
                execDone = true;
            }
            continue;
        }
        if (inEntry && line.startsWith("X-WayDrover=")) {
            tagged = true;
            out.append("X-WayDrover=true");
            continue;
        }
        out.append(line);
    }
    if (!execDone)
        out = QStringList{"[Desktop Entry]", desktopExecLine(tokens)} + out;
    if (!tagged) {
        int insertAt = 1;
        bool entry = false;
        for (int i = 0; i < out.size(); ++i) {
            const QString s = out.at(i).trimmed();
            if (s.startsWith(QLatin1Char('['))) {
                entry = s == "[Desktop Entry]";
                continue;
            }
            if (entry && (out.at(i).startsWith("Exec=")
                          || out.at(i).startsWith("Type=")))
                insertAt = i + 1;
        }
        out.insert(insertAt, "X-WayDrover=true");
    }
    while (!out.isEmpty() && out.last().isEmpty())
        out.removeLast();
    return out.join(QLatin1Char('\n')) + "\n";
}

QString templateDesktopEntry(const Candidate &cand, const QStringList &tokens)
{
    const QString icon = cand.icon.isEmpty() ? QStringLiteral("discord")
                                             : cand.icon;
    return QString("[Desktop Entry]\n"
                   "Type=Application\n"
                   "Version=1.0\n"
                   "Name=%1 (Waydrover)\n"
                   "GenericName=Discord client\n"
                   "Comment=Launch via Waydrover (per-process UDP voice helper)\n"
                   "%2\n"
                   "X-WayDrover=true\n"
                   "Icon=%3\n"
                   "Terminal=false\n"
                   "Categories=Network;InstantMessaging;\n"
                   "Keywords=discord;voice;proxy;\n")
        .arg(cand.name, desktopExecLine(tokens), icon);
}

QString installedDirPath()
{
    const QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    const QString base = xdg.isEmpty()
                             ? QDir::homePath() + "/.local/share"
                             : xdg;
    return base + "/waydrover";
}

QString appsDirPath()
{
    const QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    return (xdg.isEmpty() ? QDir::homePath() + "/.local/share" : xdg)
           + "/applications";
}

namespace {
// ~/.config (XDG_CONFIG_HOME), where clients like Sunbird put their
// ~/.config/autostart/*.desktop login entries.
QString configHomePath()
{
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    return xdg.isEmpty() ? QDir::homePath() + "/.config" : xdg;
}
} // namespace

QString backupsDirPath()
{
    return installedDirPath() + "/backups";
}

QString watchAutostartPath()
{
    return configHomePath() + "/autostart/waydrover-watch.desktop";
}

namespace {
// Original launcher entries are backed up under the Waydrover data dir,
// NEVER next to the live entries: systemd's xdg-autostart-generator treats
// files in ~/.config/autostart as autostart entries even when they are
// "*.desktop.waydrover-backup", so such a backup launched the STOCK client
// at login and raced the wrapped entry — that was the "breaks after reboot"
// bug. Desktop backups are kept out of ~/.local/share/applications for the
// same hygiene reason.
void moveLegacyBackup(const QString &oldPath, const QString &newPath)
{
    if (oldPath.isEmpty() || !QFileInfo::exists(oldPath))
        return;
    if (canonicalOrSelf(oldPath) == canonicalOrSelf(newPath))
        return;
    QDir().mkpath(QFileInfo(newPath).absolutePath());
    if (QFileInfo::exists(newPath)) {
        // A migrated copy already exists; the legacy file is redundant.
        QFile::remove(oldPath);
        return;
    }
    if (!QFile::rename(oldPath, newPath)) {
        if (QFile::copy(oldPath, newPath))
            QFile::remove(oldPath);
    }
}

QString legacyBackupTarget(const QString &oldPath)
{
    QString base = QFileInfo(oldPath).fileName();
    const QString suffix = QStringLiteral(".waydrover-backup");
    const bool inAutostart =
        oldPath.startsWith(configHomePath() + "/autostart/");
    if (base.endsWith(suffix))
        base.chop(suffix.size());
    return backupsDirPath() + "/"
           + (inAutostart ? QStringLiteral("autostart-") : QString())
           + base + ".bak";
}

// Move backups written by older builds (next to the entry, e.g.
// sunbird.desktop.waydrover-backup) into backupsDirPath(), updating the
// manifest's backup pointers. Also sweeps orphan legacy backups.
bool migrateLegacyBackups()
{
    bool changed = false;
    const QString instDir = installedDirPath();
    QJsonObject manifest = loadManifest(instDir);
    for (const QString &key : {QStringLiteral("desktop_files"),
                               QStringLiteral("autostart_files")}) {
        QJsonArray arr = manifest.value(key).toArray();
        for (int i = 0; i < arr.size(); ++i) {
            QJsonObject obj = arr.at(i).toObject();
            const QString old = obj.value("backup").toString();
            if (old.isEmpty() || !QFileInfo::exists(old))
                continue;
            if (old.startsWith(backupsDirPath() + "/"))
                continue; // already migrated
            const QString dest = legacyBackupTarget(old);
            moveLegacyBackup(old, dest);
            if (QFileInfo::exists(dest)) {
                obj["backup"] = dest;
                arr.replace(i, obj);
                changed = true;
            }
        }
        if (!arr.isEmpty() || manifest.contains(key))
            manifest[key] = arr;
    }
    if (changed)
        saveManifest(instDir, manifest);

    // Orphan legacy backups with no manifest reference can still poison
    // login (autostart) or clutter entries; move them to the backup dir.
    for (const QString &dir : {configHomePath() + "/autostart", appsDirPath()}) {
        const QFileInfoList files = QDir(dir).entryInfoList(
            {QStringLiteral("*.waydrover-backup")}, QDir::Files);
        for (const QFileInfo &fi : files) {
            moveLegacyBackup(fi.filePath(), legacyBackupTarget(fi.filePath()));
            if (!QFileInfo::exists(fi.filePath()))
                changed = true;
        }
    }
    return changed;
}

bool ensureWatchAutostartFile(const QString &instLauncher)
{
    if (instLauncher.isEmpty() || !QFileInfo::exists(instLauncher))
        return false;
    const QString path = watchAutostartPath();
    const QString content =
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=Waydrover self-repair\n"
        "Comment=Keeps Waydrover launch entries healed after client updates\n"
        "Exec=" + desktopQuote(instLauncher) + " watch\n"
        "Terminal=false\n"
        "NoDisplay=true\n"
        "X-GNOME-Autostart-enabled=true\n";
    bool ok = false;
    const QString current = readTextFile(path, &ok);
    if (ok && current == content)
        return true;
    QDir().mkpath(QFileInfo(path).absolutePath());
    return writeTextFile(path, content, nullptr);
}
} // namespace

void refreshDesktopDatabase(const QString &appsDir)
{
    const QString tool = QStandardPaths::findExecutable("update-desktop-database");
    if (!tool.isEmpty()) {
        QProcess proc;
        proc.start(tool, {appsDir});
        proc.waitForFinished(5000);
    }
}

InstallResult installTo(const std::vector<Candidate> &selected,
                        const QString &launcherBinary,
                        const QString &shimSource,
                        const QString &configSource)
{
    InstallResult result;
    const QString instDir = installedDirPath();
    const QString appsDir = appsDirPath();
    QDir().mkpath(instDir);
    QDir().mkpath(appsDir);
    migrateLegacyBackups();

    auto copyIfDifferent = [](const QString &src, const QString &dest) {
        if (src.isEmpty() || !QFileInfo::exists(src))
            return;
        if (canonicalOrSelf(src) == canonicalOrSelf(dest))
            return;
        QFile::remove(dest);
        QFile::copy(src, dest);
    };

    copyIfDifferent(shimSource, instDir + "/drover.so");
    const QString instLauncher = instDir + "/waydrover";
    copyIfDifferent(launcherBinary, instLauncher);
    QFile(instLauncher).setPermissions(
        QFileInfo(instLauncher).permissions() | QFileDevice::ExeOwner
        | QFileDevice::ExeGroup | QFileDevice::ExeOther);

    const QString instConfig = instDir + "/waydrover.ini";
    if (!QFileInfo::exists(instConfig)) {
        if (QFileInfo::exists(configSource))
            copyIfDifferent(configSource, instConfig);
        else
            writeTextFile(instConfig,
                          "[drover]\n; proxy = http://127.0.0.1:1080\n"
                          "; trigger = 74\n",
                          nullptr);
    }
    const QString srcPacket =
        QFileInfo(configSource).absolutePath() + "/drover-packet.bin";
    if (QFileInfo::exists(srcPacket)
        && !QFileInfo::exists(instDir + "/drover-packet.bin"))
        copyIfDifferent(srcPacket, instDir + "/drover-packet.bin");

    // Own launcher entry + icons, so the taskbar/alt-tab identify the GUI
    // (Wayland app_id "waydrover") instead of a generic/wrong icon.
    {
        const QString exeDir = QFileInfo(launcherBinary).absolutePath();
        const QString iconsBase =
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
            + "/icons/hicolor";
        auto copyIcon = [&](const QString &srcName, const QString &destRel) {
            const QString src = exeDir + "/" + srcName;
            if (!QFileInfo::exists(src))
                return;
            const QString dest = iconsBase + destRel;
            QDir().mkpath(QFileInfo(dest).absolutePath());
            copyIfDifferent(src, dest);
        };
        copyIcon("waydrover.svg", "/scalable/apps/waydrover.svg");
        copyIcon("waydrover.png", "/512x512/apps/waydrover.png");
        const QString selfDesktop = appsDir + "/waydrover.desktop";
        const QString selfDesktopContent =
            "[Desktop Entry]\nType=Application\n"
            "Name=Waydrover\n"
            "GenericName=Discord voice helper\n"
            "Comment=Drover's UDP voice trick for Discord clients on Linux\n"
            "Exec=" + instLauncher + "\n"
            "Icon=waydrover\n"
            "Terminal=false\n"
            "Categories=Network;InstantMessaging;\n"
            "StartupWMClass=waydrover\n"
            "X-WayDrover=true\n";
        bool selfOk = false;
        if (readTextFile(selfDesktop, &selfOk) != selfDesktopContent || !selfOk)
            writeTextFile(selfDesktop, selfDesktopContent, nullptr);
    }

    QJsonObject manifest = loadManifest(instDir);
    QMap<QString, QJsonObject> entriesByPath;
    for (const QJsonValue &v : manifest.value("desktop_files").toArray()) {
        const QJsonObject obj = v.toObject();
        entriesByPath[obj.value("path").toString()] = obj;
    }
    // Login autostart entries (e.g. Sunbird's ~/.config/autostart) are a
    // separate launcher that also has to route through Waydrover, or every
    // login resurrects the stock client and silently bypasses the shim.
    QMap<QString, QJsonObject> autostartByPath;
    for (const QJsonValue &v : manifest.value("autostart_files").toArray()) {
        const QJsonObject obj = v.toObject();
        autostartByPath[obj.value("path").toString()] = obj;
    }

    for (const Candidate &cand : selected) {
        if (cand.isFlatpak()) {
            result.skippedFlatpak.append(cand.name);
            continue;
        }
        const QString filename = cand.desktopId.isEmpty()
                                     ? "waydrover-" + cand.id + ".desktop"
                                     : cand.desktopId;
        const QString dest = appsDir + "/" + filename;
        QString backup;
        const QString backupPath = backupsDirPath() + "/" + filename + ".bak";
        bool ours = false;
        if (QFileInfo::exists(dest)) {
            bool ok = false;
            ours = readTextFile(dest, &ok).contains("X-WayDrover=true");
            if (!ours) {
                backup = backupPath;
                if (!QFileInfo::exists(backup)) {
                    QDir().mkpath(backupsDirPath());
                    QFile::copy(dest, backup);
                }
            }
        }
        QStringList tokens = {instLauncher, "run", "--exe", cand.binary,
                              "--trigger", cand.trigger};
        // Preserve the client's own Exec args (e.g. Vesktop low-end flags)
        // and its URL field code, so the override stays a faithful launcher.
        // Read the source entry even when it is the install target itself
        // (user-local entries): its Exec args/field code and layout carry
        // over into the override, and the backup above preserves it.
        QString sourceText;
        if (!cand.desktopPath.isEmpty() && QFileInfo::exists(cand.desktopPath))
            sourceText = readTextFile(cand.desktopPath);
        else if (ours)
            sourceText = readTextFile(dest);
        QStringList passthrough = cand.extraArgs;
        if (passthrough.isEmpty() && ours) {
            // Recover args from our current override's "--" passthrough,
            // in case detection lost them (older builds could rewrite
            // Exec= without them, erasing them permanently otherwise).
            QStringList t;
            tokenizeDesktopExec(parseDesktopMeta(dest).value("Exec"), t);
            const int di = t.indexOf(QStringLiteral("--"));
            if (di >= 0 && di + 1 < t.size())
                passthrough = t.mid(di + 1);
        }
        if (passthrough.isEmpty() && QFileInfo::exists(backupPath)) {
            // Last resort: the original entry's own Exec args (the backup
            // is the pre-Waydrover launcher, args follow its binary).
            QStringList t;
            tokenizeDesktopExec(
                parseDesktopMeta(backupPath).value("Exec"), t);
            if (t.size() > 1)
                passthrough = t.mid(1);
        }
        if (sourceText.contains(QStringLiteral("%U")))
            passthrough.append(QStringLiteral("%U"));
        else if (sourceText.contains(QStringLiteral("%u")))
            passthrough.append(QStringLiteral("%u"));
        if (!passthrough.isEmpty()) {
            tokens.append(QStringLiteral("--"));
            tokens += passthrough;
        }
        QString content;
        if (!sourceText.isEmpty()) {
            content = rewriteDesktopEntry(sourceText, tokens);
        } else {
            content = templateDesktopEntry(cand, tokens);
        }
        QString error;
        if (!writeTextFile(dest, content, &error)) {
            result.error = error;
            return result;
        }
        if (backup.isEmpty()) {
            // Reinstall over our own override: keep pointing at the
            // original entry's backup recorded by the previous install.
            const QString previous =
                entriesByPath.value(dest).value("backup").toString();
            if (!previous.isEmpty() && QFileInfo::exists(previous))
                backup = previous;
            else if (QFileInfo::exists(backupPath))
                backup = backupPath;
        }
        QJsonObject entry;
        entry["path"] = dest;
        entry["backup"] = backup.isEmpty() ? QJsonValue() : QJsonValue(backup);
        entry["client"] = cand.id;
        entry["binary"] = cand.binary;
        entriesByPath[dest] = entry;

        // Wrap a matching login autostart entry too (e.g. Sunbird's
        // ~/.config/autostart/sunbird.desktop). Without this, the desktop
        // menu entry is hooked but login (or a self-relaunch that re-runs
        // the autostart command) starts the client stock, so every session
        // silently loses the shim.
        {
            const QString autoDir = configHomePath() + "/autostart";
            const QFileInfoList autos =
                QDir(autoDir).entryInfoList({"*.desktop"}, QDir::Files);
            for (const QFileInfo &fi : autos) {
                const QString apath = fi.filePath();
                bool aok = false;
                const QString atext = readTextFile(apath, &aok);
                if (!aok)
                    continue;
                QStringList at;
                tokenizeDesktopExec(
                    parseDesktopMeta(apath).value("Exec"), at);
                while (!at.isEmpty() && at.first() == "env") {
                    at.removeFirst();
                    while (!at.isEmpty()
                           && at.first().contains(QLatin1Char('='))
                           && !at.first().startsWith(QLatin1Char('/')))
                        at.removeFirst();
                }
                if (at.isEmpty())
                    continue;
                const QString abin = canonicalOrSelf(expandPath(at.first()));
                if (abin.isEmpty()
                    || abin != canonicalOrSelf(cand.binary))
                    continue; // not this client's autostart entry
                QString abackup =
                    autostartByPath.value(apath).value("backup").toString();
                if (!atext.contains(QStringLiteral("X-WayDrover=true"))) {
                    if (abackup.isEmpty() || !QFileInfo::exists(abackup)) {
                        abackup = backupsDirPath() + "/autostart-"
                                  + fi.fileName() + ".bak";
                        if (!QFileInfo::exists(abackup)) {
                            QDir().mkpath(backupsDirPath());
                            QFile::copy(apath, abackup);
                        }
                    }
                }
                QStringList atokens = {instLauncher, "run", "--exe",
                                       cand.binary, "--trigger", cand.trigger};
                QStringList aextra = at.mid(1);
                aextra.erase(
                    std::remove_if(aextra.begin(), aextra.end(),
                                   [](const QString &s) {
                                       return s.startsWith(QLatin1Char('%'));
                                   }),
                    aextra.end());
                if (!aextra.isEmpty()) {
                    atokens.append(QStringLiteral("--"));
                    atokens += aextra;
                }
                QString aerr;
                if (writeTextFile(apath, rewriteDesktopEntry(atext, atokens),
                                  &aerr)) {
                    QJsonObject ae;
                    ae["path"] = apath;
                    ae["backup"] = abackup.isEmpty() ? QJsonValue()
                                                     : QJsonValue(abackup);
                    ae["client"] = cand.id;
                    ae["binary"] = cand.binary;
                    autostartByPath[apath] = ae;
                }
            }
        }

        result.installed.append(cand.name);
    }

    QJsonArray arr;
    for (const QJsonObject &obj : entriesByPath.values())
        arr.append(obj);
    manifest["desktop_files"] = arr;
    if (!autostartByPath.isEmpty()) {
        QJsonArray aarr;
        for (const QJsonObject &obj : autostartByPath.values())
            aarr.append(obj);
        manifest["autostart_files"] = aarr;
    }
    saveManifest(instDir, manifest);
    // Background self-repair: starts at login and heals launcher entries
    // within a second of a client updater reverting them.
    ensureWatchAutostartFile(instLauncher);
    refreshDesktopDatabase(appsDir);
    return result;
}

bool isInstalledForBinary(const QString &binaryPath)
{
    const QString want = canonicalOrSelf(binaryPath);
    const QJsonObject manifest =
        loadManifest(installedDirPath());
    for (const QJsonValue &v : manifest.value("desktop_files").toArray()) {
        const QString binary = v.toObject().value("binary").toString();
        if (!binary.isEmpty() && canonicalOrSelf(binary) == want)
            return true;
    }
    return false;
}

int repairInstalls()
{
    const QString instDir = installedDirPath();
    const QString appsDir = appsDirPath();
    // Backups left in the launcher dirs by older builds (notably a
    // *.desktop.waydrover-backup in ~/.config/autostart) must move out even
    // if nothing else drifted.
    migrateLegacyBackups();
    // Reuse the already-installed launcher/shim/config: repair must never
    // swap them out for whatever binary happens to be running right now
    // (e.g. an AppImage's temporary extraction path).
    const QString launcher = instDir + "/waydrover";
    const QString shim = instDir + "/drover.so";
    const QString config = instDir + "/waydrover.ini";
    if (!QFileInfo::exists(launcher) || !QFileInfo::exists(shim))
        return 0;
    ensureWatchAutostartFile(launcher);

    const QJsonObject manifest = loadManifest(instDir);
    QSet<QString> installedBinaries;
    QSet<QString> installedIds;
    bool drifted = false;
    for (const QJsonValue &v : manifest.value("desktop_files").toArray()) {
        const QJsonObject obj = v.toObject();
        const QString binary = obj.value("binary").toString();
        if (!binary.isEmpty())
            installedBinaries.insert(canonicalOrSelf(binary));
        const QString id = obj.value("client").toString();
        if (!id.isEmpty())
            installedIds.insert(id);
        const QString path = obj.value("path").toString();
        bool ok = false;
        const QString current = readTextFile(path, &ok);
        // Healthy entry still carries our tag. A client's self-updater
        // (Sunbird's --launcher-only install) rewrites it to stock, so the
        // tag disappears — that is drift we must undo.
        if (!ok || !current.contains(QStringLiteral("X-WayDrover=true")))
            drifted = true;
    }

    // Login autostart entries are a second launcher; if one points at an
    // installed client but is still stock, login bypasses the shim.
    if (!installedBinaries.isEmpty()) {
        const QFileInfoList autos =
            QDir(configHomePath() + "/autostart")
                .entryInfoList({"*.desktop"}, QDir::Files);
        for (const QFileInfo &fi : autos) {
            bool ok = false;
            const QString atext = readTextFile(fi.filePath(), &ok);
            if (!ok || atext.contains(QStringLiteral("X-WayDrover=true")))
                continue;
            QStringList at;
            tokenizeDesktopExec(
                parseDesktopMeta(fi.filePath()).value("Exec"), at);
            while (!at.isEmpty() && at.first() == "env") {
                at.removeFirst();
                while (!at.isEmpty()
                       && at.first().contains(QLatin1Char('='))
                       && !at.first().startsWith(QLatin1Char('/')))
                    at.removeFirst();
            }
            if (at.isEmpty())
                continue;
            const QString abin = canonicalOrSelf(expandPath(at.first()));
            if (!abin.isEmpty() && installedBinaries.contains(abin))
                drifted = true;
        }
    }
    if (installedBinaries.isEmpty() || !drifted)
        return 0;

    std::vector<Candidate> selected;
    for (const Candidate &cand : detectClients()) {
        if (installedBinaries.contains(canonicalOrSelf(cand.binary))
            || installedIds.contains(cand.id))
            selected.push_back(cand);
    }
    if (selected.empty())
        return 0;

    const InstallResult res = installTo(selected, launcher, shim, config);
    if (!res.error.isEmpty())
        return 0;
    return static_cast<int>(res.installed.size());
}

void ensureWatchRunning()
{
    const QString instDir = installedDirPath();
    const QString launcher = instDir + "/waydrover";
    if (!QFileInfo::exists(launcher)
        || !QFileInfo::exists(instDir + "/installed.json"))
        return;
    QLockFile lock(instDir + "/watch.lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return; // the watcher already holds the lock
    lock.unlock();
    QProcess::startDetached(launcher, {QStringLiteral("watch")});
}

UninstallResult uninstallFrom(const QStringList &onlyClientIds, bool purge)
{
    UninstallResult result;
    const QString instDir = installedDirPath();
    const QString appsDir = appsDirPath();
    migrateLegacyBackups();
    QJsonObject manifest = loadManifest(instDir);
    QJsonArray entriesArr = manifest.value("desktop_files").toArray();

    QSet<QString> wanted;
    for (const QString &id : onlyClientIds)
        wanted.insert(id.trimmed().toLower());

    std::vector<QJsonObject> toRemove;
    std::vector<QJsonObject> remaining;
    for (const QJsonValue &v : entriesArr) {
        const QJsonObject obj = v.toObject();
        const bool match = wanted.isEmpty()
                           || wanted.contains(obj.value("client").toString().toLower());
        (match ? toRemove : remaining).push_back(obj);
    }
    if (toRemove.empty() && entriesArr.isEmpty()) {
        // fallback: scan local applications for our tag
        const QFileInfoList files =
            QDir(appsDir).entryInfoList({"*.desktop"}, QDir::Files);
        for (const QFileInfo &info : files) {
            bool ok = false;
            if (readTextFile(info.filePath(), &ok).contains("X-WayDrover=true")) {
                QJsonObject obj;
                obj["path"] = info.filePath();
                const QString bak =
                    backupsDirPath() + "/" + info.fileName() + ".bak";
                obj["backup"] = bak;
                toRemove.push_back(obj);
            }
        }
    }

    for (const QJsonObject &obj : toRemove) {
        const QString dest = obj.value("path").toString();
        const QString backup = obj.value("backup").toString();
        if (!backup.isEmpty() && QFileInfo::exists(backup)) {
            QFile::remove(dest);
            QFile::copy(backup, dest);
            QFile::remove(backup);
            result.restored.append(QFileInfo(dest).fileName());
        } else if (QFile::remove(dest)) {
            result.removed.append(QFileInfo(dest).fileName());
        }
    }

    // Restore login autostart entries we wrapped, so login stops routing
    // through Waydrover once the client is uninstalled.
    QJsonArray autoArr = manifest.value("autostart_files").toArray();
    QJsonArray autoRemaining;
    for (const QJsonValue &v : autoArr) {
        const QJsonObject obj = v.toObject();
        const bool match = wanted.isEmpty()
                           || wanted.contains(obj.value("client").toString().toLower());
        if (!match) {
            autoRemaining.append(obj);
            continue;
        }
        const QString dest = obj.value("path").toString();
        const QString backup = obj.value("backup").toString();
        if (!dest.isEmpty() && !backup.isEmpty()
            && QFileInfo::exists(backup)) {
            QFile::remove(dest);
            QFile::copy(backup, dest);
            QFile::remove(backup);
            result.restored.append(QFileInfo(dest).fileName());
        }
    }

    const bool haveDesktop = !remaining.empty();
    const bool haveAuto = !autoRemaining.isEmpty();
    if (haveDesktop || haveAuto) {
        if (haveDesktop) {
            QJsonArray arr;
            for (const auto &obj : remaining)
                arr.append(obj);
            manifest["desktop_files"] = arr;
        } else {
            manifest.remove("desktop_files");
        }
        if (haveAuto)
            manifest["autostart_files"] = autoRemaining;
        else
            manifest.remove("autostart_files");
        saveManifest(instDir, manifest);
    } else {
        QFile::remove(instDir + "/installed.json");
        QFile::remove(watchAutostartPath());
        if (purge) {
            QDir(instDir).removeRecursively();
            result.removed.append(instDir);
        }
    }
    refreshDesktopDatabase(appsDir);
    return result;
}

// ---------------------------------------------------------------------------
// Running
// ---------------------------------------------------------------------------

QString findShimPath()
{
    const QString env = qEnvironmentVariable("WAYDROVER_SHIM");
    if (!env.isEmpty() && QFileInfo::exists(env))
        return env;
    const QString exeDir =
        QFileInfo(QCoreApplication::applicationFilePath()).absolutePath();
    const QStringList candidates = {
        exeDir + "/drover.so",
        exeDir + "/../lib/waydrover/drover.so",
        exeDir + "/../share/waydrover/drover.so",
        installedDirPath() + "/drover.so",
    };
    for (const QString &cand : candidates)
        if (QFileInfo::exists(cand))
            return QDir::cleanPath(cand);
    return candidates.first();
}

QString preloadSafeShimPath(const QString &shimPath)
{
    const QString shim = canonicalOrSelf(shimPath);
    const auto hasUnsafe = [](const QString &s) {
        return s.contains(QLatin1Char(':'))
               || std::any_of(s.begin(), s.end(),
                              [](QChar c) { return c.isSpace(); });
    };
    if (!hasUnsafe(shim))
        return shim;
    QString dest = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                   + "/waydrover/drover.so";
    if (hasUnsafe(dest))
        dest = "/tmp/waydrover-" + QString::number(::getuid()) + "/drover.so";
    const QFileInfo srcInfo(shim);
    const QFileInfo dstInfo(dest);
    bool needsCopy = true;
    if (dstInfo.exists() && dstInfo.size() == srcInfo.size()
        && dstInfo.lastModified() == srcInfo.lastModified())
        needsCopy = false;
    if (needsCopy) {
        QDir().mkpath(QFileInfo(dest).absolutePath());
        QFile::remove(dest);
        QFile::copy(shim, dest);
    }
    return dest;
}

QList<int> runningPidsFor(const Candidate &cand)
{
    QSet<QString> targets;
    if (!cand.binary.isEmpty()) {
        targets.insert(cand.binary);
        targets.insert(QFileInfo(cand.binary).fileName());
        targets.insert(canonicalOrSelf(cand.binary));
    }
    if (!cand.flatpakId.isEmpty())
        targets.insert(cand.flatpakId);

    QList<int> pids;
    const QStringList procNames =
        QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &procName : procNames) {
        const QFileInfo info("/proc/" + procName);
        bool ok = false;
        const int pid = info.fileName().toInt(&ok);
        if (!ok || pid == static_cast<int>(::getpid()))
            continue;
        QFile cmdline(info.filePath() + "/cmdline");
        if (!cmdline.open(QIODevice::ReadOnly))
            continue;
        const QStringList parts =
            QString::fromUtf8(cmdline.readAll()).split(QChar('\0'),
                                                       Qt::SkipEmptyParts);
        if (parts.isEmpty())
            continue;
        bool match = targets.contains(parts.at(0));
        if (!match && parts.size() > 1)
            match = targets.contains(parts.at(1));
        if (match)
            pids.append(pid);
    }
    return pids;
}

bool stopPids(const QList<int> &pids)
{
    for (int pid : pids)
        ::kill(pid, SIGTERM);
    return true;
}

LaunchPlan buildLaunchPlan(const Candidate &cand, const Config &cfg,
                           const QString &triggerOverride,
                           const QStringList &passthrough)
{
    LaunchPlan plan;
    const QString shim = findShimPath();
    if (!QFileInfo::exists(shim)) {
        plan.error = QString("shim not found: %1\nBuild it first:  make")
                         .arg(shim);
        return plan;
    }
    // ensure the config dir exists so the shim can create its log there
    QDir().mkpath(QFileInfo(cfg.path).absolutePath());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString safeShim = preloadSafeShimPath(shim);
    QStringList preloadParts;
    for (const QString &p : env.value("LD_PRELOAD").split(QLatin1Char(':'),
                                                         Qt::SkipEmptyParts))
        if (p != safeShim)
            preloadParts.append(p);
    preloadParts.prepend(safeShim);
    env.insert("LD_PRELOAD", preloadParts.join(QLatin1Char(':')));
    env.insert("WAYDROVER_CONFIG", QDir::cleanPath(cfg.path));
    env.insert("DROVER_CONFIG", QDir::cleanPath(cfg.path));
    // Shim gating target: the real exe the client will exec into (for
    // launcher scripts such as Sunbird this is gateBinary, not the script).
    const QString gate =
        cand.gateBinary.isEmpty() ? cand.binary : cand.gateBinary;
    env.insert("WAYDROVER_EXE", QDir::cleanPath(gate));
    env.insert("DROVER_EXE", QDir::cleanPath(gate));
    const QString trigger = !triggerOverride.isEmpty() ? triggerOverride
                            : (!cfg.trigger.isEmpty() ? cfg.trigger
                                                      : cand.trigger);
    env.insert("WAYDROVER_TRIGGER", trigger);

    plan.argv = cand.launchTokens() + cand.extraArgs;
    const QString proxy = normalizeProxy(cfg.proxy);
    if (!proxy.isEmpty() && !cand.isFlatpak())
        plan.argv.append("--proxy-server=" + proxy);
    plan.argv += passthrough;
    plan.env = env;
    return plan;
}

namespace {

struct SpawnArrays {
    QList<QByteArray> storage;
    QList<char *> argv;
    QList<char *> envp;
    bool build(const LaunchPlan &plan)
    {
        for (const QString &a : plan.argv)
            storage.append(a.toUtf8());
        for (const auto &kv : plan.env.toStringList()) {
            const int eq = kv.indexOf(QLatin1Char('='));
            if (eq > 0)
                storage.append(kv.left(eq).toUtf8() + "=" + kv.mid(eq + 1).toUtf8());
        }
        argv.clear();
        for (int i = 0; i < plan.argv.size(); ++i)
            argv.append(const_cast<char *>(storage.at(i).constData()));
        argv.append(nullptr);
        const int envCount = plan.env.toStringList().size();
        for (int i = 0; i < envCount; ++i)
            envp.append(const_cast<char *>(
                storage.at(plan.argv.size() + i).constData()));
        envp.append(nullptr);
        return !plan.argv.isEmpty();
    }
};

} // namespace

int launchCandidate(const LaunchPlan &plan, QString *error)
{
    if (!plan.error.isEmpty()) {
        if (error) *error = plan.error;
        return -1;
    }
    SpawnArrays arrays;
    if (!arrays.build(plan)) {
        if (error) *error = "empty launch argv";
        return -1;
    }
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, arrays.storage.at(0).constData(), nullptr,
                               nullptr, arrays.argv.data(), arrays.envp.data());
    if (rc != 0) {
        if (error) *error = QString("posix_spawn failed: %1").arg(std::strerror(rc));
        return -1;
    }
    // Reap the child when it eventually exits. Without this a client that
    // exits immediately (e.g. single-instance hand-off to a still-running
    // instance) lingers as a zombie under the GUI process forever.
    std::thread([pid] {
        int status = 0;
        while (::waitpid(pid, &status, 0) == -1 && errno == EINTR) {
        }
    }).detach();
    return static_cast<int>(pid);
}

namespace {
volatile sig_atomic_t g_runStopSignal = 0;

void runStopHandler(int sig)
{
    g_runStopSignal = sig;
}
} // namespace

int runLaunchPlanAndWait(const LaunchPlan &plan, QString *error)
{
    if (!plan.error.isEmpty()) {
        if (error) *error = plan.error;
        return -1;
    }
    SpawnArrays arrays;
    if (!arrays.build(plan)) {
        if (error) *error = "empty launch argv";
        return -1;
    }
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, arrays.storage.at(0).constData(), nullptr,
                               nullptr, arrays.argv.data(), arrays.envp.data());
    if (rc != 0) {
        if (error) *error = QString("posix_spawn failed: %1").arg(std::strerror(rc));
        return -1;
    }

    struct sigaction sa;
    struct sigaction oldTerm, oldInt, oldHup;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = runStopHandler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, &oldTerm);
    sigaction(SIGINT, &sa, &oldInt);
    sigaction(SIGHUP, &sa, &oldHup);
    g_runStopSignal = 0;

    // Re-assert our launcher entries while the client runs: its self-updater
    // can rewrite them mid-session, and if the machine shuts down (or this
    // launcher is killed) the post-exit repair would never run. This keeps
    // the next boot/menu click healed even then.
    repairInstalls();
    auto nextRepair =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    int status = 0;
    bool exited = false;
    for (;;) {
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            exited = true;
            break;
        }
        if (r == -1 && errno != EINTR)
            break;
        if (g_runStopSignal != 0) {
            const int sig = static_cast<int>(g_runStopSignal);
            // Session shutdown: pass the signal on to the client, repair
            // what its updater reverted, then exit with the same signal.
            ::kill(pid, sig);
            const auto stopBy = std::chrono::steady_clock::now()
                                + std::chrono::seconds(3);
            while (std::chrono::steady_clock::now() < stopBy) {
                const pid_t rr = ::waitpid(pid, &status, WNOHANG);
                if (rr == pid) {
                    exited = true;
                    break;
                }
                if (rr == -1 && errno != EINTR)
                    break;
                ::usleep(100 * 1000);
            }
            repairInstalls();
            sigaction(SIGTERM, &oldTerm, nullptr);
            sigaction(SIGINT, &oldInt, nullptr);
            sigaction(SIGHUP, &oldHup, nullptr);
            ::raise(sig);
            return 128 + sig;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= nextRepair) {
            repairInstalls();
            nextRepair = now + std::chrono::seconds(2);
        }
        ::usleep(200 * 1000);
    }

    sigaction(SIGTERM, &oldTerm, nullptr);
    sigaction(SIGINT, &oldInt, nullptr);
    sigaction(SIGHUP, &oldHup, nullptr);

    // Sunbird's installer rewrites its stock .desktop during startup (when
    // its launcher CRC changes), which would silently drop us from the menu
    // on the next launch. The client has now exited, so put our override
    // back — that makes close-and-reopen keep working.
    repairInstalls();
    if (!exited)
        return 0;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return 0;
}

bool execLaunchPlan(const LaunchPlan &plan, QString *error)
{
    if (!plan.error.isEmpty()) {
        if (error) *error = plan.error;
        return false;
    }
    SpawnArrays arrays;
    if (!arrays.build(plan)) {
        if (error) *error = "empty launch argv";
        return false;
    }
    ::execve(arrays.storage.at(0).constData(), arrays.argv.data(),
             arrays.envp.data());
    if (error) *error = std::strerror(errno);
    return false;
}

// ---------------------------------------------------------------------------
// System info
// ---------------------------------------------------------------------------

QString osReleaseValue(const QString &key)
{
    bool ok = false;
    const QString text = readTextFile("/etc/os-release", &ok);
    if (!ok)
        return {};
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        if (line.startsWith(key + "=")) {
            QString v = line.mid(key.size() + 1).trimmed();
            if (v.size() >= 2 && v.startsWith(QLatin1Char('"'))
                && v.endsWith(QLatin1Char('"')))
                v = v.mid(1, v.size() - 2);
            return v;
        }
    }
    return {};
}

QString glibcVersion()
{
    return QString::fromLatin1(gnu_get_libc_version());
}

} // namespace waydrover
