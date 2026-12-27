// The README's screenshots, staged in the Grey theme: the editor with a cut, the video scopes, the grade, effects, sound, keyframes and title inspectors,
// Magic (the box, the thinking scene, the cursors), Settings and Export. Run by scripts/make-readme-shots.sh, which
// makes the demo footage first; skipped without ER_SHOTS and ER_README_MEDIA.
#include "mcp/MCPServer.h"
#include "mcp/MagicAgent.h"
#include "mcp/MagicPlan.h"
#include "mcp/LocalPlanners.h"
#include "mcp/MagicPopover.h"
#include "mcp/MagicShow.h"
#include "mcp/MagicThinking.h"
#include "ui/Controller.h"
#include "ui/ExportDialog.h"
#include "ui/MainWindow.h"
#include "ui/SettingsDialog.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QDir>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QFile>
#include "model/Codec.h"
#include <QTest>

using namespace er;

class TestReadme : public QObject {
    Q_OBJECT
    QString shots, media;
    std::unique_ptr<Workspace> ws;
    std::unique_ptr<MainWindow> w;
    Controller* c = nullptr;
    std::map<QString, MediaAsset> assets;
    QTemporaryDir projects;
    Uuid graded, title, effected, panned, voiced;

    void settle(int ms = 400) { QTest::qWait(ms); }
    void save(QWidget* widget, const char* name) { widget->grab().save(shots + u'/' + QLatin1String(name) + QStringLiteral(".png")); }

private slots:
    void initTestCase() {
        shots = qEnvironmentVariable("ER_SHOTS");
        media = qEnvironmentVariable("ER_README_MEDIA");
        if (shots.isEmpty() || media.isEmpty()) QSKIP("Run scripts/make-readme-shots.sh");
        QStandardPaths::setTestModeEnabled(true);
        QSettings().clear();
        QCoreApplication::setApplicationVersion(QStringLiteral(ER_VERSION));
        Theme::loadFonts();
        Theme::setCurrent(AppTheme::grey);
        Theme::apply();
        ws = std::make_unique<Workspace>(false);
        w = std::make_unique<MainWindow>(*ws);
        c = &w->controller();
        w->resize(1600, 1000);
        w->show();
        QVERIFY(QTest::qWaitForWindowExposed(w.get()));
        for (const char* f : {"Desert.mp4", "Highway.mp4", "Trail.mp4", "Jump.mp4", "Soundtrack.wav"}) {
            auto a = c->media().importFile(media + u'/' + QLatin1String(f));
            QVERIFY2(a, f);
            assets[QLatin1String(f)] = *a;
            c->model().changeLibrary([&](Project& p) { p.assets.push_back(*a); });
        }
        // Track names (1.2).
        c->model().mutate([&](Project& p) {
            p.videoTracks[0].name = QStringLiteral("Shots");
            p.videoTracks[1].name = QStringLiteral("Titles");
            p.audioTracks[0].name = QStringLiteral("Sound");
            p.audioTracks[1].name = QStringLiteral("Music");
        });
        // A short cut: four shots on V1 with their sound, a dissolve, a graded shot, a title, music under it.
        c->model().mutate([&](Project& p) {
            p.clips.clear();
            const Uuid v1 = p.videoTracks[0].id, v2 = p.videoTracks[1].id, a1 = p.audioTracks[0].id, a2 = p.audioTracks[1].id;
            double t = 0;
            int k = 0;
            for (const char* f : {"Desert.mp4", "Highway.mp4", "Trail.mp4", "Jump.mp4"}) {
                const MediaAsset& a = assets[QLatin1String(f)];
                const Uuid link = newUuid();
                Clip v(v1, ClipKind::video, t, 3.0, 1.0);
                v.assetID = a.id;
                v.linkID = link;
                if (k == 1) v.transitionIn = Transition{TransitionKind::dissolve, 0.6, {}};
                if (k == 2) {
                    // 1.2–1.3's picture effects: a feathered, rounded mask (its handles show in the viewer), warmer
                    // greens and a touch more contrast in Levels.
                    ClipMask m; m.width = 0.62; m.height = 0.7; m.feather = 40; m.corners = 30; v.mask = m;
                    HueSaturation hs;
                    hs.shifts[HueSaturation::Range::master].saturation = 12;
                    hs.shifts[HueSaturation::Range::greens].hue = -12;
                    v.hueSaturation = hs;
                    LevelsAdjust lv; lv.black = 12; lv.white = 238; lv.midtones = 1.1; v.levels = lv;
                    effected = v.id;
                }
                if (k == 3) {
                    // An X move: a pan across the frame over the clip.
                    ClipTransform tr; tr.scale = 1.35; tr.x = 0.12;
                    tr.xMove = AxisMove::starter(ZoomMove::Mode::zoomIn, -0.12, 3.0);
                    v.transform = tr;
                    panned = v.id;
                }
                if (k == 0) {
                    ColorGrade g; g.look = QStringLiteral("Teal and orange"); g.contrast = 12; g.saturation = 10; v.grade = g; graded = v.id;
                    // 1.2–1.3's effects: a little film grain, and Voice Isolation on its sound.
                    FilmGrain grain; grain.amount = 25; v.grain = grain;
                }
                Clip s(a1, ClipKind::audio, t, 3.0, 1.0);
                s.assetID = a.id;
                s.linkID = link;
                s.gainDB = -14;
                if (k == 0) {
                    s.voiceIsolation = VoiceIsolation();
                    Equalizer eq; eq.bass = -2; eq.mid = 3; eq.treble = 2; eq.cutRumble = true; s.eq = eq;
                    voiced = s.id;
                }
                p.clips.push_back(v);
                p.clips.push_back(s);
                t += 3.0;
                ++k;
            }
            Clip text(v2, ClipKind::text, 0.4, 2.6);
            text.text.string = QStringLiteral("EditroomLX");
            text.text.size = 130;
            text.fadeIn = 0.4;
            text.fadeOut = 0.5;
            title = text.id;
            p.clips.push_back(text);
            Clip music(a2, ClipKind::audio, 0, 12);
            music.assetID = assets[QStringLiteral("Soundtrack.wav")].id;
            music.fadeOut = 1.5;
            music.gainDB = -2;
            p.clips.push_back(music);
            Marker m;
            m.time = 6.0;
            m.name = QStringLiteral("Beat drop");
            if (!p.markers) p.markers.emplace();
            p.markers->push_back(m);
        });
        c->model().zoomToFit();
        // Tabs (1.1): this cut saved as "Road Trip" in front, two more projects open behind it.
        QVERIFY(c->model().writeTo(projects.filePath(QStringLiteral("Road Trip.room"))));
        for (const char* name : {"Interview", "Product Teaser"}) {
            Project q;
            Clip solid(q.videoTracks[0].id, ClipKind::solid, 0, 5);
            q.clips = {solid};
            QFile f(projects.filePath(QLatin1String(name) + QStringLiteral(".room")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(codec::saveBytes(SavedDocument{1, q, {}}));
            f.close();
            ws->open(f.fileName());
        }
        ws->select(0);
        QCOMPARE(ws->count(), 3);
        QCOMPARE(&w->controller(), c);
    }

    void editor() {
        c->model().setSelection({graded});
        c->model().seek(1.2);
        settle(2500);
        save(w.get(), "editor");
    }

    /// The video scopes (1.7) beside the picture, on the graded shot.
    void scopes() {
        c->model().setSelection({graded});
        c->model().setShowScopes(true);
        c->model().seek(1.8);
        QTRY_VERIFY_WITH_TIMEOUT(c->scopes().traces(), 5000);
        settle(1500);
        save(w.get(), "scopes");
        c->model().setShowScopes(false);
    }

    void titles() {
        c->model().setSelection({title});
        c->model().seek(1.6);
        settle(1500);
        save(w.get(), "titles");
    }

    /// Only these Inspector sections open (the rest folded), so the shot shows them.
    void unfold(std::initializer_list<const char*> open) {
        for (const char* t : {"Playback", "Transform", "Transitions", "Fade", "Grade", "Hue/Saturation", "Levels", "Mask",
                              "Grain", "Voice Isolation", "Equalizer", "Video fade", "Audio fade", "Blend", "Drop Shadow", "Green Screen"})
            QSettings().setValue(QStringLiteral("inspector.collapsed.") + QLatin1String(t), true);
        for (const char* t : open) QSettings().setValue(QStringLiteral("inspector.collapsed.") + QLatin1String(t), false);
    }

    void effects() {
        unfold({"Mask", "Hue/Saturation", "Levels"});
        c->model().setSelection({effected});
        c->model().seek(7.4);
        settle(2500);
        save(w.get(), "effects");
    }

    void sound() {
        unfold({"Voice Isolation", "Equalizer"});
        c->model().setSelection({voiced});
        c->model().seek(1.2);
        settle(1500);
        save(w.get(), "sound");
    }

    void keyframes() {
        unfold({"Transform"});
        c->model().setSelection({panned});
        c->model().seek(9.9);
        settle(2500);
        save(w.get(), "keyframes");
        for (const QString& k : QSettings().allKeys()) if (k.startsWith(QStringLiteral("inspector.collapsed."))) QSettings().remove(k);
    }

    void magicBox() {
        MCPServer server(*c);
        MagicAgent agent(*c, server);
        QSettings().setValue(QStringLiteral("magicTab"), QStringLiteral("local"));
        MagicPopover pop(*c, agent, w.get());
        pop.show();
        settle();
        if (auto* box = pop.findChild<QPlainTextEdit*>()) box->setPlainText(QStringLiteral("make it 20 seconds, fast, black and white, and open on @Jump"));
        settle(300);
        save(&pop, "magic-box");
    }

    void thinking() {
        MagicThinking* t = MagicThinking::begin(*c, QStringLiteral("Local"), QColor::fromRgbF(0.95, 0.95, 0.95));
        QVERIFY(t);
        t->analyze(std::nullopt);
        settle(900);
        auto plan = LocalTitle::plan(QStringLiteral("add a title saying \"The End\" at the end"), 0, c->model().project());
        t->plan(plan.plan->result());
        settle(1500);
        save(w.get(), "magic-thinking");
        t->cancel();
        settle(200);
    }

    void cursors() {
        auto plan = LocalRamp::plan(QStringLiteral("ramp into the cuts"), MagicPointers{1.0, {}, std::nullopt}, c->model().project());
        QVERIFY(plan.plan);
        bool over = false;
        MagicShow::play(*c, *plan.plan, [&](bool) { over = true; });
        // Two of them on their way, before anything's changed.
        settle(600);
        save(w.get(), "magic-cursors");
        QTRY_VERIFY_WITH_TIMEOUT(over, 10000);
        c->model().undo();
    }

    void settings() {
        ShortcutStore keys([] { return QByteArray(); }, [](const std::optional<QByteArray>&) {});
        QSettings().setValue(QStringLiteral("settingsTab"), QStringLiteral("general"));
        {
            SettingsDialog d(*c, keys, w.get());
            d.show();
            settle();
            save(&d, "settings");
        }
        QSettings().setValue(QStringLiteral("settingsTab"), QStringLiteral("updates"));
        {
            SettingsDialog d(*c, keys, w.get());
            d.show();
            settle();
            save(&d, "settings-updates");
        }
        QSettings().setValue(QStringLiteral("settingsTab"), QStringLiteral("magic"));
        SettingsDialog d(*c, keys, w.get());
        d.show();
        settle();
        save(&d, "settings-magic");
    }

    void exportDialog() {
        if (const QString videos = QDir::homePath() + QStringLiteral("/Videos"); QDir(videos).exists()) c->model().setExportTarget(QStringLiteral("Road Trip"), videos);
        ExportDialog d(*c, w.get());
        d.show();
        settle();
        save(&d, "export");
    }

    void cleanupTestCase() {
        w.reset();
        c = nullptr;
        ws.reset();
    }
};

QTEST_MAIN(TestReadme)
#include "tst_readme.moc"
