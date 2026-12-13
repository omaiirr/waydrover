// Native unit tests for the Waydrover core (no GUI, no display needed).
#include "app_core.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <iostream>

using namespace waydrover;

static int failures = 0;
static int checks = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        ++checks;                                                              \
        if (!(cond)) {                                                         \
            ++failures;                                                        \
            std::cerr << "FAIL: " << msg << " (" << __FILE__ << ":" << __LINE__ \
                      << ")\n";                                                \
        }                                                                      \
    } while (0)

static Candidate makeCand(const QString &id, const QString &binary,
                          const QString &name = QString())
{
    Candidate c;
    c.id = id;
    c.binary = binary;
    c.name = name.isEmpty() ? id : name;
    c.trigger = "74";
    return c;
}

static QString readAll(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(f.readAll());
}

static bool writeFile(const QString &path, const QString &text)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    f.write(text.toUtf8());
    return true;
}

int main(int argc, char *argv[])
{
    // Several core paths (findShimPath, QStandardPaths) require a
    // QCoreApplication instance; without one, applicationFilePath()
    // returns empty on some Qt versions (e.g. Ubuntu's) and
    // buildLaunchPlan() short-circuits before populating the env.
    QCoreApplication app(argc, argv);

    // classification
    CHECK(classifyClient({"discord-phoenix", "Discord Phoenix"}) == "phoenix",
          "phoenix before discord");
    CHECK(classifyClient({"sunbird"}) == "phoenix-sunbird",
          "sunbird script entry is phoenix-sunbird");
    CHECK(classifyClient({"com.discord.libdiscord.desktop", "Discord",
                          "sunbird %U"}) == "phoenix-sunbird",
          "libdiscord/sunbird entry is phoenix-sunbird");
    CHECK(classifyClient({"com.discord.libdiscord.desktop", "Discord",
                          "\"/opt/discord-phoenix/bin/discord-phoenix\" %U"})
              == "phoenix",
          "libdiscord/phoenix-binary entry is phoenix");
    CHECK(classifyClient({"DiscordCanary"}) == "discord-canary", "canary");
    CHECK(classifyClient({"vesktop"}) == "vesktop", "vesktop");
    CHECK(classifyClient({"Equibop"}) == "equibop", "equibop");
    CHECK(classifyClient({"Discord"}) == "discord", "discord");
    CHECK(classifyClient({"Qt V4L2 test Utility", "/usr/bin/qv4l2"}).isEmpty(),
          "unrelated test utility is not PTB");
    CHECK(classifyClient({"Firefox"}).isEmpty(), "firefox is nothing");

    // selection parsing
    {
        std::vector<Candidate> cands = {
            makeCand("phoenix", "/usr/bin/discord-phoenix"),
            makeCand("discord", "/usr/bin/discord"),
            makeCand("vesktop", "/opt/vesktop/vesktop"),
        };
        QString err;
        auto byNumber = parseSelection("1,3", cands, &err);
        CHECK(byNumber && byNumber->size() == 2
                  && cands.at(byNumber->at(0)).id == "phoenix"
                  && cands.at(byNumber->at(1)).id == "vesktop",
              "numeric subset 1,3");
        auto byId = parseSelection("vesktop", cands, &err);
        CHECK(byId && byId->size() == 1 && byId->at(0) == 2, "id subset");
        auto all = parseSelection("all", cands, &err);
        CHECK(all && all->size() == 3, "all");
        auto none = parseSelection("", cands, &err);
        CHECK(none && none->empty(), "empty = none");
        CHECK(!parseSelection("9", cands, &err), "out of range rejected");
        CHECK(!parseSelection("teamspeak", cands, &err), "unknown id rejected");
    }

    QTemporaryDir td;
    CHECK(td.isValid(), "temp dir");

    // desktop candidate (quoted path, field code)
    {
        const QString binary = td.path() + "/discord-phoenix";
        CHECK(writeFile(binary, "#!/bin/sh\n"), "write fake binary");
        QFile::setPermissions(binary, QFileDevice::ReadOwner
                                      | QFileDevice::WriteOwner
                                      | QFileDevice::ExeOwner);
        const QString desktop = td.path() + "/discord-phoenix.desktop";
        CHECK(writeFile(desktop,
                        "[Desktop Entry]\nType=Application\n"
                        "Name=Discord Phoenix\n"
                        "Exec=\"" + binary + "\" %U\nIcon=discord-phoenix\n"),
              "write desktop");
        auto cand = candidateFromDesktop(desktop);
        CHECK(cand.has_value(), "desktop candidate parsed");
        if (cand) {
            CHECK(cand->id == "phoenix", "desktop candidate id");
            CHECK(cand->binary == binary, "desktop candidate binary (space-safe quoting)");
            CHECK(cand->trigger == "74", "phoenix trigger");
        }
    }

    // waydrover-installed override resolves back to the client binary
    {
        const QString binary = td.path() + "/discord-phoenix";
        const QString desktop = td.path() + "/com.discord.libdiscord.desktop";
        CHECK(writeFile(desktop,
                        "[Desktop Entry]\nType=Application\nName=Discord\n"
                        "Exec=\"/x/.local/share/waydrover/waydrover\" run --exe \""
                            + binary + "\" --trigger 74\nX-WayDrover=true\n"),
              "write override desktop");
        auto cand = candidateFromDesktop(desktop);
        CHECK(cand && cand->binary == binary && cand->id == "phoenix",
              "waydrover override resolves to client binary");
    }

    // waydrover override passthrough (-- <args> %U) parses back to extraArgs
    {
        const QString binary = td.path() + "/vesktop-real2";
        CHECK(writeFile(binary, "ELF"), "write fake binary for override test");
        const QString desktop = td.path() + "/vesktop-override.desktop";
        CHECK(writeFile(desktop,
                        "[Desktop Entry]\nType=Application\nName=Vesktop\n"
                        "Exec=\"/x/.local/share/waydrover/waydrover\" run --exe \""
                            + binary
                            + "\" --trigger first -- --enable-low-end-device-mode"
                              " --js-flags=--max-old-space-size=512 %U\n"
                              "X-WayDrover=true\n"),
              "write override desktop with passthrough");
        auto cand = candidateFromDesktop(desktop);
        CHECK(cand && cand->extraArgs.contains("--enable-low-end-device-mode")
                  && cand->extraArgs.contains("--js-flags=--max-old-space-size=512")
                  && !cand->extraArgs.contains("%U"),
              "override passthrough becomes extraArgs (field code dropped)");
    }

    // manual candidate
    {
        const QString binary = td.path() + "/my discord clone";
        CHECK(writeFile(binary, "#!/bin/sh\n"), "write spaced binary");
        QFile::setPermissions(binary, QFileDevice::ExeOwner | QFileDevice::ReadOwner
                                          | QFileDevice::WriteOwner);
        auto cand = manualCandidate(binary, QString());
        CHECK(cand && cand->binary == binary, "manual candidate with spaces");
        QString err;
        CHECK(!manualCandidate("/nonexistent/client-binary", QString(), &err),
              "missing manual path rejected");
    }

    // desktop rewrite + quoting
    {
        const QString original =
            "[Desktop Entry]\nType=Application\nName=Vesktop\n"
            "Exec=/opt/vesktop/vesktop %U\nIcon=vesktop\n";
        const QStringList tokens = {
            "/home/x/.local/share/waydrover/waydrover", "run", "--exe",
            "/home/x/linux drover/vesktop", "--trigger", "first"};
        const QString out = rewriteDesktopEntry(original, tokens);
        CHECK(out.contains("X-WayDrover=true"), "rewrite tags entry");
        CHECK(!out.contains("Exec=/opt/vesktop/vesktop %U"), "rewrite replaces Exec");
        CHECK(out.contains("\"/home/x/linux drover/vesktop\""),
              "rewrite quotes spaced path");
        CHECK(out.count("Exec=") == 1, "exactly one Exec line");
        CHECK(desktopQuote("%U") == "%U", "field code %U preserved verbatim");
        CHECK(desktopQuote("%u") == "%u", "field code %u preserved verbatim");
    }

    // dedupe: wrapper script + sunbird launcher
    {
        const QString real = td.path() + "/vesktop";
        CHECK(writeFile(real, "ELF"), "write real binary");
        const QString wrapper = td.path() + "/vesktop-wrap";
        CHECK(writeFile(wrapper, "#!/bin/sh\nexec " + real + " \"$@\"\n"),
              "write wrapper");
        auto wrapCand = makeCand("vesktop", wrapper);
        wrapCand.extraArgs = {"--enable-low-end-device-mode"};
        wrapCand.desktopPath = "/home/x/vesktop.desktop";
        wrapCand.desktopId = "vesktop.desktop";
        std::vector<Candidate> cands = {wrapCand, makeCand("vesktop", real)};
        cands.at(0).extraArgs = {"--enable-low-end-device-mode"};
        auto out = dedupeCandidates(cands);
        CHECK(out.size() == 1 && out.front().binary == real,
              "wrapper script dropped for real binary");
        CHECK(out.front().extraArgs.contains("--enable-low-end-device-mode"),
              "extra Exec args survive wrapper dedupe");
    }
    {
        auto direct = makeCand("phoenix", "/opt/discord-phoenix/bin/discord-phoenix");
        auto launcher = makeCand("phoenix-sunbird",
                                 "/home/x/.local/share/sunbird/sunbird");
        launcher.desktopPath = "/home/x/sunbird.desktop";
        launcher.desktopId = "sunbird.desktop";
        auto out = dedupeCandidates({launcher, direct});
        CHECK(out.size() == 2, "sunbird kept as separate entry from direct phoenix");
        bool haveSunbird = false, haveDirect = false;
        for (const auto &c : out) {
            haveSunbird = haveSunbird || c.id == "phoenix-sunbird";
            haveDirect = haveDirect || c.id == "phoenix";
        }
        CHECK(haveSunbird && haveDirect, "both phoenix ids present after dedupe");
    }

    // config round-trip + proxy normalization
    {
        const QString cfgPath = td.path() + "/waydrover.ini";
        CHECK(writeFile(cfgPath,
                        "[drover]\nproxy = socks5://u:p@127.0.0.1:1080\n"
                        "trigger = first\ndelay_ms = 25\n"),
              "write config");
        Config cfg = loadConfig(cfgPath);
        CHECK(cfg.trigger == "first" && cfg.delayMs == 25, "config parsed");
        CHECK(normalizeProxy(cfg.proxy) == "socks5://u:p@127.0.0.1:1080",
              "proxy preserved");
        CHECK(normalizeProxy("127.0.0.1:1080") == "http://127.0.0.1:1080",
              "proxy scheme added");
        CHECK(normalizeProxy("direct").isEmpty(), "direct = no proxy");
        CHECK(normalizeProxy("https://h:443") == "http://h:443",
              "https downgraded to http");
        // credentials must be percent-encoded for --proxy-server
        CHECK(normalizeProxy("http://user:p@ss@127.0.0.1:1080")
                  == "http://user:p%40ss@127.0.0.1:1080",
              "proxy password @ encoded");
        CHECK(normalizeProxy("socks5://u:p:ss@h:1080")
                  == "socks5://u:p%3Ass@h:1080",
              "proxy password : encoded");
        CHECK(normalizeProxy("http://user:p%40ss@h:1080")
                  == "http://user:p%40ss@h:1080",
              "already-encoded proxy password preserved");
        CHECK(normalizeProxy("http://user:p ss@h:1080")
                  == "http://user:p%20ss@h:1080",
              "proxy password space encoded");
        CHECK(normalizeProxy("user:p@ss@127.0.0.1:1080")
                  == "http://user:p%40ss@127.0.0.1:1080",
              "scheme-less credentialed proxy encoded");
    }

    // manual sunbird script: id + gate binary parsed from discord='...'
    {
        const QString script = td.path() + "/sunbird";
        CHECK(writeFile(script,
                        "#!/bin/sh\ndiscord='" + td.path()
                            + "/discord-phoenix'\nexec \"$discord\" \"$@\"\n"),
              "write fake sunbird script");
        QFile::setPermissions(script, QFileDevice::ExeOwner | QFileDevice::ReadOwner
                                          | QFileDevice::WriteOwner);
        auto cand = manualCandidate(script, QString());
        CHECK(cand && cand->id == "phoenix-sunbird", "manual sunbird id");
        CHECK(cand && cand->gateBinary.endsWith("/discord-phoenix"),
              "manual sunbird gate binary parsed");
        if (cand) {
            Config cfg;
            cfg.path = td.path() + "/waydrover.ini";
            LaunchPlan plan = buildLaunchPlan(*cand, cfg, QString(), {});
            CHECK(plan.env.value("WAYDROVER_EXE").endsWith("/discord-phoenix"),
                  "launch env WAYDROVER_EXE uses gate binary");
            CHECK(plan.env.value("DROVER_EXE").endsWith("/discord-phoenix"),
                  "launch env DROVER_EXE uses gate binary");
        }
    }

    // installed-for-binary lookup (drives the GUI's installed badge)
    {
        const QString binary = td.path() + "/discord-phoenix";
        CHECK(writeFile(binary, "ELF"), "write binary for installed check");
        const QString savedXdg = qEnvironmentVariable("XDG_DATA_HOME");
        const QString fakeXdg = td.path() + "/xdgdata";
        qputenv("XDG_DATA_HOME", fakeXdg.toUtf8());
        QDir().mkpath(installedDirPath());
        CHECK(!isInstalledForBinary(binary), "not installed before manifest");
        CHECK(writeFile(installedDirPath() + "/installed.json",
                        "{\"desktop_files\": [{\"path\": \"/x/y.desktop\","
                        " \"client\": \"phoenix\", \"binary\": \"" + binary
                            + "\"}]}"),
              "write manifest");
        CHECK(isInstalledForBinary(binary), "installed per manifest");
        CHECK(!isInstalledForBinary("/usr/bin/something-else"),
              "other binary not installed");
        if (savedXdg.isEmpty())
            qunsetenv("XDG_DATA_HOME");
        else
            qputenv("XDG_DATA_HOME", savedXdg.toUtf8());
    }

    // install round-trip: same-path local desktop entry keeps its extra
    // args + %U, backs up the original, uninstall restores it verbatim
    {
        const QString savedXdg = qEnvironmentVariable("XDG_DATA_HOME");
        const QString fakeXdg = td.path() + "/xdgdata2";
        const QString apps = fakeXdg + "/applications";
        QDir().mkpath(apps);
        qputenv("XDG_DATA_HOME", fakeXdg.toUtf8());
        const QString binary = td.path() + "/vesktop-real";
        CHECK(writeFile(binary, "ELF"), "write fake vesktop binary");
        const QString desktop = apps + "/vesktop.desktop";
        const QString original =
            "[Desktop Entry]\nName=Vesktop\n"
            "Exec=vesktop --enable-low-end-device-mode %U\nIcon=vesktop\n";
        CHECK(writeFile(desktop, original), "write local vesktop desktop");
        auto fakeShim = td.path() + "/drover.so";
        CHECK(writeFile(fakeShim, "fake"), "write fake shim");
        auto cand = makeCand("vesktop", binary);
        cand.trigger = "first";
        cand.desktopPath = desktop; // same path as the install target
        cand.desktopId = "vesktop.desktop";
        cand.extraArgs = {"--enable-low-end-device-mode"};
        InstallResult res = installTo({cand}, "/bin/true", fakeShim, QString());
        CHECK(res.error.isEmpty() && res.installed.size() == 1,
              "install same-path entry");
        const QString installed = readAll(desktop);
        CHECK(installed.contains("X-WayDrover=true"), "installed entry tagged");
        CHECK(installed.contains("--enable-low-end-device-mode"),
              "installed entry keeps client extra args");
        CHECK(installed.contains(" %U"), "installed entry keeps %U field code");
        CHECK(QFileInfo::exists(desktop + ".waydrover-backup"),
              "original entry backed up");
        // reinstall over our own override: backup pointer must survive
        InstallResult res2 = installTo({cand}, "/bin/true", fakeShim, QString());
        CHECK(res2.error.isEmpty(), "reinstall over own override");
        CHECK(readAll(installedDirPath() + "/installed.json")
                  .contains("waydrover-backup"),
              "manifest keeps backup pointer across reinstall");
        // simulate a reinstall that lost the passthrough args (older
        // builds rewrote Exec=... -- %U): install must recover the
        // client's original args from the backup entry.
        CHECK(writeFile(desktop,
                        "[Desktop Entry]\nName=Vesktop\nExec=/x/waydrover run --exe "
                            + binary
                            + " --trigger first -- %U\nX-WayDrover=true\n"),
              "write flag-less override");
        cand.extraArgs.clear();
        InstallResult res3 = installTo({cand}, "/bin/true", fakeShim, QString());
        CHECK(res3.error.isEmpty(), "reinstall after flag loss");
        CHECK(readAll(desktop).contains("--enable-low-end-device-mode"),
              "passthrough args recovered from backup entry");
        UninstallResult un = uninstallFrom({"vesktop"}, false);
        CHECK(un.restored.size() == 1, "uninstall restores backup");
        CHECK(readAll(desktop) == original,
              "restored entry is the original verbatim");
        if (savedXdg.isEmpty())
            qunsetenv("XDG_DATA_HOME");
        else
            qputenv("XDG_DATA_HOME", savedXdg.toUtf8());
    }

    // preload-safe path for a spaced source path
    {
        const QString spacedDir = td.path() + "/linux drover";
        QDir().mkpath(spacedDir);
        const QString src = spacedDir + "/drover.so";
        CHECK(writeFile(src, "fake-shim"), "write shim in spaced dir");
        const QString safe = preloadSafeShimPath(src);
        CHECK(!safe.contains(QLatin1Char(' ')) && !safe.contains(QLatin1Char(':')),
              "preload-safe path has no whitespace/colon");
        CHECK(QFileInfo::exists(safe), "preload-safe copy exists");
    }

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
