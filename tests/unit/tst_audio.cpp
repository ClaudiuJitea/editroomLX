// Audio: the mix plan and mixer against what the Mac's AVAudioMix does (gains, fades, ducking, speed,
// reverse), BS.1770 against EBU Tech 3341, waveforms, and the stream's clock.
#include "audio/AudioEnhancer.h"
#include "audio/AudioStream.h"
#include "audio/Equalizer.h"
#include "audio/Loudness.h"
#include "audio/Mixer.h"
#include "audio/ReverseAudio.h"
#include "audio/Waveform.h"
#include "media/Decoder.h"
#include "media/MediaStore.h"
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <cmath>
#include <thread>

using namespace er;

class TestAudio : public QObject {
    Q_OBJECT
    static QString clip(const char* n) { return QStringLiteral(ER_TEST_MEDIA "/") + QLatin1String(n); }

    MediaStore media;
    MediaAsset tone, video;
    std::optional<Waveform> toneWave;

    AudioSources sources() {
        AudioSources s;
        s.sound = [this](const Uuid& id) -> std::optional<std::pair<QString, std::pair<double, double>>> {
            auto p = media.probe(id);
            if (!p || !p->hasAudio) return std::nullopt;
            return std::make_pair(media.soundPath(id), std::make_pair(0.0, p->audioEnd));
        };
        s.reversed = [this](const Uuid& id) -> std::optional<std::pair<QString, double>> {
            return ReverseAudio::render(media.soundPath(id));
        };
        s.peaks = [this](const Clip&, double* pps) -> std::shared_ptr<const std::vector<float>> {
            *pps = toneWave->peaksPerSecond;
            return std::make_shared<const std::vector<float>>(toneWave->peaks);
        };
        return s;
    }

    static double rms(const std::vector<float>& s, size_t from = 0, size_t to = 0) {
        if (!to) to = s.size();
        double a = 0;
        for (size_t i = from; i < to; ++i) a += double(s[i]) * s[i];
        return std::sqrt(a / std::max<size_t>(1, to - from));
    }

    /// The strongest frequency, by counting zero crossings of the left channel.
    static double frequency(const std::vector<float>& s, int rate) {
        int crossings = 0;
        for (size_t i = 2; i < s.size(); i += 2) if ((s[i - 2] < 0) != (s[i] < 0)) ++crossings;
        return crossings / 2.0 / (double(s.size() / 2) / rate);
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        if (!QFile::exists(clip("b_tone.wav"))) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
        tone = *media.importFile(clip("b_tone.wav"));
        video = *media.importFile(clip("a_main.mp4"));
        toneWave = WaveformReader::read(clip("b_tone.wav"));
        QVERIFY(toneWave && toneWave->peaks.size() == 800);
    }

    // Gain check (SelfTest): a lone tone at 0 dB, +6 dB and −12 dB.
    void gains() {
        double base = 0;
        for (double db : {0.0, 6.0, -12.0}) {
            Project p;
            p.assets = {tone};
            Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 2); c.assetID = tone.id; c.gainDB = db;
            p.clips = {c};
            Mixer m;
            m.setPlan(AudioPlanBuilder::build(p, sources()));
            const auto s = m.renderRange(0.5, 1.5);
            const double r = rms(s);
            if (db == 0) base = r;
            QVERIFY2(std::abs(20 * std::log10(r / base) - db) < 0.01, qPrintable(QString::number(db)));
        }
        QVERIFY(std::abs(20 * std::log10(base) + 24.08) < 0.05); // the tone itself, unchanged
    }

    void fades() {
        Project p;
        p.assets = {tone};
        Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 2); c.assetID = tone.id; c.fadeIn = 1; c.fadeInCurve = FadeCurve::smooth;
        p.clips = {c};
        const AudioPlan plan = AudioPlanBuilder::build(p, sources());
        // 16 linear pieces approximating the S-curve, as on the Mac.
        QCOMPARE(plan.lanes[0].voices[0].volume.size(), size_t(16));
        QVERIFY(std::abs(plan.lanes[0].voices[0].volume.at(0.5) - 0.5) < 1e-6);
        QVERIFY(std::abs(plan.lanes[0].voices[0].volume.at(0.25) - applyFadeCurve(FadeCurve::smooth, 0.25)) < 0.01);
        QCOMPARE(plan.lanes[0].voices[0].volume.at(1.5), 1.0);
        Mixer m;
        m.setPlan(plan);
        const auto s = m.renderRange(0, 2);
        QVERIFY(rms(s, 0, 4800) < rms(s, 96000 - 4800, 96000) * 0.05);
    }

    void ducking() {
        Project p;
        p.assets = {tone, video};
        Clip music(p.audioTracks[1].id, ClipKind::audio, 0, 4); music.assetID = tone.id;
        Clip voice(p.audioTracks[0].id, ClipKind::audio, 1, 2); voice.assetID = video.id;
        p.clips = {music, voice};
        p.audioTracks[1].duckUnder = p.audioTracks[0].id;
        const AudioPlan plan = AudioPlanBuilder::build(p, sources());
        const AudioLane* lane = nullptr;
        for (const auto& l : plan.lanes) if (l.track == p.audioTracks[1].id) lane = &l;
        QVERIFY(lane);
        // Linear pieces between the ducking's edges (the Mac's marks), down to −12 dB while the voice talks.
        const VolumeEnvelope& v = lane->voices[0].volume;
        QCOMPARE(v.size(), size_t(5));
        QVERIFY(std::abs(v.at(2.0) - dbToLinear(-12)) < 1e-6);
        QCOMPARE(v.at(0.5), 1.0);
    }

    // Twice as fast: half as long, the same level, the same pitch (the Mac's `.spectral`).
    void speed() {
        Project p;
        p.assets = {tone};
        Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 2, 0, 2); c.assetID = tone.id;
        p.clips = {c};
        const AudioPlan plan = AudioPlanBuilder::build(p, sources());
        QCOMPARE(plan.lanes[0].voices[0].pieces.size(), size_t(1));
        QVERIFY(std::abs(plan.lanes[0].voices[0].pieces[0].rate() - 2) < 1e-9);
        Mixer m;
        m.setPlan(plan);
        const auto s = m.renderRange(0.3, 1.7);
        const double f = frequency(s, 48000);
        QVERIFY2(std::abs(f - 440) < 5, qPrintable(QString::number(f)));
        QVERIFY2(std::abs(20 * std::log10(rms(s)) + 24.08) < 1.0, qPrintable(QString::number(20 * std::log10(rms(s)))));
        // Too fast for sound (over 32×): silent, as on the Mac.
        p.clips[0].speed = 40;
        QVERIFY(AudioPlanBuilder::build(p, sources()).lanes.empty());
    }

    void ramp() {
        Project p;
        p.assets = {tone};
        Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 4); c.assetID = tone.id;
        p.clips = {c};
        p.setRamp({c.id}, 2, 0, 0.25, 0.75, 1, 1, 1);
        const AudioPlan plan = AudioPlanBuilder::build(p, sources());
        // Short pieces through each ramp (max(4, min(90, ceil(span × 30))) steps).
        QVERIFY(plan.lanes[0].voices[0].pieces.size() > 8);
        Mixer m;
        m.setPlan(plan);
        const auto s = m.renderRange(0, p.duration());
        QVERIFY(std::abs(frequency(s, 48000) - 440) < 10);
    }

    void reverse() {
        QString err;
        auto r = ReverseAudio::render(clip("b_tone.wav"), &err);
        QVERIFY2(r, qPrintable(err));
        QVERIFY(std::abs(r->second - 4.0) < 0.01);
        Project p;
        p.assets = {tone};
        Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 2); c.assetID = tone.id; c.reversed = true;
        p.clips = {c};
        const AudioPlan plan = AudioPlanBuilder::build(p, sources());
        QVERIFY(plan.lanes[0].voices[0].reversed);
        Mixer m;
        m.setPlan(plan);
        QVERIFY(std::abs(20 * std::log10(rms(m.renderRange(0.2, 1.8))) + 24.08) < 0.1);
    }

    // EBU Tech 3341 case 1: a 1 kHz stereo sine at −23 dBFS reads −23.0 LUFS (±0.1).
    void loudness() {
        std::vector<float> s(48000 * 20 * 2);
        const double a = std::pow(10, -23 / 20.0);
        for (size_t i = 0; i < s.size() / 2; ++i) s[i * 2] = s[i * 2 + 1] = float(a * std::sin(2 * M_PI * 1000 * i / 48000.0));
        auto r = LoudnessMeter::measure(s);
        QVERIFY(r);
        QVERIFY2(std::abs(r->lufs + 23) < 0.1, qPrintable(QString::number(r->lufs)));
        QVERIFY(std::abs(r->peakDB + 23) < 0.01);
        QVERIFY(std::abs(r->truePeakDB + 23) < 0.05);
        // To −14: 9 dB up, no limiter needed (the peak lands at −14 dBTP).
        auto with = [&](double g, std::optional<double> l) { return LoudnessMeter::measure(s, g, l); };
        const auto [gain, limit] = LoudnessMeter::targetGain(-14, -1.5, false, with);
        QVERIFY(std::abs(gain - 9) < 0.1 && !limit);
        // Silence is below the absolute gate.
        QVERIFY(!LoudnessMeter::measure(std::vector<float>(48000 * 4 * 2)));
    }

    void truePeakLimiter() {
        // A sine at full scale: limited to −1.5 dBTP, peaks between samples included, and as long as it went in.
        std::vector<float> s(48000 * 2 * 2);
        for (size_t i = 0; i < s.size() / 2; ++i) s[i * 2] = s[i * 2 + 1] = float(std::sin(2 * M_PI * 997 * i / 48000.0 + 0.3));
        PeakLimiter lim(-1.5);
        std::vector<float> out = s;
        lim.process(out);
        const auto tail = lim.flush();
        out.insert(out.end(), tail.begin(), tail.end());
        out.erase(out.begin(), out.begin() + lim.latency() * 2);
        QCOMPARE(out.size(), s.size());
        float peak = 0;
        for (float v : out) peak = std::max(peak, std::abs(v));
        QVERIFY2(peak <= std::pow(10, -1.5 / 20) + 1e-6, qPrintable(QString::number(peak)));
        auto r = LoudnessMeter::measure(out);
        QVERIFY2(r->truePeakDB <= -1.45, qPrintable(QString::number(r->truePeakDB)));
        // A loud target reached through the limiter: within 0.1 LU, under the ceiling.
        std::vector<float> q(48000 * 10 * 2);
        for (size_t i = 0; i < q.size() / 2; ++i) {
            const double burst = (i / 4800) % 5 == 0 ? 1.0 : 0.25;
            q[i * 2] = q[i * 2 + 1] = float(0.3 * burst * std::sin(2 * M_PI * 440 * i / 48000.0));
        }
        auto with = [&](double g, std::optional<double> l) { return LoudnessMeter::measure(q, g, l); };
        const auto [gain, limit] = LoudnessMeter::targetGain(-5, -1.5, false, with);
        QVERIFY(limit);
        const auto reached = LoudnessMeter::measure(q, gain, limit);
        // Four rounds at most, as on the Mac: heavy limiting can leave it a little short.
        QVERIFY2(std::abs(reached->lufs + 5) < 0.4, qPrintable(QString::number(reached->lufs)));
        QVERIFY(reached->truePeakDB <= -1.45);
    }

    void equalizer() {
        // Each band does what it says at its frequency, and flat leaves the sound alone.
        EqualizerFilter f;
        f.set(Equalizer(6, 0, 0));
        QVERIFY(std::abs(f.responseDB(40, 48000) - 6) < 0.5);
        QVERIFY(std::abs(f.responseDB(8000, 48000)) < 0.3);
        f.set(Equalizer(0, -6, 0));
        QVERIFY(std::abs(f.responseDB(1000, 48000) + 6) < 0.05);
        f.set(Equalizer(0, 0, 6, true));
        QVERIFY(std::abs(f.responseDB(16000, 48000) - 6) < 0.6);
        QVERIFY(f.responseDB(30, 48000) < -6);
        // A tone through the mid cut comes out 6 dB down; nothing set passes it as it is.
        std::vector<float> s(48000 * 2);
        for (size_t i = 0; i < s.size() / 2; ++i) s[i * 2] = s[i * 2 + 1] = float(0.5 * std::sin(2 * M_PI * 1000 * i / 48000.0));
        EqualizerFilter g;
        g.set(Equalizer(0, -6, 0));
        auto x = s;
        g.process(x.data(), int(x.size() / 2), 2, 48000);
        auto rmsOf = [](const std::vector<float>& v, size_t from) { double a = 0; for (size_t i = from; i < v.size(); ++i) a += double(v[i]) * v[i]; return std::sqrt(a / double(v.size() - from)); };
        QVERIFY(std::abs(20 * std::log10(rmsOf(x, 9600) / rmsOf(s, 9600)) + 6) < 0.1);
        EqualizerFilter flat;
        flat.set(Equalizer());
        QVERIFY(flat.passes());
        // Timed: only inside the clip's stretch.
        EqualizerFilter t;
        auto y = s;
        t.process(y.data(), int(y.size() / 2), 2, 48000, 0, {EqualizerSpan{0.5, 1.0, Equalizer(0, -12, 0)}});
        QVERIFY(std::abs(y[2000] - s[2000]) < 1e-6);
        double a = 0, b = 0;
        for (size_t i = 36000; i < 46000; ++i) { a += double(y[i * 2]) * y[i * 2]; b += double(s[i * 2]) * s[i * 2]; }
        QVERIFY(10 * std::log10(a / b) < -10);
    }

    void crossfades() {
        // A dissolve between two clips on one track: both sounds overlap through it, crossing at equal power.
        Project p;
        p.assets = {tone};
        Clip a(p.audioTracks[0].id, ClipKind::audio, 0, 2); a.assetID = tone.id;
        Clip b(p.audioTracks[0].id, ClipKind::audio, 2, 1.5, 0.2); b.assetID = tone.id;
        b.transitionIn = Transition{TransitionKind::dissolve, 1.0, {}};
        p.clips = {a, b};
        const auto x = p.audioCrossfade(p.clips[1]);
        const AudioPlan plan = AudioPlanBuilder::build(p, sources());
        QCOMPARE(int(plan.lanes.size()), 1);
        QCOMPARE(int(plan.lanes[0].voices.size()), 2);
        if (!x.isNone()) {
            const auto& va = plan.lanes[0].voices[0];
            const auto& vb = plan.lanes[0].voices[1];
            QVERIFY(vb.start() < 2 - 1e-6 || va.end() > 2 + 1e-6);
            const double mid = 2.0;
            const double ga = va.volume.at(mid), gb = vb.volume.at(mid);
            QVERIFY2(ga > 0.3 && gb > 0.3, qPrintable(QStringLiteral("%1 %2").arg(ga).arg(gb)));
        }
    }

    void waveformCache() {
        const QString path = WaveformReader::cachePath(clip("b_tone.wav"));
        QVERIFY(path.endsWith(QLatin1String(".wave")) && path.contains(QLatin1String("b_tone-")));
        QVERIFY(WaveformReader::save(*toneWave, path));
        auto back = WaveformReader::load(path);
        QVERIFY(back && back->peaks == toneWave->peaks && back->rms == toneWave->rms);
    }

    void streamClock() {
        Project p;
        p.assets = {tone};
        Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 3); c.assetID = tone.id;
        p.clips = {c};
        AudioStream stream;
        stream.setPlan(AudioPlanBuilder::build(p, sources(), true));
        stream.play(1.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const double t = stream.currentTime();
        QVERIFY2(t > 1.15 && t < 1.6, qPrintable(QString::number(t)));
        stream.setLoop(std::make_pair(1.0, 1.5));
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        QVERIFY(stream.currentTime() >= 1.0 && stream.currentTime() <= 1.5 + 1e-6);
        QVERIFY(stream.takeWrap());
        stream.pause();
        QVERIFY(!stream.isPlaying());
    }

    void outputDelay() {
        // Bluetooth headphones take the sound 0.15–0.3 s to play (as the sound server reports it; forced here): what's
        // heard, which the picture shows, is that much behind what's handed over, and never before where play started.
        qputenv("EDITROOM_SINK_LATENCY", "0.25");
        Project p;
        p.assets = {tone};
        Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 2); c.assetID = tone.id;
        p.clips = {c};
        {
            AudioStream stream;
            stream.setPlan(AudioPlanBuilder::build(p, sources(), true));
            stream.play(0.5);
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            // Started: the picture waits at the start with the sound, rather than running ahead of it.
            QCOMPARE(stream.currentTime(), 0.5);
            std::this_thread::sleep_for(std::chrono::milliseconds(450));
            QVERIFY(std::abs(stream.sinkLatency() - 0.25) < 1e-9);
            const double t = stream.currentTime();
            // 0.6 s played, 0.25 s of it still on its way: about 0.85 heard.
            QVERIFY2(t > 0.75 && t < 0.95, qPrintable(QString::number(t)));
            // To the end: what's still on its way plays out, so the end is reached.
            std::this_thread::sleep_for(std::chrono::milliseconds(1800));
            QVERIFY(stream.ended());
            QVERIFY2(stream.currentTime() >= 2.0 - 1e-6, qPrintable(QString::number(stream.currentTime())));
        }
        qunsetenv("EDITROOM_SINK_LATENCY");
    }
    // Voice Isolation (SelfTest's VOICE ISOLATION check): speech with a bed of noise around and under it, split into
    // the voice and everything else. Both are as long as the file and in time with it; the voice keeps the speech (as
    // loud as the original) and leaves the noise; everything else holds the noise and little of the speech. Then the
    // mix plan plays the two at the effect's shares in place of the file's own sound.
    void voiceIsolation() {
        const QString speech = QStringLiteral(ER_TEST_DATA "/../third_party/whisper.cpp/samples/jfk.wav");
        if (!QFile::exists(speech)) QSKIP("No speech sample (third_party/whisper.cpp/samples/jfk.wav)");
        QTemporaryDir dir;
        // 12 s: a second of noise, the speech (11 s), noise under all of it.
        auto dec = AudioDecoder::open(speech, 48000);
        QVERIFY(dec);
        const auto words = dec->readRange(0, 11);
        const size_t frames = 12 * 48000;
        std::vector<float> mix(frames * 2, 0.0f);
        uint32_t seed = 12345;
        for (size_t i = 0; i < frames; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const float noise = (float(seed >> 8) / float(1 << 24) - 0.5f) * 0.07f;
            const size_t w = i >= 48000 ? (i - 48000) * 2 : SIZE_MAX;
            for (int c = 0; c < 2; ++c) mix[i * 2 + size_t(c)] = noise + (w != SIZE_MAX && w + 1 < words.size() ? words[w + size_t(c)] : 0.0f);
        }
        const QString noisy = dir.filePath(QStringLiteral("noisy.wav"));
        {
            QFile f(noisy);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QByteArray h;
            auto u32 = [&](uint32_t v) { h.append(reinterpret_cast<const char*>(&v), 4); };
            auto u16 = [&](uint16_t v) { h.append(reinterpret_cast<const char*>(&v), 2); };
            h.append("RIFF"); u32(36 + uint32_t(frames * 4)); h.append("WAVE");
            h.append("fmt "); u32(16); u16(1); u16(2); u32(48000); u32(48000 * 4); u16(4); u16(16);
            h.append("data"); u32(uint32_t(frames * 4));
            f.write(h);
            std::vector<int16_t> pcm(mix.size());
            for (size_t i = 0; i < mix.size(); ++i) pcm[i] = int16_t(std::lround(std::clamp(mix[i], -1.0f, 1.0f) * 32767));
            f.write(reinterpret_cast<const char*>(pcm.data()), qint64(pcm.size() * 2));
        }
        const AudioEnhancer::Stems stems{dir.filePath(QStringLiteral("v-voice.wav")), dir.filePath(QStringLiteral("v-rest.wav"))};
        double last = -1;
        bool rising = true;
        QString error;
        QVERIFY2(AudioEnhancer::render(noisy, stems, [&](double p) { rising = rising && p >= last; last = p; }, nullptr, &error), qPrintable(error));
        QVERIFY(AudioEnhancer::ready(stems) && rising && last == 1);
        QVERIFY(!QFile::exists(stems.voice + QStringLiteral(".part")));
        QVERIFY(std::abs(*AudioEnhancer::length(stems) - 12) < 0.002);
        auto read = [](const QString& path) { return AudioDecoder::open(path, 48000)->readRange(0, 12); };
        const auto original = read(noisy), voice = read(stems.voice), rest = read(stems.rest);
        QCOMPARE(voice.size(), frames * 2);
        QCOMPARE(rest.size(), frames * 2);
        auto db = [](double a, double b) { return 20 * std::log10(a / b); };
        const size_t q0 = 4800 * 2, q1 = 43200 * 2, s0 = 72000 * 2, s1 = 528000 * 2;
        const double quietVoice = db(rms(voice, q0, q1), rms(original, q0, q1));
        const double quietRest = db(rms(rest, q0, q1), rms(original, q0, q1));
        const double speakingVoice = db(rms(voice, s0, s1), rms(original, s0, s1));
        const double speakingRest = db(rms(rest, s0, s1), rms(original, s0, s1));
        const int lag = AudioEnhancer::offset(voice.data(), original.data(), qint64(frames), 480);
        qInfo("VOICE ISOLATION noise in the voice %.1f dB, in the rest %.1f dB; speech in the voice %.1f dB, in the rest %.1f dB; lag %d",
              quietVoice, quietRest, speakingVoice, speakingRest, lag);
        QVERIFY(quietVoice < -15);
        QVERIFY(std::abs(quietRest) < 1);
        QVERIFY(std::abs(speakingVoice) < 3);
        QVERIFY(speakingRest < -6);
        QVERIFY(std::abs(lag) <= 2);
        // With the working sound kept on disk (as for a file over 7 minutes), the same stems, byte for byte.
        {
            qputenv("EDITROOM_ENHANCE_ON_DISK", "1");
            const AudioEnhancer::Stems disk{dir.filePath(QStringLiteral("d-voice.wav")), dir.filePath(QStringLiteral("d-rest.wav"))};
            QVERIFY(AudioEnhancer::render(noisy, disk));
            qunsetenv("EDITROOM_ENHANCE_ON_DISK");
            auto bytes = [](const QString& path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(); };
            QCOMPARE(bytes(disk.voice), bytes(stems.voice));
            QCOMPARE(bytes(disk.rest), bytes(stems.rest));
            QVERIFY(QDir(dir.path()).entryList({QStringLiteral("scratch-*")}).isEmpty());
        }

        // The mix plan: the voice alone at Amount 100, everything else at its share below it, the file itself when off
        // or not made yet.
        const MediaAsset asset = *media.importFile(noisy);
        bool made = true;
        AudioSources src = sources();
        src.isolated = [&](const Uuid&) -> std::optional<std::pair<std::pair<QString, QString>, double>> {
            if (!made) return std::nullopt;
            return std::make_pair(std::make_pair(stems.voice, stems.rest), 12.0);
        };
        auto plan = [&](std::optional<VoiceIsolation> e) {
            Project p;
            p.assets = {asset};
            Clip c(p.audioTracks[0].id, ClipKind::audio, 0, 4); c.assetID = asset.id; c.sourceStart = 2; c.voiceIsolation = e;
            p.clips = {c};
            return AudioPlanBuilder::build(p, src);
        };
        VoiceIsolation full, part, off;
        part.amount = 40;
        off.on = false;
        auto a = plan(full);
        QCOMPARE(a.lanes.size(), size_t(1));
        QCOMPARE(a.lanes[0].voices.size(), size_t(1));
        QCOMPARE(a.lanes[0].voices[0].path, stems.voice);
        QCOMPARE(a.lanes[0].voices[0].pieces[0].s0, 2.0);
        auto b = plan(part);
        QCOMPARE(b.lanes[0].voices.size(), size_t(2));
        QCOMPARE(b.lanes[0].voices[1].path, stems.rest);
        QVERIFY(std::abs(b.lanes[0].voices[1].volume.at(1) - 0.6 * b.lanes[0].voices[0].volume.at(1)) < 1e-6);
        QVERIFY(a.signature != b.signature);
        QCOMPARE(plan(off).lanes[0].voices[0].path, media.soundPath(asset.id));
        QCOMPARE(plan(std::nullopt).lanes[0].voices[0].path, media.soundPath(asset.id));
        made = false;
        const auto waiting = plan(full);
        QCOMPARE(waiting.lanes[0].voices.size(), size_t(1));
        QCOMPARE(waiting.lanes[0].voices[0].path, media.soundPath(asset.id));
        QVERIFY(waiting.signature != a.signature);
        // Played: the voice stem's sound, where the clip's source time says.
        made = true;
        Mixer m;
        m.setPlan(plan(full));
        const auto heard = m.renderRange(0.5, 1.5);
        const std::vector<float> want(voice.begin() + 2 * 48000 * 5 / 2, voice.begin() + 2 * 48000 * 7 / 2);
        QVERIFY(std::abs(db(rms(heard), rms(want))) < 0.5);
    }

    // The meter's true peak, worked out a block at a time across frames, is exactly the highest of what the detector
    // gives frame by frame, over blocks of any length; and pushAbove skips only frames that can't reach its floor.
    void truePeakBlocks() {
        std::vector<float> x(48000 * 2);
        uint32_t seed = 7;
        for (size_t i = 0; i < x.size(); ++i) {
            seed = seed * 1664525u + 1013904223u;
            const double t = double(i / 2) / 48000;
            x[i] = float(0.3 * std::sin(2 * M_PI * 11000 * t + (i & 1)) + (float(seed >> 8) / float(1 << 24) - 0.5) * 0.4);
        }
        x[2 * 30000] = 0.97f;
        TruePeakDetector a, b, c;
        float frameByFrame = 0, skipping = 0;
        size_t skipped = 0;
        for (size_t i = 0; i < x.size() / 2; ++i) {
            const float p = a.push(x[i * 2], x[i * 2 + 1]);
            frameByFrame = std::max(frameByFrame, p);
            const float q = c.pushAbove(x[i * 2], x[i * 2 + 1], 0.9f);
            if (p > 0.9f) QCOMPARE(q, p);
            else { QVERIFY(q <= 0.9f); if (q != p) ++skipped; }
            skipping = std::max(skipping, q);
        }
        float blocks = 0;
        size_t at = 0;
        for (size_t len : {size_t(1), size_t(7), size_t(4095), size_t(4096), size_t(4097), size_t(9000)}) {
            blocks = std::max(blocks, b.highest(x.data() + at * 2, len));
            at += len;
        }
        blocks = std::max(blocks, b.highest(x.data() + at * 2, x.size() / 2 - at));
        QCOMPARE(blocks, frameByFrame);
        QCOMPARE(skipping, frameByFrame);
        QVERIFY(frameByFrame > 0.97f);
        QVERIFY(skipped > 0);
        // And after the blocks the window is as push leaves it: the next frames give the same.
        for (int i = 0; i < 40; ++i) QCOMPARE(b.push(0.5f, -0.25f), a.push(0.5f, -0.25f));
    }

};

QTEST_MAIN(TestAudio)
#include "tst_audio.moc"
