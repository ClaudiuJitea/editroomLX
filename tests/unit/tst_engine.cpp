// The player as the app runs it (EDIT THEN PAUSE and SPEED CHANGE from SelfTest.swift, and what the port's own engine
// adds): it starts where it's asked to, stops when it's told to however soon after an edit, ends on the last frame, and
// carries on from the same place when its speed changes. And the waveforms the app draws and measures from.
#include "ui/Controller.h"
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <cmath>

using namespace er;

class TestEngine : public QObject {
    Q_OBJECT
    QString movie = QStringLiteral(ER_TEST_MEDIA "/a_main.mp4"), tone = QStringLiteral(ER_TEST_MEDIA "/b_tone.wav");
    static constexpr double frame = 1.0 / 30;

    /// A picture throughout, with a tone under it, `seconds` long.
    static Project longOne(Controller& c, const QString& tone, int seconds) {
        const MediaAsset a = *c.media().importFile(tone);
        Project p;
        p.assets = {a};
        p.clips.push_back(Clip(p.videoTracks[0].id, ClipKind::solid, 0, seconds));
        for (int t = 0; t < seconds; t += 4) {
            Clip s(p.audioTracks[0].id, ClipKind::audio, t, 4);
            s.assetID = a.id;
            p.clips.push_back(s);
        }
        return p;
    }
    /// The film, `length` seconds of it.
    static Project film(Controller& c, const QString& movie, double length) {
        const MediaAsset a = *c.media().importFile(movie);
        Project p;
        p.assets = {a};
        const Uuid link = newUuid();
        Clip v(p.videoTracks[0].id, ClipKind::video, 0, length), s(p.audioTracks[0].id, ClipKind::audio, 0, length);
        v.assetID = s.assetID = a.id;
        v.linkID = s.linkID = link;
        p.clips = {v, s};
        return p;
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("EditroomTestEngine"));
        QSettings().clear();
        if (!QFile::exists(movie)) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
    }

    /// The Mac's EDIT THEN PAUSE: pausing right after an edit made while playing, over and over, then the sound's output
    /// stopping by itself.
    void editThenPause() {
        Controller c;
        PlaybackEngine& e = c.engine();
        Project p = film(c, movie, 3);
        e.rebuild(p, 0);
        QTest::qWait(300);
        for (int n = 0; n < 8; ++n) {
            e.play(0.0);
            QTest::qWait(300);
            QVERIFY(e.isPlaying());
            for (auto& x : p.clips) x.duration += n % 2 ? 0.2 : -0.2;
            e.rebuild(p, e.currentTime());
            QTest::qWait(n * 10);
            e.pause();
            QVERIFY(!e.isPlaying() && !e.isEmpty());
            const double at = e.currentTime();
            QTest::qWait(100);
            QCOMPARE(e.currentTime(), at);
        }
    }

    /// The Mac's SPEED CHANGE: changing speed while it plays carries on from the same place, and another project starts
    /// at normal speed.
    void speedChange() {
        Controller c;
        EditorModel& m = c.model();
        m.load(longOne(c, tone, 20));
        m.flushRebuild();
        m.setLoop(false);
        m.seek(0.5);
        QTest::qWait(300);
        m.togglePlay();
        QTest::qWait(400);
        QVERIFY(m.isPlaying());
        for (double speed : {1.5, 2.0, 0.5, 1.0}) {
            const double was = c.engine().currentTime();
            m.setPlaybackSpeed(speed);
            QTest::qWait(150);
            QVERIFY2(std::abs(c.engine().currentTime() - was) < 0.15 * speed + 0.15, qPrintable(QStringLiteral("%1 to %2 at %3").arg(was).arg(c.engine().currentTime()).arg(speed)));
            const double from = c.engine().currentTime();
            QElapsedTimer t;
            t.start();
            double last = from;
            while (t.elapsed() < 900) {
                QTest::qWait(15);
                const double now = c.engine().currentTime();
                QVERIFY2(now >= last - 1e-6, "went back");
                last = now;
            }
            const double pace = (last - from) / (t.nsecsElapsed() / 1e9);
            QVERIFY2(std::abs(pace - speed) < 0.1 * std::max(1.0, speed), qPrintable(QStringLiteral("%1 at %2").arg(pace).arg(speed)));
        }
        m.pause();
        m.setPlaybackSpeed(2);
        QCOMPARE(c.engine().playbackRate(), 2.0);
        m.dropUnsaved();
        m.load(Project());
        QCOMPARE(m.playbackSpeed(), 1.0);
        QCOMPARE(c.engine().playbackRate(), 1.0);
    }

    /// It starts where it's asked to, even while it's still on its way somewhere else: no frame from before is shown.
    void startsWhereAsked() {
        Controller c;
        PlaybackEngine& e = c.engine();
        e.rebuild(film(c, movie, 4), 0);
        QTRY_VERIFY_WITH_TIMEOUT(e.shownTime() >= 0, 5000);
        std::vector<double> shown;
        connect(&e, &PlaybackEngine::frameReady, this, [&](const QImage&, double t) { shown.push_back(t); });
        for (const auto& [on, to] : {std::pair(0.5, 2.0), std::pair(3.2, 1.0), std::pair(1.0, 2.7)}) {
            e.seek(on);
            e.seek(to);
            QCoreApplication::processEvents();
            shown.clear();
            e.play();
            QTest::qWait(400);
            e.pause();
            QTest::qWait(60);
            // (The frame rested on before, if it was already on its way.)
            const auto first = std::find_if(shown.begin(), shown.end(), [&](double t) { return std::abs(t - on) > frame; });
            QVERIFY(first != shown.end());
            QVERIFY2(std::abs(*first - to) < 3 * frame, qPrintable(QStringLiteral("%1, not %2").arg(*first).arg(to)));
            QVERIFY(std::is_sorted(first, shown.end()));
        }
    }

    /// The end shows the last frame (not black, not nothing), wherever the last clip ends: on a frame or between two.
    void endsOnTheLastFrame_data() {
        QTest::addColumn<double>("length");
        QTest::newRow("on a frame") << 2.0;
        QTest::newRow("between frames") << 2.011;
    }
    void endsOnTheLastFrame() {
        QFETCH(double, length);
        Controller c;
        PlaybackEngine& e = c.engine();
        QImage last;
        bool over = false;
        connect(&e, &PlaybackEngine::frameReady, this, [&](const QImage& i, double) { last = i; });
        connect(&e, &PlaybackEngine::ended, this, [&] { over = true; });
        e.rebuild(film(c, movie, length), 0);
        auto bright = [&] {
            if (last.isNull()) return false;
            long long sum = 0;
            const QImage s = last.scaled(32, 18).convertToFormat(QImage::Format_Grayscale8);
            for (int y = 0; y < s.height(); ++y) for (int x = 0; x < s.width(); ++x) sum += s.constScanLine(y)[x];
            return sum / (32 * 18) > 30;
        };
        e.seek(e.duration());
        QTRY_VERIFY_WITH_TIMEOUT(e.shownTime() > length - 1.6 * frame && e.shownTime() < length, 5000);
        QTRY_VERIFY(bright());
        e.play(length - 0.5);
        QTRY_VERIFY_WITH_TIMEOUT(over, 3000);
        QVERIFY(!e.isPlaying());
        QTRY_VERIFY(e.shownTime() > length - 1.6 * frame && e.shownTime() < length);
        QVERIFY(bright());
    }

    /// Waveforms: a reversed clip's is the file's mirrored; one that can't be read isn't tried over and over; and a file
    /// opened again is read again, while what was handed out before still stands.
    void waveforms() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("sound.wav"));
        QVERIFY(QFile::copy(movie, dir.filePath(QStringLiteral("film.mp4"))) && QFile::copy(tone, path));
        Controller c;
        const MediaAsset a = *c.media().importFile(path);
        Clip x(newUuid(), ClipKind::audio, 0, 2);
        x.assetID = a.id;
        const auto forwards = c.sound().waveform(x, true);
        QVERIFY(forwards && forwards->peaks.size() > 100);
        x.reversed = true;
        const auto backwards = c.sound().waveform(x, true);
        QVERIFY(backwards && std::equal(forwards->peaks.begin(), forwards->peaks.end(), backwards->peaks.rbegin(), backwards->peaks.rend()));
        const float kept = forwards->peaks[50];
        c.sound().forget(a.id);
        QCOMPARE(forwards->peaks[50], kept);
        const auto again = c.sound().waveform(a.id, true);
        QVERIFY(again && again != forwards);
        // Broken: read once, and only once more after it's opened again.
        const MediaAsset b = *c.media().importFile(dir.filePath(QStringLiteral("film.mp4")));
        { QFile f(dir.filePath(QStringLiteral("film.mp4"))); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("nothing"); }
        QVERIFY(!c.sound().waveform(b.id, true));
        QVERIFY(QFile::remove(dir.filePath(QStringLiteral("film.mp4"))) && QFile::copy(movie, dir.filePath(QStringLiteral("film.mp4"))));
        QVERIFY(!c.sound().waveform(b.id, true));
        c.sound().forget(b.id);
        QVERIFY(c.sound().waveform(b.id, true));
    }
};

QTEST_MAIN(TestEngine)
#include "tst_engine.moc"
