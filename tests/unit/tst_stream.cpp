// The player's sound (SoundSelfTest.swift's PLAYBACK SOUND, and what the port's own stream adds): it keeps coming, and
// it's the right sound. The file played here says its own time (each sample is its time in the file / 100), so what's
// handed to the output is read back as the timeline times heard.
#include "audio/AudioStream.h"
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

using namespace er;

namespace {
void nap(double seconds) { std::this_thread::sleep_for(std::chrono::duration<double>(seconds)); }

/// What a stream hands over, as times.
struct Tap {
    std::mutex lock;
    std::vector<double> times;
    explicit Tap(AudioStream& s) {
        s.setTap([this](const float* out, int frames) {
            std::lock_guard g(lock);
            for (int i = 0; i < frames; ++i) times.push_back(double(out[i * 2]) * 100);
        });
    }
    size_t count() { std::lock_guard g(lock); return times.size(); }
    std::vector<double> since(size_t n) { std::lock_guard g(lock); return {times.begin() + std::ptrdiff_t(n), times.end()}; }
};
} // namespace

class TestStream : public QObject {
    Q_OBJECT
    QTemporaryDir dir;
    QString file;

    static void writeWav(const QString& path, int seconds) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const quint32 rate = 48000, frames = rate * quint32(seconds), bytes = frames * 8;
        QByteArray h;
        auto u32 = [&h](quint32 v) { h.append(reinterpret_cast<const char*>(&v), 4); };
        auto u16 = [&h](quint16 v) { h.append(reinterpret_cast<const char*>(&v), 2); };
        h += "RIFF"; u32(36 + bytes); h += "WAVEfmt "; u32(16); u16(3); u16(2); u32(rate); u32(rate * 8); u16(8); u16(32);
        h += "data"; u32(bytes);
        f.write(h);
        std::vector<float> s(size_t(frames) * 2);
        for (quint32 i = 0; i < frames; ++i) s[i * 2] = s[i * 2 + 1] = float(double(i) / rate / 100);
        f.write(reinterpret_cast<const char*>(s.data()), qint64(s.size() * 4));
    }

    static AudioLane lane(const QString& path, const std::vector<std::pair<double, double>>& parts, const Uuid& track = newUuid()) {
        AudioLane l;
        l.track = track;
        for (const auto& [a, b] : parts) {
            AudioVoice v;
            v.clip = newUuid();
            v.path = path;
            v.pieces = {{a, b, a, b}};
            l.voices.push_back(v);
        }
        return l;
    }
    AudioPlan whole(double duration = 60) const {
        AudioPlan p;
        p.lanes = {lane(file, {{0, duration}})};
        p.duration = duration;
        return p;
    }

    using Loop = std::optional<std::pair<double, double>>;
    /// Two tracks: one with sound throughout, the other only in `parts`. Says what went wrong, if anything did.
    QString keepsPlaying(const std::vector<std::pair<double, double>>& parts, Loop loop, double from, std::optional<Loop> before = std::nullopt,
                         std::function<void(AudioStream&)> then = {}) const {
        AudioPlan p = whole();
        p.lanes.push_back(lane(file, parts));
        AudioStream s;
        Tap tap(s);
        s.setTrackLevels({{p.lanes[1].track, 0.0}});
        s.setPlan(p);
        // Readied while paused with another loop (or none), then played with this one.
        if (before) { s.setLoop(*before); s.seek(from); nap(0.1); }
        s.setLoop(loop);
        s.play(from);
        nap(0.5);
        if (then) { then(s); loop = std::make_pair(1.0, 1.3); }
        for (int k = 0; k < 3; ++k) {
            nap(0.4);
            if (s.queuedAhead() <= 0) return QStringLiteral("nothing queued");
            const auto heard = tap.since(tap.count() - std::min<size_t>(tap.count(), 4800));
            if (heard.empty()) return QStringLiteral("silent");
            for (double t : heard) {
                if (t < 0.5) return QStringLiteral("silent");
                if (loop && (t < loop->first - 1e-3 || t > loop->second + 1e-3)) return QStringLiteral("outside the loop, at %1").arg(t);
            }
            if (loop && s.currentTime() > loop->second + 0.05) return QStringLiteral("ran past the loop");
        }
        return {};
    }

private slots:
    void initTestCase() {
        qputenv("EDITROOM_AUDIO", "none");
        file = dir.filePath(QStringLiteral("times.wav"));
        writeWav(file, 60);
    }

    /// Playback's sound keeps coming: looping where a track has no sound, looping far behind what's playing, and Loop
    /// turned on or off while paused.
    void playbackSound() {
        std::vector<std::pair<const char*, std::function<QString()>>> cases = {
            {"pastEnd", [&] { return keepsPlaying({{0, 3}}, {{5, 6}}, 5); }},
            {"gap", [&] { return keepsPlaying({{0, 3}, {10, 12}}, {{5, 6}}, 5); }},
            {"endsInside", [&] { return keepsPlaying({{0, 5.5}}, {{5, 6}}, 5); }},
            {"farBehind", [&] { return keepsPlaying({{0, 60}}, std::nullopt, 50, std::nullopt, [](AudioStream& s) { s.setLoop(std::make_pair(1.0, 1.3)); }); }},
            {"loopTurnedOff", [&] { return keepsPlaying({{0, 60}}, std::nullopt, 5, Loop({5, 6})); }},
            {"loopTurnedOn", [&] { return keepsPlaying({{0, 60}}, {{5, 6}}, 5, Loop(std::nullopt)); }},
        };
        std::vector<QString> said(cases.size());
        std::vector<std::thread> threads;
        for (size_t i = 0; i < cases.size(); ++i) threads.emplace_back([&, i] { said[i] = cases[i].second(); });
        for (auto& t : threads) t.join();
        for (size_t i = 0; i < cases.size(); ++i) QVERIFY2(said[i].isEmpty(), qPrintable(QLatin1String(cases[i].first) + u'=' + said[i]));
    }

    /// The loop goes round with not a sample missing or played twice, from the moment it's turned on.
    void loopIsGapless() {
        AudioStream s;
        Tap tap(s);
        s.setPlan(whole());
        s.play(5);
        nap(0.15);
        s.setLoop(std::make_pair(5.0, 5.4));
        nap(1.4);
        const auto t = tap.since(0);
        const double step = 1.0 / 48000;
        int wraps = 0;
        size_t begun = 0;
        while (begun < t.size() && t[begun] < 1) ++begun;
        for (size_t i = begun + 1; i < t.size(); ++i) {
            const double next = t[i - 1] + step;
            if (std::abs(t[i] - next) < 2e-5) continue;
            QVERIFY2(std::abs(t[i] - 5.0) < 2e-5 && std::abs(next - 5.4) < 4e-5, qPrintable(QStringLiteral("%1 after %2").arg(t[i]).arg(t[i - 1])));
            ++wraps;
        }
        QVERIFY2(wraps >= 2, qPrintable(QString::number(wraps)));
        QVERIFY(s.takeWrap());
        // Turned off: on past its end.
        s.setLoop(std::nullopt);
        nap(0.7);
        QVERIFY(s.currentTime() > 5.4);
    }

    /// The clock never leaves the loop, with the output's own delay on top.
    void loopClock() {
        qputenv("EDITROOM_SINK_LATENCY", "0.12");
        {
            AudioStream s;
            s.setPlan(whole());
            s.setLoop(std::make_pair(5.0, 5.4));
            s.play(5);
            double last = 5;
            int back = 0;
            for (int i = 0; i < 300; ++i) {
                nap(0.004);
                const double t = s.currentTime();
                QVERIFY2(t >= 5 - 1e-6 && t <= 5.4 + 1e-6, qPrintable(QString::number(t)));
                if (t < last - 1e-6) { ++back; QVERIFY2(last > 5.3, qPrintable(QStringLiteral("%1 after %2").arg(t).arg(last))); }
                last = t;
            }
            QVERIFY(back >= 2);
        }
        qunsetenv("EDITROOM_SINK_LATENCY");
    }

    /// Jumping about while it plays: nothing from an old place is heard after a jump.
    void seekWhilePlaying() {
        AudioStream s;
        Tap tap(s);
        s.setPlan(whole());
        s.play(1);
        for (int i = 0; i < 60; ++i) {
            nap(0.001 * (i % 9));
            const double to = i % 2 ? 40 - i * 0.3 : 3 + i * 0.4;
            s.seek(to);
            const size_t from = tap.count();
            nap(0.02);
            for (double t : tap.since(from)) if (t > 0.5) QVERIFY2(t > to - 1e-3 && t < to + 0.2, qPrintable(QStringLiteral("%1 after a jump to %2").arg(t).arg(to)));
        }
    }

    /// An edit while it plays is heard at once, and the time carries on.
    void editWhilePlaying() {
        AudioStream s;
        Tap tap(s);
        AudioPlan p = whole();
        s.setPlan(p);
        s.play(2);
        nap(0.3);
        // The same times now play from ten seconds further on in the file.
        p.lanes[0].voices[0].pieces = {{0, 50, 10, 60}};
        const size_t from = tap.count();
        s.setPlan(p);
        nap(0.4);
        const auto t = tap.since(from);
        size_t changed = 0;
        while (changed < t.size() && t[changed] < 10) ++changed;
        QVERIFY2(changed < size_t(0.12 * 48000), qPrintable(QString::number(double(changed) / 48000)));
        QVERIFY(std::abs(t[changed] - t[changed - 1] - 10) < 1e-3);
        for (size_t i = 1; i < t.size(); ++i) if (i != changed) QVERIFY(std::abs(t[i] - t[i - 1] - 1.0 / 48000) < 2e-5);
    }

    /// The end is reached however it's arrived at: played to, or left behind by an edit.
    void ends() {
        AudioStream s;
        s.setPlan(whole(5.2345));
        s.play(5);
        nap(0.5);
        QVERIFY(s.ended());
        QVERIFY2(std::abs(s.currentTime() - 5.2345) < 1e-4, qPrintable(QString::number(s.currentTime(), 'f', 5)));
        AudioStream b;
        b.setPlan(whole());
        b.play(5);
        nap(0.3);
        QVERIFY(!b.ended());
        b.setPlan(whole(3));
        nap(0.3);
        QVERIFY(b.ended());
    }

    /// Playback Speed: the clock goes at it, and the pitch stays.
    void speed_data() {
        QTest::addColumn<double>("rate");
        for (double r : {0.5, 1.25, 1.5, 2.0}) QTest::newRow(qPrintable(QString::number(r))) << r;
    }
    void speed() {
        QFETCH(double, rate);
        AudioPlan p;
        p.lanes = {lane(QStringLiteral(ER_TEST_MEDIA "/b_tone.wav"), {{0, 4}})};
        p.duration = 4;
        // What's wrong with it, if anything is.
        auto listen = [&]() -> QString {
            AudioStream s;
            std::mutex lock;
            std::vector<float> heard;
            s.setTap([&](const float* out, int frames) { std::lock_guard g(lock); for (int i = 0; i < frames; ++i) heard.push_back(out[i * 2]); });
            s.setPlan(p);
            s.setRate(rate);
            s.play(0.5);
            nap(0.9);
            const double t = s.currentTime();
            s.pause();
            if (std::abs(t - (0.5 + 0.9 * rate)) >= 0.12 * rate) return QStringLiteral("at %1").arg(t);
            std::lock_guard g(lock);
            size_t begun = 0;
            while (begun < heard.size() && heard[begun] == 0) ++begun;
            begun += 4800;
            if (heard.size() <= begun + 9600) return QStringLiteral("too little heard");
            int crossings = 0;
            double power = 0;
            for (size_t i = begun + 1; i < heard.size(); ++i) { if ((heard[i - 1] < 0) != (heard[i] < 0)) ++crossings; power += double(heard[i]) * heard[i]; }
            const double n = double(heard.size() - begun), f = crossings / 2.0 / (n / 48000), db = 10 * std::log10(power / n);
            return std::abs(f - 440) < 8 && std::abs(db + 24.08) < 1.5 ? QString() : QStringLiteral("%1 Hz, %2 dB").arg(f).arg(db);
        };
        // Something else taking every core can run it dry for a moment, which slows this; a wrong speed or pitch is
        // wrong every time.
        QStringList wrong;
        do {
            const QString w = listen();
            if (w.isEmpty()) return;
            wrong << w;
        } while (wrong.size() < 3);
        QFAIL(qPrintable(wrong.join(QStringLiteral("; "))));
    }

    /// A file that can't be read for a moment is heard once it can (the Mac's brokenReader).
    void readerComesBack() {
        const QString late = dir.filePath(QStringLiteral("late.wav"));
        AudioPlan p;
        p.lanes = {lane(late, {{0, 60}})};
        p.duration = 60;
        AudioStream s;
        Tap tap(s);
        s.setPlan(p);
        s.play(5);
        nap(0.4);
        for (double t : tap.since(0)) QCOMPARE(t, 0.0);
        QVERIFY(QFile::copy(file, late));
        nap(1.6);
        const auto t = tap.since(tap.count() - 480);
        QVERIFY2(t.back() > 6 && std::abs(t.back() - s.currentTime()) < 0.1, qPrintable(QString::number(t.back())));
    }
};

QTEST_GUILESS_MAIN(TestStream)
#include "tst_stream.moc"
