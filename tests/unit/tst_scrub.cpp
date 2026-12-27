// Made-ahead scrub frames: one per picture at its own time (never the next one early), the file's own colours (as an
// exact decode, within JPEG's rounding), kept on disk a page at a time and read back as mapped, quicker than a seek, and
// used by the player while scrubbing. And the hover preview: the last place asked for is what shows, however the reads
// come back (the Mac's HOVER ORDERING self-test).
#include "engine/ScrubCache.h"
#include "media/Decoder.h"
#include "ui/Controller.h"
#include "ui/Thumbnails.h"
#include <QDir>
#include <QPointer>
#include <QThread>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QTest>

using namespace er;

class TestScrub : public QObject {
    Q_OBJECT
    QString path = QStringLiteral(ER_TEST_MEDIA "/a_main.mp4");
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        if (!QFile::exists(path)) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
        QDir(ScrubCache::folder()).removeRecursively();
    }

    /// Asks for a page, waits for it and gives its frame.
    static std::optional<VideoFrame> made(ScrubCache& cache, const Uuid& id, double t, bool backwards = false) {
        if (auto f = cache.frame(id, t, backwards)) return f;
        cache.waitForDone();
        return cache.frame(id, t, backwards);
    }

    void frames() {
        ScrubCache cache;
        const Uuid id = newUuid();
        cache.add(id, path, 4.0);
        QVERIFY(cache.has(id));
        // Not there yet: asking has it made.
        QVERIFY(!cache.frame(id, 2.0));
        cache.waitForDone();
        auto f = cache.frame(id, 2.0);
        QVERIFY(f);
        // Against the exact frame at 2 s, through the same conversion: within a few codes (JPEG).
        auto dec = VideoDecoder::open(path, VideoDecoder::Accel::software);
        auto exact = dec->frameAt(2.0);
        QVERIFY(exact);
        QVERIFY2(difference(*f, *exact) < 6, qPrintable(QString::number(difference(*f, *exact))));
        // Kept on disk: a new cache has them at once.
        ScrubCache again;
        again.add(id, path, 4.0);
        QElapsedTimer t;
        t.start();
        QVERIFY(made(again, id, 2.0));
        QVERIFY2(t.elapsed() < 500, qPrintable(QString::number(t.elapsed())));
        // Its file changed: nothing old is shown.
        again.forget(id);
        QVERIFY(!again.frame(id, 2.0));
    }

    static double difference(const VideoFrame& x, const VideoFrame& y) {
        const QImage a = Thumbnails::fit(x, SourceColor::standard, 320), b = Thumbnails::fit(y, SourceColor::standard, 320);
        if (a.size() != b.size()) return 1000;
        double err = 0;
        int n = 0;
        for (int v = 8; v < a.height() - 8; v += 7)
            for (int u = 8; u < a.width() - 8; u += 7) {
                const QRgb p = a.pixel(u, v), q = b.pixel(u, v);
                err += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
                n += 3;
            }
        return err / n;
    }

    /// Every picture at its own time, forwards and backwards, at 30 and 29.97 fps and with a WebM's whole milliseconds:
    /// frame n of these is grey 16 + 4n.
    void everyFrame_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<double>("fps");
        QTest::newRow("30 mp4") << "count30.mp4" << 30.0;
        QTest::newRow("30 mkv") << "count30.mkv" << 30.0;
        QTest::newRow("29.97 mp4") << "count2997.mp4" << 30000.0 / 1001;
        QTest::newRow("29.97 mkv") << "count2997.mkv" << 30000.0 / 1001;
    }
    void everyFrame() {
        QFETCH(QString, name);
        QFETCH(double, fps);
        ScrubCache cache;
        const Uuid id = newUuid();
        cache.add(id, QStringLiteral(ER_TEST_MEDIA "/") + name, 50 / fps);
        auto number = [](const VideoFrame& f) {
            const QImage img = Thumbnails::fit(f, SourceColor::standard, 64);
            // Limited-range luma back from RGB.
            return int(std::round((qGreen(img.pixel(img.width() / 2, img.height() / 2)) * 219.0 / 255) / 4));
        };
        for (int n = 0; n < 50; ++n) {
            auto f = made(cache, id, n / fps);
            QVERIFY(f);
            QCOMPARE(number(*f), n);
            if (n > 0) {
                auto b = made(cache, id, n / fps, true);
                QVERIFY(b);
                QCOMPARE(number(*b), n - 1);
            }
        }
    }

    /// The Mac's index checks: a picture held for seconds shows until the next one starts.
    void heldPictures() {
        ScrubCache::Store s;
        s.times = {0, 0.5, 4.4};
        QCOMPARE(s.index(0.49), 0);
        QCOMPARE(s.index(0.5), 1);
        QCOMPARE(s.index(0.5, true), 0);
        QCOMPARE(s.index(4.39), 1);
        QCOMPARE(s.index(4.4), 2);
        QCOMPARE(s.index(4.4, true), 1);
    }

    /// Pages are made where the edit is, not from the file's start.
    void pages() {
        QTemporaryDir dir;
        const QString file = dir.filePath(QStringLiteral("held.mp4"));
        QProcess ff;
        // One picture held from 3 s to 9 s: the page from 4 to 8 has none of its own.
        ff.start(QStringLiteral("ffmpeg"), {"-y", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=10:duration=12",
                                            "-vf", "select='lte(t,3)+gte(t,9)'", "-fps_mode", "vfr", "-c:v", "libx264", "-pix_fmt", "yuv420p", file});
        if (!ff.waitForFinished(60000) || ff.exitCode() != 0) QSKIP("ffmpeg couldn't make the clip");
        ScrubCache cache;
        const Uuid id = newUuid();
        cache.add(id, file, 12.0);
        auto f = made(cache, id, 6);
        QVERIFY(f);
        QVERIFY2(std::abs(f->time - 3) < 1e-6, qPrintable(QString::number(f->time)));
        QVERIFY(std::abs(*cache.frameTime(id, 9.05) - 9) < 1e-6);
    }

    /// However the reads come back, the place asked for last shows, and a tile the pointer has left changes nothing.
    void hoverOrder() {
        MediaStore media;
        SourcePreview preview(media);
        std::vector<SourcePreview::Reply> replies;
        preview.read = [&](const MediaAsset&, double, int, SourcePreview::Reply r) { replies.push_back(std::move(r)); };
        MediaAsset asset;
        asset.id = newUuid();
        asset.duration = 4;
        const Uuid a = newUuid(), b = newUuid();
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::red);
        std::vector<double> shown;
        auto hover = [&](const Uuid& owner, double t) { preview.hover(asset, t, owner, [&shown, t](const QImage&) { shown.push_back(t); }); };
        hover(a, 0); hover(a, 2); hover(a, 1);
        QCOMPARE(int(replies.size()), 3);
        replies[2](image);
        replies[1](image);
        replies[0](image);
        QCOMPARE(shown, std::vector<double>{1});
        QCOMPARE(preview.current()->time, 1.0);
        hover(b, 0.2); hover(b, 1.2); hover(b, 2.2);
        preview.endHover(a);
        QCOMPARE(int(replies.size()), 5);
        replies[3](QImage());
        QCOMPARE(int(replies.size()), 6);
        replies[5](image);
        preview.endHover(b);
        replies[4](image);
        QCOMPARE(shown, (std::vector<double>{1, 2.2}));
        QVERIFY(!preview.current());
    }

    /// The viewer and the tile show the frame at the pointer's own time.
    void hoverExact() {
        Controller c;
        auto a = c.media().importFile(QStringLiteral(ER_TEST_MEDIA "/count30.mp4"));
        QVERIFY(a);
        QImage tile;
        c.sourcePreview().hover(*a, 17.2 / 30, a->id, [&](const QImage& i) { tile = i; });
        QTRY_VERIFY_WITH_TIMEOUT(!tile.isNull(), 5000);
        QCOMPARE(int(std::round(qGreen(tile.pixel(tile.width() / 2, tile.height() / 2)) * 219.0 / 255 / 4)), 17);
        QCOMPARE(c.sourcePreview().current()->image, tile);
        // A trim over a playing edit keeps its picture until the player's next one.
        c.sourcePreview().show(*a, 0.5, QStringLiteral("In"));
        QTRY_VERIFY_WITH_TIMEOUT(c.sourcePreview().current()->note == QLatin1String("In"), 5000);
        c.sourcePreview().endTrim(true);
        QVERIFY(c.sourcePreview().current() && c.sourcePreview().waitingForTimelineFrame());
        c.sourcePreview().clear();
        QVERIFY(!c.sourcePreview().current());
    }

    /// What they're for: long-GOP footage, where an exact seek decodes from a keyframe far back.
    void quickerThanSeeking() {
        QTemporaryDir dir;
        const QString longGop = dir.filePath(QStringLiteral("longgop.mp4"));
        QProcess ff;
        ff.start(QStringLiteral("ffmpeg"), {"-y", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=30:duration=8",
                                            "-c:v", "libx264", "-preset", "ultrafast", "-g", "240", "-pix_fmt", "yuv420p", longGop});
        if (!ff.waitForFinished(120000) || ff.exitCode() != 0) QSKIP("ffmpeg couldn't make the long-GOP clip");
        ScrubCache cache;
        const Uuid id = newUuid();
        cache.add(id, longGop, 8.0);
        QVERIFY(made(cache, id, 1.0) && made(cache, id, 7.0));
        auto dec = VideoDecoder::open(longGop, VideoDecoder::Accel::software);
        // Scrubbing jumps about: back and forth across the file.
        const std::vector<double> times = {7.3, 2.1, 6.8, 4.4, 7.6, 1.2, 5.6, 3.3};
        QElapsedTimer t;
        t.start();
        for (double x : times) QVERIFY(cache.frame(id, x));
        const double cached = t.nsecsElapsed() / 1e6 / times.size();
        t.restart();
        for (double x : times) QVERIFY(dec->frameAt(x));
        const double seeking = t.nsecsElapsed() / 1e6 / times.size();
        qInfo() << "scrub frame" << cached << "ms, exact seek" << seeking << "ms";
        QVERIFY(cached < seeking);
    }

    void playerUsesThem() {
        Controller c;
        auto a = c.media().importFile(path);
        c.model().changeLibrary([&](Project& p) { p.assets.push_back(*a); });
        Clip v(c.model().project().videoTracks[0].id, ClipKind::video, 0, 4);
        v.assetID = a->id;
        c.model().mutate([&](Project& p) { p.clips = {v}; });
        c.model().flushRebuild();
        c.scrubCache().waitForDone();
        QVERIFY(c.scrubCache().has(a->id));
        QVERIFY(c.showScrubFrame(1.5));
        // The exact frame when it rests, and the scrub frame again after.
        // (Through the project, as the app does: a rebuild in the meantime puts the player where its playhead is.)
        c.model().seek(1.5);
        QTRY_VERIFY_WITH_TIMEOUT(std::abs(c.engine().shownTime() - 1.5) < 0.04, 5000);
    }

    /// A project closed while a hover preview is still being read: what its thread reads from is there until it's done.
    /// (It wasn't: closing could damage memory, then hang or crash.)
    void closedWhilePreviewing() {
        for (int round = 0; round < 4; ++round) {
            auto c = std::make_unique<Controller>();
            auto a = c->media().importFile(path);
            QVERIFY(a);
            c->model().changeLibrary([&](Project& p) { p.assets.push_back(*a); });
            Clip v(c->model().project().videoTracks[0].id, ClipKind::video, 0, 4);
            v.assetID = a->id;
            c->model().mutate([&](Project& p) { p.clips = {v}; });
            c->model().flushRebuild();
            c->scrubCache().waitForDone();
            std::atomic<int> entered{0}, late{0}, given{0};
            QPointer<ScrubCache> cache(&c->scrubCache());
            c->sourcePreview().quick = [&, quick = c->sourcePreview().quick](const Uuid& id, double t, bool backwards, bool prefetch) {
                ++entered;
                // Still at it as the project goes.
                QThread::msleep(150);
                if (!cache) ++late;
                auto image = quick(id, t, backwards, prefetch);
                if (image) ++given;
                return image;
            };
            c->sourcePreview().hover(*a, 1.0, a->id, {});
            c->sourcePreview().hover(*a, 1.2, a->id, {});
            QTRY_VERIFY(entered >= 1);
            c->model().dropUnsaved();
            c.reset();
            QCOMPARE(late.load(), 0);
            QVERIFY(given >= 1);
        }
    }

    /// The same for all that reads made-ahead frames and transcripts on threads of its own: gone before they are.
    void partsGoInOrder() {
        auto c = std::make_unique<Controller>();
        QStringList gone;
        const auto watch = [&](QObject* o, const char* name) { connect(o, &QObject::destroyed, this, [&gone, name] { gone << QLatin1String(name); }); };
        watch(&c->sourcePreview(), "preview");
        watch(&c->exports(), "exports");
        watch(&c->engine(), "player");
        watch(&c->scrubCache(), "scrub frames");
        watch(&c->transcripts(), "transcripts");
        c.reset();
        QCOMPARE(gone.size(), 5);
        for (const char* user : {"preview", "exports", "player"})
            for (const char* used : {"scrub frames", "transcripts"})
                QVERIFY2(gone.indexOf(QLatin1String(user)) < gone.indexOf(QLatin1String(used)), qPrintable(gone.join(QStringLiteral(", "))));
    }
};

QTEST_MAIN(TestScrub)
#include "tst_scrub.moc"
