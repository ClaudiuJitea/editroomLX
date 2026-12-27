// editroom-lx: the editor, plus the headless tools the tests, syncs and benchmarks use.
#include "model/Codec.h"
#include "model/Json.h"
#include "model/Shortcuts.h"
#include <QJsonArray>
#include <QApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QTimer>
#include <QSettings>
#include <QMenuBar>
#include "ui/MainWindow.h"
#include "ui/Workspace.h"
#include "mcp/LocalMagic.h"
#include "mcp/MagicShow.h"
#include "mcp/MagicThinking.h"
#include <QPointer>
#include "analysis/MediaAnalyzer.h"
#include "mcp/MCPServer.h"
#include "model/Effects.h"
#include "Bench.h"
#include "SelfTest.h"
#include "ui/Updates.h"
#include "SingleInstance.h"
#include <QIcon>
#include "mcp/MCPTools.h"
#include "mcp/MagicButton.h"
#include <QLabel>
#include "mcp/MagicPopover.h"
#include <QFileInfo>
#include <QDir>
#include "ui/Theme.h"
#include "ui/SettingsDialog.h"
#include "model/Timecode.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
#include <chrono>
#include <thread>
#include "audio/AudioStream.h"
#include "rendering/GpuRenderer.h"
#include "ui/HdrScreens.h"
#include <QVulkanInstance>
#include <QWindow>

using namespace er;

static void log(const QString& s) { std::fprintf(stdout, "%s\n", s.toUtf8().constData()); std::fflush(stdout); }

/// `--roundtrip <in.room> [out.room]`: open, save, re-open; checks the result is semantically equal to the input.
static int roundtrip(const QString& in, const QString& out) {
    QFile f(in);
    if (!f.open(QIODevice::ReadOnly)) { log(QStringLiteral("ROUNDTRIP FAIL cannot read %1").arg(in)); return 1; }
    const QByteArray original = f.readAll();
    auto res = codec::decodeDocument(original);
    if (!res.document) { log(QStringLiteral("ROUNDTRIP FAIL %1: %2").arg(in, res.error)); return 1; }
    const QByteArray saved = codec::saveBytes(*res.document);
    auto again = codec::decodeDocument(saved);
    const bool reopened = again.document && *again.document == *res.document;
    const bool same = json::semanticallyEqual(QJsonDocument::fromJson(original).object(), QJsonDocument::fromJson(saved).object());
    const bool bytes = saved == original;
    if (!out.isEmpty()) {
        QFile o(out);
        if (o.open(QIODevice::WriteOnly)) o.write(saved);
    }
    log(QStringLiteral("ROUNDTRIP %1 %2 reopened=%3 semantic=%4 bytes=%5")
            .arg(reopened && same ? "OK" : "FAIL", in, reopened ? "true" : "false", same ? "true" : "false", bytes ? "true" : "false"));
    return reopened && same ? 0 : 1;
}


/// Keys each Codable type writes, from instances with every optional set: `SCHEMA <Type> <key,key…>`.
/// scripts/parity-diff.py compares these with the stored properties of the Swift structs.
static int dumpSchema() {
    Project p;
    p.hdr = true;
    MediaAsset a; a.relativePath = ""; a.playablePath = ""; a.bookmark = QByteArray("x");
    Clip c; c.assetID = newUuid(); c.fadeInCurve = FadeCurve::linear; c.fadeOutCurve = FadeCurve::linear; c.linkID = newUuid();
    c.grade = ColorGrade(); c.grade->look = "Mono"; c.transform = ClipTransform(); c.transform->zoom = ZoomMove();
    c.transitionIn = Transition(); c.freeze = true; c.reversedFrom = ReverseSource(); c.reversed = true; c.ramp = SpeedRamp();
    c.captioned = true; c.recording = 1;
    // 1.3.7: the effects, a title's outline, shadow and tracking, a LUT's log input, animated pans, a zoom's start.
    c.mask = ClipMask(); c.greenScreen = ChromaKey(); c.dropShadow = TextShadow(); c.hueSaturation = HueSaturation();
    c.levels = LevelsAdjust(); c.grain = FilmGrain(); c.blend = ClipBlend(); c.voiceIsolation = VoiceIsolation(); c.eq = Equalizer();
    c.text.outline = TextOutline(); c.text.shadow = TextShadow(); c.text.tracking = 5;
    c.grade->lookIsLog = true;
    c.transform->xMove = AxisMove(); c.transform->yMove = AxisMove(); c.transform->zoom->from = 1.5;
    p.videoTracks[0].duckUnder = newUuid();
    p.videoTracks[0].name = QStringLiteral("Main");
    p.clips = {c}; p.assets = {a};
    p.exportName = ""; p.exportDir = ""; p.markers = std::vector<Marker>{Marker()}; p.inPoint = 0; p.outPoint = 1;
    p.magicHistory = std::vector<MagicHistoryEntry>{MagicHistoryEntry()}; p.captions = CaptionTrack();
    {
        CaptionStyle& cs = p.captions->style;
        cs.fontName = QStringLiteral("Inter"); cs.bold = false; cs.tracking = 5; cs.shadow = TextShadow();
        cs.align = CaptionAlign::left; cs.x = 0.2; cs.reveal = true;
    }
    CaptionFix fix; fix.merged = true;
    p.captionFixes = std::map<Uuid, std::vector<CaptionFix>>{{newUuid(), {fix}}};
    MediaFolder f; f.relativePath = ""; f.bookmark = QByteArray("x");
    p.folders = std::vector<MediaFolder>{f}; p.hiddenMedia = std::vector<QString>{""};
    const QJsonObject doc = codec::encode(SavedDocument{1, p, {}});
    auto keys = [](const QJsonObject& o) { QStringList k = o.keys(); std::sort(k.begin(), k.end()); return k.join(u','); };
    auto line = [&](const char* type, const QJsonObject& o) { log(QStringLiteral("SCHEMA %1 %2").arg(QLatin1String(type), keys(o))); };
    const QJsonObject po = doc.value("project").toObject();
    const QJsonObject co = po.value("clips").toArray().first().toObject();
    const QJsonObject cap = po.value("captions").toObject();
    line("SavedDocument", doc);
    line("Project", po);
    line("Track", po.value("videoTracks").toArray().first().toObject());
    line("Clip", co);
    line("RGBA", co.value("color").toObject());
    line("TextStyle", co.value("text").toObject());
    line("ColorGrade", co.value("grade").toObject());
    line("WheelPoint", co.value("grade").toObject().value("shadows").toObject());
    line("ClipTransform", co.value("transform").toObject());
    line("ZoomMove", co.value("transform").toObject().value("zoom").toObject());
    line("Transition", co.value("transitionIn").toObject());
    line("ReverseSource", co.value("reversedFrom").toObject());
    line("SpeedRamp", co.value("ramp").toObject());
    line("MediaAsset", po.value("assets").toArray().first().toObject());
    line("Marker", po.value("markers").toArray().first().toObject());
    line("Entry", po.value("magicHistory").toArray().first().toObject());
    line("CaptionTrack", cap);
    line("CaptionStyle", cap.value("style").toObject());
    line("CaptionFix", po.value("captionFixes").toArray().at(1).toArray().first().toObject());
    line("MediaFolder", po.value("folders").toArray().first().toObject());
    Transcript t; t.words = {{0, 1, "x"}};
    const QJsonObject to = codec::encode(t);
    line("Transcript", to);
    line("Word", to.value("words").toArray().first().toObject());
    return 0;
}

/// `SHORTCUT <raw>|<group>|<inMenu>|<title>|<mac combos>`, the same fields scripts/parity-diff.py reads from Shortcuts.swift.
static int dumpShortcuts() {
    for (auto a : Shortcut::allCases()) {
        QStringList combos;
        for (const auto& k : Shortcut::defaults(a)) combos << k.macDisplay();
        log(QStringLiteral("SHORTCUT %1|%2|%3|%4|%5").arg(Shortcut::rawValue(a), Shortcut::group(a),
            Shortcut::inMenu(a) ? "menu" : "-", Shortcut::title(a), combos.join(u' ')));
    }
    return 0;
}

/// `--dump-menu`: the menus as `MENU` lines (title, shortcut, enabled), the same shape as the Mac's, for
/// scripts/parity-diff.py.
static int dumpMenu(er::MainWindow& w) {
    for (QAction* top : w.menuBar()->actions()) {
        log(QStringLiteral("MENU %1").arg(top->text()));
        if (!top->menu()) continue;
        for (QAction* a : top->menu()->actions()) {
            if (a->isSeparator()) { log(QStringLiteral("MENU    -")); continue; }
            QString text = a->text(), key = a->shortcut().toString();
            if (text.contains(u'\t')) { key = text.section(u'\t', 1); text = text.section(u'\t', 0, 0); }
            log(QStringLiteral("MENU    %1 [%2]%3").arg(text, key, a->isEnabled() ? QString() : QStringLiteral(" (off)")));
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    // `--mcp`: a go-between for an AI agent, with no window.
    for (int i = 1; i < argc; ++i) if (QByteArray(argv[i]) == "--mcp") return er::runMCPBridge(argc, argv);
    QStringList raw;
    for (int i = 0; i < argc; ++i) raw << QString::fromLocal8Bit(argv[i]);
    const bool headless = raw.contains(QStringLiteral("--version")) || raw.contains(QStringLiteral("--roundtrip")) ||
                          raw.contains(QStringLiteral("--dump-schema")) || raw.contains(QStringLiteral("--dump-shortcuts")) ||
                          raw.contains(QStringLiteral("--dump-mcp-tools"));
    // `--sound-delay`: the output Editroom plays to, and how long its sound takes to be heard (Bluetooth headphones
    // add 0.15–0.3 s), as the picture allows for it.
    if (raw.contains(QStringLiteral("--sound-delay"))) {
        er::AudioStream stream;
        stream.play(0);
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        std::printf("SOUND device=\"%s\" buffer=%.0f ms output=%.0f ms total=%.0f ms\n", qPrintable(stream.deviceName()),
                    (stream.outputLatency() - stream.sinkLatency()) * 1000, stream.sinkLatency() * 1000, stream.outputLatency() * 1000);
        stream.pause();
        return 0;
    }
    // `--hdr-screen`: whether the viewer can show an HDR project with the screen's headroom: the formats its window's
    // Vulkan surface offers (the window is made, not shown).
    if (raw.contains(QStringLiteral("--hdr-screen"))) {
        QGuiApplication app(argc, argv);
        QString why;
        auto gpu = er::GpuRenderer::create(false, &why);
        if (!gpu || !gpu->vkInstance()) {
            std::printf("HDR screen: no (no Vulkan device that can present%s)\n", why.isEmpty() ? "" : qPrintable(QStringLiteral(": ") + why));
            return 0;
        }
        QVulkanInstance vk;
        vk.setVkInstance(reinterpret_cast<VkInstance>(gpu->vkInstance()));
        if (!vk.create()) { std::printf("HDR screen: no (no Vulkan window surfaces)\n"); return 0; }
        QWindow window;
        window.setSurfaceType(QSurface::VulkanSurface);
        window.setVulkanInstance(&vk);
        window.resize(64, 64);
        window.create();
        void* surface = reinterpret_cast<void*>(QVulkanInstance::surfaceForWindow(&window));
        if (!surface || !gpu->setSurface(surface, 64, 64)) { std::printf("HDR screen: no (this device can't present to %s)\n", qPrintable(QGuiApplication::platformName())); return 0; }
        auto name = [](int f, int cs) {
            const char* format = f == VK_FORMAT_R16G16B16A16_SFLOAT ? "R16G16B16A16_SFLOAT" : f == VK_FORMAT_B8G8R8A8_UNORM ? "B8G8R8A8_UNORM"
                               : f == VK_FORMAT_R8G8B8A8_UNORM ? "R8G8B8A8_UNORM" : f == VK_FORMAT_B8G8R8A8_SRGB ? "B8G8R8A8_SRGB"
                               : f == VK_FORMAT_R8G8B8A8_SRGB ? "R8G8B8A8_SRGB" : f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? "A2B10G10R10_UNORM"
                               : f == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? "A2R10G10B10_UNORM" : nullptr;
            const char* space = cs == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ? "sRGB" : cs == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT ? "extended linear sRGB"
                              : cs == VK_COLOR_SPACE_HDR10_ST2084_EXT ? "HDR10 (PQ)" : cs == VK_COLOR_SPACE_BT2020_LINEAR_EXT ? "BT.2020 linear"
                              : cs == VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT ? "Display P3" : cs == VK_COLOR_SPACE_PASS_THROUGH_EXT ? "pass-through" : nullptr;
            return QStringLiteral("%1 in %2").arg(format ? QString::fromLatin1(format) : QString::number(f), space ? QString::fromLatin1(space) : QString::number(cs));
        };
        std::printf("Window system: %s; device: %s\n", qPrintable(QGuiApplication::platformName()), qPrintable(gpu->info().device));
        for (const auto& [f, cs] : gpu->surfaceFormats()) std::printf("  %s\n", qPrintable(name(f, cs)));
        const bool takes = gpu->screenHasHDR();
        std::printf("Desktop takes HDR frames: %s\n", takes ? "yes" : "no");
        bool any = false;
        for (QScreen* screen : QGuiApplication::screens()) {
            const bool on = er::HdrScreens::instance().on(screen);
            any = any || on;
            std::printf("Screen %s: HDR %s\n", qPrintable(screen->name()), on ? "on" : "off");
        }
        std::printf("HDR in the viewer: %s\n", takes && any ? "yes (an HDR project is shown with the screen's headroom)"
                    : takes ? "not now (turn HDR on for the screen in the desktop's display settings; until then an HDR project is shown as SDR)"
                            : "no (this desktop doesn't take HDR frames; an HDR project is shown as SDR)");
        gpu->setSurface(nullptr, 0, 0);
        return 0;
    }
    // `--bench`: drawing titles needs a GUI application, which runs offscreen here.
    if (const auto b = raw.indexOf(QStringLiteral("--bench")); b >= 0) {
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
        QGuiApplication app(argc, argv);
        QGuiApplication::setApplicationName(QStringLiteral("Editroom"));
        QGuiApplication::setOrganizationName(QStringLiteral("Editroom"));
        er::Theme::loadFonts();
        return er::runBench(b + 1 < raw.size() ? raw[b + 1] : QStringLiteral("bench-media"));
    }
    // `--selftest <mediaDir> <outDir>` and `--format-check <outDir> <file>…`: headless engine checks.
    const auto st = raw.indexOf(QStringLiteral("--selftest")), fc = raw.indexOf(QStringLiteral("--format-check"));
    if ((st >= 0 && st + 2 < raw.size()) || (fc >= 0 && fc + 2 < raw.size())) {
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
        QGuiApplication app(argc, argv);
        QGuiApplication::setApplicationName(QStringLiteral("Editroom"));
        QGuiApplication::setOrganizationName(QStringLiteral("Editroom"));
        er::Theme::loadFonts();
        er::prepareHardwareVideo();
        if (st >= 0) return er::runSelfTest(raw[st + 1], raw[st + 2]);
        return er::runFormatCheck(raw[fc + 1], raw.mid(fc + 2));
    }
    if (headless) {
        QCoreApplication app(argc, argv);
        QCoreApplication::setApplicationName(QStringLiteral("Editroom"));
        QCoreApplication::setOrganizationName(QStringLiteral("Editroom"));
        QCoreApplication::setApplicationVersion(QStringLiteral(EDITROOM_VERSION));
        const QStringList args = app.arguments();
        if (args.contains(QStringLiteral("--version"))) {
            log(QStringLiteral("EditroomLX %1 (Mac baseline %2)").arg(EDITROOM_VERSION, EDITROOM_MAC_BASELINE));
            return 0;
        }
        if (args.contains(QStringLiteral("--dump-schema"))) return dumpSchema();
        if (args.contains(QStringLiteral("--dump-shortcuts"))) return dumpShortcuts();
        if (args.contains(QStringLiteral("--dump-mcp-tools"))) {
            for (const auto& t : er::MCPTools::definitions()) log(QStringLiteral("TOOL ") + t.toObject().value("name").toString());
            return 0;
        }
        const auto i = args.indexOf(QStringLiteral("--roundtrip"));
        if (i + 1 < args.size()) return roundtrip(args[i + 1], i + 2 < args.size() ? args[i + 2] : QString());
        return 1;
    }
    // The viewer's Vulkan window is the one native child: its siblings stay ordinary widgets (on Wayland each native
    // widget is a subsurface, and with Qt drawing the title bar they ended up misplaced, the title bar drawn twice).
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Editroom"));
    QApplication::setOrganizationName(QStringLiteral("Editroom"));
    QApplication::setApplicationVersion(QStringLiteral(EDITROOM_VERSION));
    // The app's own name on the desktop (the launcher, its window and the dock): EditroomLX, with its own id, so it's
    // never taken for another Editroom. Settings and projects stay under "Editroom" (the Mac's names).
    QApplication::setApplicationDisplayName(QStringLiteral("EditroomLX"));
    QApplication::setDesktopFileName(QStringLiteral("editroomlx"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/editroom.png")));
    const QStringList args = app.arguments();
    // One Editroom at a time: a later launch hands its files to the running copy (test launches don't).
    const bool testing = args.contains(QStringLiteral("--open")) || args.contains(QStringLiteral("--screenshot")) ||
                         args.contains(QStringLiteral("--dump-menu")) || args.contains(QStringLiteral("--selftest"));
    er::SingleInstance single;
    if (!testing) {
        QStringList handed;
        for (qsizetype k = 1; k < args.size(); ++k)
            if (!args[k].startsWith(QLatin1String("--")) && args[k - 1] != QLatin1String("--seek") && args[k - 1] != QLatin1String("--library-width")) handed << args[k];
        if (er::SingleInstance::handOff(handed)) return 0;
        single.listen();
    }
    er::Theme::loadFonts();
    er::Theme::setCurrent(er::Theme::saved());
    er::Theme::apply();
    QApplication::setFont(er::Theme::font(13));
    er::Timecode::setCurrentStyle(QSettings().value(QLatin1String(er::Timecode::styleKey)).toString() == QLatin1String("simple") ? er::TimeStyle::simple : er::TimeStyle::timecode);
    const auto open = args.indexOf(QStringLiteral("--open"));
    // Test launches (`--open`, `--selftest`) open one tab and leave the saved tabs and sessions alone.
    const bool testLaunch = open >= 0 || args.contains(QStringLiteral("--selftest"));
    er::Workspace workspace(!testLaunch && !args.contains(QStringLiteral("--dump-menu")));
    // File › New, Open…, Open Recent: in tabs.
    er::EditorModel::newTabHandler() = [&workspace] { workspace.newTab(); };
    er::EditorModel::openHandler() = [&workspace](const QString& path) { workspace.open(path); };
    er::MainWindow window(workspace);
    er::Controller& first = window.controller();
    er::MCPTools::workspace() = &workspace;
    er::Controller::study = [](const QString& path, bool isImage, int orientation, bool song) { er::AnalysisWarmer::shared().warm(path, isImage, orientation, song); };
    er::Controller::studyAgain = [](const QString& path) { er::AnalysisWarmer::shared().forget(path); };
    QObject::connect(&app, &QCoreApplication::aboutToQuit, [] { er::AnalysisWarmer::shared().stop(); });
    er::MCPServer mcp(first);
    mcp.setEnabled(QSettings().value(QStringLiteral("agentsEnabled"), true).toBool());
    mcp.start();
    er::MagicAgent agent(first, mcp);
    // While Magic works on the tab in front, it stays in front.
    er::Workspace::lockedCheck() = [&agent, &window] {
        return agent.running() || er::MagicShow::running() || er::MagicThinking::current() || er::LocalMagic::of(window.controller()).busy();
    };
    // Only the tab in front talks to the AI apps.
    QObject::connect(&window, &er::MainWindow::controllerChanged, &window, [&mcp, &agent](er::Controller& c) {
        mcp.setController(c);
        agent.setController(c);
    });
    er::SettingsDialog::agentApps() = {
        {QStringLiteral("Claude"), [] { return !er::MagicAgent::cli(er::MagicAgent::Kind::claude).isEmpty(); },
         [] { return er::AgentConnect::claudeCodeConnected(); }, er::AgentConnect::connectClaudeCode, er::AgentConnect::disconnectClaudeCode,
         QStringLiteral("Adds EditroomLX to Claude Code for all your projects."), QStringLiteral("Connected. New Claude Code sessions can edit here."),
         QStringLiteral("claude"), QStringLiteral("Claude Code"), QStringLiteral("Claude"), QStringLiteral("https://claude.com/claude-code"), {}, {}},
        {QStringLiteral("ChatGPT"), [] { return !er::MagicAgent::cli(er::MagicAgent::Kind::chatgpt).isEmpty(); },
         [] { return er::AgentConnect::codexConnected(); }, er::AgentConnect::connectCodex, er::AgentConnect::disconnectCodex,
         QStringLiteral("Adds EditroomLX to Codex."), QStringLiteral("Connected. ChatGPT can edit here, and Magic can use it."),
         QStringLiteral("chatgpt"), QStringLiteral("Codex"), QStringLiteral("ChatGPT"), QStringLiteral("https://developers.openai.com/codex/cli"), {}, {}},
        // Gemini through Antigravity (its MCP servers file), with your Google plan; Magic runs its CLI, `agy`.
        {QStringLiteral("Gemini"),
         [] { return !er::MagicAgent::cli(er::MagicAgent::Kind::gemini).isEmpty() || QFileInfo::exists(QDir::homePath() + QStringLiteral("/.gemini")); },
         [] { return er::AgentConnect::antigravityConnected(); }, er::AgentConnect::connectAntigravity, er::AgentConnect::disconnectAntigravity,
         QStringLiteral("Adds EditroomLX to Antigravity."), QStringLiteral("Connected. Gemini can edit here, and Magic can use it."),
         QStringLiteral("gemini"), QStringLiteral("Antigravity"), QStringLiteral("Google"), QStringLiteral("https://antigravity.google/download"),
         [] { return !er::MagicAgent::cli(er::MagicAgent::Kind::gemini).isEmpty(); }, QStringLiteral("https://antigravity.google/product/antigravity-cli")},
    };
    // Add Model… in the Magic panel: Settings › Magic.
    er::MagicPopover::openMagicSettings() = [&window] {
        QSettings().setValue(QStringLiteral("settingsTab"), QStringLiteral("magic"));
        window.showSettings();
    };
    er::SettingsDialog::server() = {
        [&mcp] { return mcp.enabled(); },
        [&mcp](bool on) { mcp.setEnabled(on); QSettings().setValue(QStringLiteral("agentsEnabled"), on); },
        [&mcp] { return mcp.problem(); },
        [&mcp] {
            std::vector<er::MCPServer::Client> list;
            for (const auto& [id, c] : mcp.clients()) if (c.lastSeen.secsTo(QDateTime::currentDateTime()) < 60) list.push_back(c);
            std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.lastSeen > b.lastSeen; });
            QStringList names;
            for (const auto& c : list) names << c.name;
            return names;
        },
        [&mcp] { return mcp.endpoint(); },
    };
    // The Magic button: opens the panel under it; names who's working, with Stop, while Magic runs.
    auto* magicButton = new er::MagicButton(agent);
    magicButton->setController(window.controller());
    window.setMagicButton(magicButton, magicButton->statusLabel());
    QObject::connect(&window, &er::MainWindow::controllerChanged, magicButton, [magicButton](er::Controller& c) { magicButton->setController(c); });
    QPointer<er::MagicPopover> popover;
    auto openMagic = [&window, &agent, &popover, magicButton] {
        if (popover) { popover->close(); return; }
        auto* pop = new er::MagicPopover(window.controller(), agent, &window);
        pop->setAttribute(Qt::WA_DeleteOnClose);
        popover = pop;
        pop->popUp(magicButton);
    };
    QObject::connect(magicButton, &er::MagicButton::openRequested, &window, openMagic);
    QObject::connect(&window, &er::MainWindow::magicRequested, &window, openMagic);
    // The Magic panel belongs to the tab it was opened over.
    QObject::connect(&workspace, &er::Workspace::aboutToSwitch, &window, [&popover] { if (popover) popover->close(); });
    if (args.contains(QStringLiteral("--dump-menu"))) return dumpMenu(window);
    QStringList files;
    // Files to open: every argument that isn't a flag or a flag's value.
    static const QStringList takesValue = {QStringLiteral("--open"), QStringLiteral("--screenshot"), QStringLiteral("--seek"), QStringLiteral("--library-width")};
    for (qsizetype k = 1; k < args.size(); ++k) if (!args[k].startsWith(QLatin1String("--")) && !takesValue.contains(args[k - 1])) files << args[k];
    if (open >= 0 && open + 1 < args.size()) {
        window.controller().model().open(args[open + 1]);
    } else if (!files.isEmpty()) {
        // Files that opened Editroom: projects in tabs; media in a new tab unless the one in front is empty.
        workspace.openFromOutside(files, true);
    }
    QObject::connect(&single, &er::SingleInstance::opened, &window, [&workspace, &window](const QStringList& opened) {
        workspace.openFromOutside(opened, false);
        if (window.isMinimized()) window.showNormal();
        window.raise();
        window.activateWindow();
    });
    // The first launch fills the screen (Wayland doesn't let clients place windows; maximised is closest).
    QSettings s;
    if (!s.value(QStringLiteral("launchedBefore")).toBool()) {
        s.setValue(QStringLiteral("launchedBefore"), true);
        window.showMaximized();
    } else {
        window.show();
    }
    // Automatic update checks, if turned on in Settings › Updates (once a day at most), a little after starting.
    if (!testing) QTimer::singleShot(5000, &window, [&window] { er::Updates::shared().checkIfDue(&window); });
    // `--screenshot <file.png> [--seek t]` (testing): the window as drawn, after things have loaded.
    if (const auto sh = args.indexOf(QStringLiteral("--screenshot")); sh >= 0 && sh + 1 < args.size()) {
        const QString out = args[sh + 1];
        const auto sk = args.indexOf(QStringLiteral("--seek"));
        const double seekTo = sk >= 0 && sk + 1 < args.size() ? args[sk + 1].toDouble() : -1;
        if (!window.isVisible()) window.show();
        window.resize(1480, 940);
        QTimer::singleShot(1500, &window, [&window, seekTo] { if (seekTo >= 0) window.controller().model().seek(seekTo); });
        QTimer::singleShot(4500, &window, [&window, out] { window.grab().save(out); QApplication::quit(); });
    }
    return app.exec();
}
