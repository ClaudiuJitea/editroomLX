// The export sheet and the export pill, as ExportSheet.swift and ExportProgress.swift: the sheet's defaults (the in/out
// range picked when there is one, the folder beside the project or the Desktop, Export off on an empty timeline), the
// Resolution menu's sizes, the estimated file size, the FCPXML summary, the reframe window dragged in the preview, the
// replace alert and the failures said under the form; the pill's states and its list (Cancel, Clear Finished).
#include "ui/Alert.h"
#include "ui/Controller.h"
#include "ui/ExportDialog.h"
#include "ui/ExportProgress.h"
#include "ui/InspectorWidgets.h"
#include "ui/Theme.h"
#include "engine/FCPXMLExporter.h"
#include <QApplication>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QTest>

using namespace er;

class TestExportUI : public QObject {
    Q_OBJECT
    std::unique_ptr<Controller> c;
    QTemporaryDir dir;
    MediaAsset video, tone;
    static QString clip(const char* n) { return QStringLiteral(ER_TEST_MEDIA "/") + QLatin1String(n); }
    void settle(int n = 8) { for (int i = 0; i < n; ++i) { QCoreApplication::processEvents(); QTest::qWait(5); } }
    void shot(QWidget* w, const char* name) {
        const QString d = qEnvironmentVariable("ER_SHOTS");
        if (d.isEmpty()) return;
        settle();
        w->grab().save(d + u'/' + QLatin1String(name) + QStringLiteral(".png"));
    }
    void edit(bool withAudio = true) {
        c->model().mutate([&](Project& p) {
            p.width = 1920; p.height = 1080; p.fps = 30;
            p.clips.clear();
            Clip v(p.videoTracks[0].id, ClipKind::video, 0, 2);
            v.assetID = video.id;
            p.clips.push_back(v);
            if (withAudio) {
                Clip a(p.audioTracks[0].id, ClipKind::audio, 0, 2);
                a.assetID = tone.id;
                p.clips.push_back(a);
            }
            p.inPoint.reset();
            p.outPoint.reset();
        });
    }
    MenuField* field(QWidget* root, const char* name) { return root->findChild<MenuField*>(QLatin1String(name)); }
    QAction* action(MenuField* f, const QString& text) {
        for (QAction* a : f->menu()->actions()) if (a->text() == text) return a;
        return nullptr;
    }
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QSettings().clear();
        Theme::loadFonts();
        Theme::apply();
        c = std::make_unique<Controller>();
        auto v = c->media().importFile(clip("sdr_h264.mp4"));
        auto t = c->media().importFile(clip("b_tone.wav"));
        QVERIFY(v && t);
        video = *v;
        tone = *t;
        c->model().changeLibrary([&](Project& p) { p.assets = {video, tone}; });
    }

    void defaults() {
        edit();
        // In and out set: the range is what's exported unless changed.
        c->model().mutate([](Project& p) { p.inPoint = 0.5; p.outPoint = 1.5; });
        ExportDialog d(*c);
        d.show();
        settle();
        shot(&d, "export-sheet");
        QVERIFY(d.settings().rangeOnly);
        QVERIFY(field(&d, "exportRange"));
        // Unsaved: the Desktop (or home, without one).
        const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
        QVERIFY(d.folder() == desktop || d.folder() == QDir::homePath());
        // Source and the four heights, each with the size it comes out at.
        const auto hs = ExportDialog::heights(d.settings(), c->model().project());
        QCOMPARE(hs.size(), size_t(5));
        QCOMPARE(hs[0].first, QStringLiteral("Source (1920 × 1080)"));
        QCOMPARE(hs[1].first, QStringLiteral("4K (3840 × 2160)"));
        QCOMPARE(hs[4].first, QStringLiteral("720p (1280 × 720)"));
        // A vertical sequence names its long side's equivalent (the short side stays the label's).
        Project tall = c->model().project();
        tall.width = 1080; tall.height = 1920;
        const auto vs = ExportDialog::heights(ExportSettings(), tall);
        QCOMPARE(vs[3].first, QStringLiteral("1080p (1080 × 1920)"));
        // About how big: video at its bitrate with sound, WAV at 48 kHz 24-bit stereo.
        ExportSettings s;
        s.rangeOnly = true;
        QVERIFY(ExportDialog::estimatedSize(s, c->model().project()).startsWith(u'~'));
        s.format = ExportSettings::Format::wav;
        QCOMPARE(ExportDialog::estimatedSize(s, c->model().project()), QStringLiteral("~1 MB"));
        Project hour = c->model().project();
        hour.clips[0].duration = 3600;
        hour.inPoint.reset();
        hour.outPoint.reset();
        s.rangeOnly = false;
        QCOMPARE(ExportDialog::estimatedSize(s, hour), QStringLiteral("~1.0 GB"));
        // The stats under the preview.
        bool sized = false, fps = false;
        for (auto* l : d.findChildren<QLabel*>()) {
            if (l->text() == QStringLiteral("1920 × 1080")) sized = true;
            if (l->text() == QStringLiteral("30 fps")) fps = true;
        }
        QVERIFY(sized && fps);
        d.reject();
    }

    void emptyTimeline() {
        c->model().mutate([](Project& p) { p.clips.clear(); });
        ExportDialog d(*c);
        d.show();
        settle();
        auto* go = d.findChild<QPushButton*>(QStringLiteral("exportStart"));
        QVERIFY(go);
        QVERIFY(!go->isEnabled());
        d.reject();
    }

    void formatsAndXML() {
        edit();
        QSettings().setValue(QLatin1String(FCPXMLExporter::enabledKey), true);
        ExportDialog d(*c);
        d.show();
        settle();
        MenuField* format = field(&d, "exportFormat");
        QVERIFY(format);
        QVERIFY(action(format, QStringLiteral("FCPXML Timeline")));
        action(format, QStringLiteral("FCPXML Timeline"))->trigger();
        settle();
        // No picture or sound rows; the summary instead of the preview.
        QVERIFY(!field(&d, "exportResolution"));
        QVERIFY(!field(&d, "exportAudio"));
        auto* box = d.findChild<QWidget*>(QStringLiteral("exportXMLSummary"));
        QVERIFY(box && box->isVisible());
        QStringList texts;
        for (auto* l : box->findChildren<QLabel*>()) texts << l->text();
        QVERIFY(texts.contains(QStringLiteral("FCPXML 1.10 TIMELINE")));
        QVERIFY(texts.contains(QStringLiteral("2 video tracks · 1 clips")));
        QVERIFY(texts.contains(QStringLiteral("2 audio tracks · 1 clips")));
        shot(&d, "export-xml");
        // WAV: no picture rows, the Audio menu without "No audio".
        format = field(&d, "exportFormat");
        action(format, QStringLiteral("WAV Audio"))->trigger();
        settle();
        QVERIFY(!field(&d, "exportResolution"));
        QVERIFY(field(&d, "exportAudio"));
        QVERIFY(!action(field(&d, "exportAudio"), QStringLiteral("No audio")));
        d.reject();
        QSettings().remove(QLatin1String(FCPXMLExporter::enabledKey));
    }

    void reframeDrag() {
        edit();
        ExportDialog d(*c);
        d.show();
        settle();
        action(field(&d, "exportShape"), ExportSettings::label(ExportSettings::Shape::vertical))->trigger();
        settle();
        QCOMPARE(d.settings().shape, ExportSettings::Shape::vertical);
        QCOMPARE(d.settings().reframeX, 0.5);
        auto* box = d.findChild<QWidget*>(QStringLiteral("exportPreview"));
        QVERIFY(box);
        // The bright window sits in the middle; dragged right, what's kept moves right, and stops at the edge.
        const QPoint mid = box->rect().center();
        QTest::mousePress(box, Qt::LeftButton, {}, mid);
        QMouseEvent move(QEvent::MouseMove, QPointF(mid + QPoint(60, 0)), box->mapToGlobal(QPointF(mid + QPoint(60, 0))), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(box, &move);
        QTest::mouseRelease(box, Qt::LeftButton, {}, mid + QPoint(60, 0));
        QVERIFY(d.settings().reframeX > 0.6);
        const double right = d.settings().reframeX;
        QTest::mousePress(box, Qt::LeftButton, {}, mid);
        QMouseEvent far(QEvent::MouseMove, QPointF(mid + QPoint(600, 0)), box->mapToGlobal(QPointF(mid + QPoint(600, 0))), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(box, &far);
        QTest::mouseRelease(box, Qt::LeftButton, {}, mid + QPoint(600, 0));
        QVERIFY(d.settings().reframeX >= right);
        QVERIFY(d.settings().reframeX < 1);
        shot(&d, "export-reframe");
        d.reject();
    }

    void replaceAndFailures() {
        edit(false);
        c->model().setExportTarget(QStringLiteral("Taken"), dir.path());
        QFile f(dir.filePath(QStringLiteral("Taken.mp4")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();
        const size_t before = c->exports().items().size();
        {
            ExportDialog d(*c);
            d.show();
            settle();
            // The file's there: asked first; Cancel leaves everything as it was.
            QString asked;
            QTimer::singleShot(200, [&asked] {
                for (QWidget* w : QApplication::topLevelWidgets())
                    if (auto* a = qobject_cast<Alert*>(w); a && a->isVisible()) {
                        for (auto* l : a->findChildren<QLabel*>()) if (l->text().startsWith(QStringLiteral("Replace"))) asked = l->text();
                        a->reject();
                    }
            });
            d.findChild<QPushButton*>(QStringLiteral("exportStart"))->click();
            QCOMPARE(asked, QStringLiteral("Replace “Taken.mp4”?"));
            QCOMPARE(c->exports().items().size(), before);
            QVERIFY(d.isVisible());
            // WAV with no audio on the timeline: said under the form.
            action(field(&d, "exportFormat"), QStringLiteral("WAV Audio"))->trigger();
            settle();
            d.findChild<QPushButton*>(QStringLiteral("exportStart"))->click();
            auto* failure = d.findChild<QLabel*>(QStringLiteral("exportFailure"));
            QVERIFY(failure && failure->isVisible());
            QCOMPARE(failure->text(), QStringLiteral("There's no audio on the timeline."));
            QCOMPARE(c->exports().items().size(), before);
            d.reject();
        }
    }

    void pillAndList() {
        // An empty project fails at once: the pill says so, the list says why, Clear Finished empties it.
        QWidget strip;
        strip.resize(400, 40);
        ExportProgressPill pill(c->exports(), &strip);
        strip.show();
        settle();
        // Nothing exported: no pill.
        QVERIFY(c->exports().items().empty());
        QVERIFY(!pill.isVisible());
        Project empty;
        c->exports().add(empty, ExportSettings(), dir.filePath(QStringLiteral("Empty.mp4")));
        QTRY_VERIFY_WITH_TIMEOUT(c->exports().items().back().status == ExportQueue::Status::failed, 10000);
        settle();
        QVERIFY(pill.isVisible());
        QCOMPARE(pill.status(), QStringLiteral("Export failed"));
        QCOMPARE(ExportProgressPill::detail(c->exports(), c->exports().items().back()), QStringLiteral("The timeline is empty."));
        shot(&pill, "export-pill-failed");
        pill.click();
        settle();
        QVERIFY(pill.list() && pill.list()->isVisible());
        bool said = false;
        for (auto* l : pill.list()->findChildren<QLabel*>(QStringLiteral("exportDetail"))) if (l->text() == QStringLiteral("The timeline is empty.")) said = true;
        QVERIFY(said);
        shot(pill.list(), "export-list");
        auto* clear = pill.list()->findChild<QPushButton*>(QStringLiteral("exportClear"));
        QVERIFY(clear);
        clear->click();
        settle();
        QVERIFY(c->exports().items().empty());
        QVERIFY(!pill.isVisible());
        // Details by kind.
        ExportQueue::Item item;
        item.project = c->model().project();
        item.settings.height = 1080;
        item.status = ExportQueue::Status::waiting;
        QCOMPARE(ExportProgressPill::detail(c->exports(), item), QStringLiteral("H.264 · 1080p · waiting"));
        item.settings.format = ExportSettings::Format::wav;
        item.status = ExportQueue::Status::cancelled;
        QCOMPARE(ExportProgressPill::detail(c->exports(), item), QStringLiteral("WAV · cancelled"));
        item.status = ExportQueue::Status::done;
        QCOMPARE(ExportProgressPill::detail(c->exports(), item), QStringLiteral("WAV · done"));
    }

    void cleanupTestCase() { c.reset(); }
};

QTEST_MAIN(TestExportUI)
#include "tst_exportui.moc"
