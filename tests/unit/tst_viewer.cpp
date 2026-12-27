// The viewer and its transport: dragging the picked picture moves its framing (and snaps back to centre),
// a title moves by its position, typing a time goes there, the zoom, and the full-screen viewer.
#include "ui/Controller.h"
#include "ui/PreviewPanel.h"
#include "ui/Theme.h"
#include "ui/HdrScreens.h"
#include "ui/TransportFit.h"
#include "ui/VideoScopesPanel.h"
#include <QScreen>
#include <QApplication>
#include <QFile>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include "rendering/CpuRenderer.h"

using namespace er;

class TestViewer : public QObject {
    Q_OBJECT
    std::unique_ptr<Controller> c;
    std::unique_ptr<PreviewPanel> panel;
    Uuid video, title;
    EditorModel& m() { return c->model(); }
    void settle() { for (int i = 0; i < 4; ++i) QCoreApplication::processEvents(); }
    static void send(QWidget* w, QEvent::Type t, QPointF at, Qt::MouseButtons buttons) {
        QMouseEvent e(t, at, w->mapToGlobal(at), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(w, &e);
    }
    static void drag(QWidget* w, QPointF from, QPointF to) {
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        for (int i = 1; i <= 6; ++i) send(w, QEvent::MouseMove, from + (to - from) * (i / 6.0), Qt::LeftButton);
        send(w, QEvent::MouseButtonRelease, to, Qt::NoButton);
    }
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QSettings().clear();
        const QString path = QStringLiteral(ER_TEST_MEDIA "/a_main.mp4");
        if (!QFile::exists(path)) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
        Theme::loadFonts();
        c = std::make_unique<Controller>();
        auto a = c->media().importFile(path);
        m().changeLibrary([&](Project& p) { p.assets.push_back(*a); });
        Clip v(m().project().videoTracks[0].id, ClipKind::video, 0, 4);
        v.assetID = a->id;
        Clip t(m().project().videoTracks[1].id, ClipKind::text, 0, 4);
        video = v.id;
        title = t.id;
        m().mutate([&](Project& p) { p.clips = {v, t}; });
        panel = std::make_unique<PreviewPanel>(*c);
        panel->resize(900, 600);
        panel->show();
        settle();
    }

    void dragFraming() {
        m().setSelection({video});
        Viewer* v = panel->viewer();
        const QRectF pic = v->picture();
        // A quarter of the picture to the right; a nudge of 3 px down snaps back to centre.
        drag(v, pic.center(), pic.center() + QPointF(pic.width() / 4, 3));
        settle();
        const Clip* c0 = m().project().clip(video);
        QVERIFY(c0->transform);
        QVERIFY2(std::abs(c0->transform->x - 0.25) < 0.01, qPrintable(QString::number(c0->transform->x)));
        QCOMPARE(c0->transform->y, 0.0);
    }

    void dragTitle() {
        m().setSelection({title});
        Viewer* v = panel->viewer();
        const QRectF pic = v->picture();
        drag(v, pic.center(), pic.center() + QPointF(0, pic.height() / 4));
        settle();
        QVERIFY(std::abs(m().project().clip(title)->text.y - 0.75) < 0.01);
    }

    void dragMoveStart() {
        // Parked where an X move hasn't started, the drag sets where it starts; the target stays.
        m().mutate([&](Project& p) { p.clips[*p.index(video)].transform.reset(); });
        m().toggleAxisMove(EditorModel::TransformAxis::x, {video});
        m().setSelection({video});
        m().seek(0);
        settle();
        const double target = m().project().clip(video)->transform->x;
        Viewer* v = panel->viewer();
        const QRectF pic = v->picture();
        drag(v, pic.center(), pic.center() + QPointF(pic.width() / 5, 0));
        settle();
        const ClipTransform t = *m().project().clip(video)->transform;
        QVERIFY(t.xMove);
        QVERIFY2(std::abs(t.xMove->from - 0.2) < 0.01, qPrintable(QString::number(t.xMove->from)));
        QCOMPARE(t.x, target);
        m().mutate([&](Project& p) { p.clips[*p.index(video)].transform.reset(); });
    }

    void dragMask() {
        // The mask's right edge widens it from its middle; its ring moves it.
        m().mutate([&](Project& p) { p.clips[*p.index(video)].mask = ClipMask(); });
        m().setSelection({video});
        settle();
        Viewer* v = panel->viewer();
        const QRectF pic = v->picture();
        const QPointF right(pic.left() + pic.width() * 0.8, pic.center().y());
        drag(v, right, right + QPointF(pic.width() * 0.05, 0));
        settle();
        ClipMask mk = *m().project().clip(video)->mask;
        QVERIFY2(std::abs(mk.width - 0.7) < 0.01, qPrintable(QString::number(mk.width)));
        QCOMPARE(mk.x, 0.5);
        drag(v, pic.center(), pic.center() + QPointF(0, pic.height() * 0.1));
        settle();
        mk = *m().project().clip(video)->mask;
        QVERIFY2(std::abs(mk.y - 0.6) < 0.01, qPrintable(QString::number(mk.y)));
        QVERIFY(!m().project().clip(video)->transform);
        m().mutate([&](Project& p) { p.clips[*p.index(video)].mask.reset(); });
    }

    void dragCaptions() {
        // With captions picked and no clip, the drag moves the captions' shared place.
        m().mutate([&](Project& p) { p.captions = CaptionTrack(); p.clips[*p.index(video)].captioned = true; });
        m().setSelection({});
        m().focusCaptions();
        settle();
        Viewer* v = panel->viewer();
        const QRectF pic = v->picture();
        drag(v, pic.center(), pic.center() + QPointF(pic.width() / 5, -pic.height() / 10));
        settle();
        const CaptionStyle& st = m().project().captions->style;
        QVERIFY(st.x);
        QVERIFY2(std::abs(*st.x - 0.7) < 0.01, qPrintable(QString::number(*st.x)));
        QVERIFY2(std::abs(st.y - 0.68) < 0.01, qPrintable(QString::number(st.y)));
        m().setSelection({});
        m().mutate([&](Project& p) { p.removeCaptionTrack(); });
    }

    void typeTime() {
        QWidget* field = nullptr;
        for (auto* w : panel->findChildren<QWidget*>()) if (w->toolTip() == QStringLiteral("Click to type a time")) field = w;
        QVERIFY(field);
        QTest::mouseClick(field, Qt::LeftButton);
        auto* edit = field->findChild<QLineEdit*>();
        QVERIFY(edit && edit->isVisible());
        edit->setText(QStringLiteral("00:00:02:15"));
        QTest::keyClick(edit, Qt::Key_Return);
        settle();
        QVERIFY(std::abs(m().playhead() - 2.5) < 0.02);
    }

    void zoomAndFullScreen() {
        panel->setZoom(2.0);
        settle();
        QVERIFY(panel->viewer()->width() > 900);
        panel->setZoom(std::nullopt);
        settle();
        QVERIFY(panel->viewer()->width() < 900);
        QSignalSpy spy(&m(), &EditorModel::viewerOnlyChanged);
        m().toggleViewerFullScreen();
        QVERIFY(m().viewerOnly());
        m().toggleViewerFullScreen();
        QCOMPARE(spy.count(), 2);
    }

    /// The Mac's PLAYBACK BAR: at every width what's left fits, more goes as it narrows, and at its narrowest the time,
    /// Play and Full Screen still have room.
    void playbackBar() {
        using namespace TransportFit;
        for (const bool speed : {false, true}) {
            std::vector<Part> order;
            for (const Part p : TransportFit::parts) if (p != Part::speed || speed) order.push_back(p);
            size_t last = 0;
            for (double w = 1000; w >= 288; --w) {
                const auto out = hidden(w, 140, 100, 50, true, speed);
                auto gone = out;
                if (!speed) gone.erase(Part::speed);
                QVERIFY(needed(out, 140, 100, 50) <= w);
                QVERIFY(gone.size() >= last);
                QVERIFY(gone == std::set<Part>(order.begin(), order.begin() + long(gone.size())));
                last = gone.size();
            }
            QCOMPARE(last, order.size());
            QVERIFY(needed(speed ? std::set<Part>{} : std::set<Part>{Part::speed}, 140, 100, 50) <= 1000);
        }
    }

    /// The bar itself, as the viewer is made narrower: nothing shown overlaps anything else or leaves the bar, and the
    /// playback buttons are in the middle while there's room.
    void barAtEveryWidth() {
        auto tip = [this](const QString& t) -> QWidget* {
            for (auto* w : panel->findChildren<QWidget*>()) if (w->toolTip() == t) return w;
            return nullptr;
        };
        QWidget* play = tip(QStringLiteral("Play / Pause (Space)"));
        QVERIFY(play);
        QWidget* bar = play->parentWidget();
        const QSize was = panel->size();
        for (const double speed : {1.0, 1.5}) {
            m().setPlaybackSpeed(speed);
            for (int w = 1000; w >= 320; w -= 7) {
                panel->resize(w, 600);
                settle();
                std::vector<QRect> boxes;
                for (QObject* o : bar->children())
                    if (auto* c = qobject_cast<QWidget*>(o); c && !c->isHidden()) boxes.push_back(c->geometry());
                std::sort(boxes.begin(), boxes.end(), [](const QRect& a, const QRect& b) { return a.left() < b.left(); });
                QVERIFY(boxes.front().left() >= 16 && boxes.back().right() < w - 16 + 1);
                for (size_t i = 1; i < boxes.size(); ++i)
                    QVERIFY2(boxes[i].left() > boxes[i - 1].right() - 1, qPrintable(QStringLiteral("width %1: %2 over %3").arg(w).arg(boxes[i].left()).arg(boxes[i - 1].right())));
                if (w > 900) QVERIFY(std::abs(play->geometry().center().x() - w / 2) <= 1);
                QVERIFY(!play->isHidden() && !tip(QStringLiteral("Click to type a time"))->isHidden());
                QVERIFY(!tip(QStringLiteral("Full Screen Viewer (F)"))->isHidden());
            }
        }
        // The speed shows only when it isn't normal; a click makes it normal again.
        panel->resize(was);
        settle();
        QWidget* chip = tip(QStringLiteral("Playback Speed: click for normal speed"));
        QVERIFY(chip && chip->isVisible());
        QTest::mouseClick(chip, Qt::LeftButton);
        settle();
        QCOMPARE(m().playbackSpeed(), 1.0);
        QVERIFY(!chip->isVisible());
    }

    /// The Mac's SCOPES: where black, white and red fall in each trace.
    void scopeTraces() {
        auto lit = [](const QImage& i, int x, int y) { return qGray(i.pixel(x, y)) > 40; };
        auto points = [](std::function<std::array<int, 3>(int)> colour) {
            std::vector<uint8_t> p(size_t(ER_SCOPE_W * ER_SCOPE_H * 4), 255);
            for (int y = 0; y < ER_SCOPE_H; ++y)
                for (int x = 0; x < ER_SCOPE_W; ++x)
                    for (int k = 0; k < 3; ++k) p[size_t((y * ER_SCOPE_W + x) * 4 + k)] = uint8_t(colour(x)[size_t(k)]);
            return p;
        };
        for (const bool hdr : {false, true}) {
            // Black on the left, white on the right; then all red.
            const auto halves = VideoScopes::read(points([](int x) { return x < 128 ? std::array<int, 3>{0, 0, 0} : std::array<int, 3>{255, 255, 255}; }), hdr);
            QVERIFY(halves);
            QVERIFY(lit(halves->waveform, 10, 255) && lit(halves->waveform, 245, 0));
            QVERIFY(!lit(halves->waveform, 10, 0) && !lit(halves->waveform, 245, 255));
            QVERIFY(lit(halves->vectorscope, 128, 127));
            const auto red = VideoScopes::read(points([](int) { return std::array<int, 3>{255, 0, 0}; }), hdr);
            const QPointF at = VideoScopes::target(255, 0, 0, hdr);
            QVERIFY(lit(red->parade, 40, 0) && lit(red->parade, 125, 255) && lit(red->parade, 210, 255) && !lit(red->parade, 125, 0));
            QVERIFY(lit(red->vectorscope, int(std::lround(at.x() * 255)), int(std::lround(at.y() * 255))));
            QVERIFY(!lit(red->vectorscope, 128, 127));
            QVERIFY(at.y() < 0.01 && at.x() < 0.45);
        }
        QVERIFY(!VideoScopes::read({}, false));
    }

    /// Shown beside the picture, they follow the frame; hidden, over a file from Media, or with only the viewer up,
    /// nothing is read or kept.
    void scopesFollowTheFrame() {
        auto* scopes = panel->findChild<VideoScopesPanel*>();
        QVERIFY(scopes && scopes->isHidden());
        QVERIFY(!c->scopes().traces());
        settle();
        const QRectF alone = panel->viewer()->picture();
        m().seek(1);
        QTRY_VERIFY(std::abs(c->engine().shownTime() - 1) < 0.05);
        m().setShowScopes(true);
        settle();
        QVERIFY(scopes->isVisible());
        QCOMPARE(scopes->width(), 240);
        const QRectF beside = panel->viewer()->picture();
        QVERIFY2(beside.width() < alone.width(), qPrintable(QStringLiteral("%1, was %2; viewer %3, panel %4").arg(beside.width()).arg(alone.width()).arg(panel->viewer()->width()).arg(panel->width())));
        QTRY_VERIFY(c->scopes().traces());
        const QImage first = c->scopes().traces()->waveform.copy();
        // Another frame: the last one asked for is always read, however quickly they came.
        QSignalSpy spy(&c->scopes(), &VideoScopes::changed);
        for (int i = 0; i < 6; ++i) m().seek(2 + i * 0.1);
        QTRY_VERIFY(c->scopes().traces()->waveform != first);
        QTRY_VERIFY(std::abs(c->engine().shownTime() - 2.5) < 0.05);
        QTest::qWait(200);
        const auto points = CpuRenderer::scopePoints(describeFrame(*c->engine().plan(), c->engine().shownTime(), c->media().provider(4096)));
        // The frame on screen, not the one before: nearly the CPU's own trace of it (the GPU's levels can be one out).
        auto apart = [](const QImage& a, const QImage& b) {
            double sum = 0;
            for (int y = 0; y < a.height(); ++y)
                for (int x = 0; x < a.width(); ++x) sum += std::abs(qGray(a.pixel(x, y)) - qGray(b.pixel(x, y)));
            return sum / (a.width() * a.height());
        };
        const QImage expected = VideoScopes::read(points, false)->waveform;
        const double off = apart(c->scopes().traces()->waveform, expected), before = apart(first, expected);
        QVERIFY2(off < before / 4, qPrintable(QStringLiteral("%1 from the frame's own, %2 from the last one's").arg(off).arg(before)));
        QVERIFY(spy.count() <= 7);
        // Only the viewer up: put away.
        m().toggleViewerFullScreen();
        settle();
        QVERIFY(scopes->isHidden() && !c->scopes().traces());
        m().toggleViewerFullScreen();
        QTRY_VERIFY(scopes->isVisible() && c->scopes().traces());
        m().setShowScopes(false);
        settle();
        QVERIFY(scopes->isHidden() && !c->scopes().traces());
        QTest::qWait(150);
        QVERIFY(!c->scopes().traces());
    }

    /// The viewer follows its screen's HDR switch (HdrScreens): on, an HDR project goes to an HDR swapchain where
    /// the desktop takes one; a screen the desktop didn't name counts when any screen is HDR.
    void followsTheScreensHdr() {
        Viewer* v = panel->viewer();
        const QString name = v->screen() ? v->screen()->name() : QString();
        HdrScreens::instance().setForTest({{name, true}});
        QVERIFY(v->hdrScreen());
        HdrScreens::instance().setForTest({{name, false}});
        QVERIFY(!v->hdrScreen());
        HdrScreens::instance().setForTest({{QStringLiteral("elsewhere-1"), true}});
        QVERIFY(v->hdrScreen());
        HdrScreens::instance().setForTest({{QStringLiteral("elsewhere-1"), false}});
        QVERIFY(!v->hdrScreen());
        HdrScreens::instance().setForTest({});
        QVERIFY(!v->hdrScreen());
    }
};

QTEST_MAIN(TestViewer)
#include "tst_viewer.moc"
