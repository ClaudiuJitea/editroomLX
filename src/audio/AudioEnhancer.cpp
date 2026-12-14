#include "AudioEnhancer.h"
#include "Equalizer.h"
#include "Loudness.h"
#include "Waveform.h"
#include "media/Decoder.h"
#include <rnnoise.h>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace er::AudioEnhancer {

namespace {

constexpr int kRate = 48000;

struct Failed { QString message; };

/// Interleaved stereo floats: in memory for a file of up to about 7 minutes (the three of them half a gigabyte at most),
/// otherwise kept in a file on disk beside the stems and mapped (the Mac's scratch CAF files), so an hour of sound
/// doesn't sit in memory. Mapped files on a busy disk can stall on writeback, so short ones stay off it.
class Scratch {
public:
    static constexpr long long inMemory = 48000LL * 60 * 7;
    Scratch(const QString& dir, bool memory)
        : memory_(memory),
          file_(dir + QStringLiteral("/scratch-") + QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".f32")) {}
    ~Scratch() {
        if (memory_) return;
        if (data_) file_.unmap(reinterpret_cast<uchar*>(data_));
        file_.close();
        file_.remove();
    }
    bool open() { return memory_ || file_.open(QIODevice::ReadWrite | QIODevice::Truncate); }
    void append(const float* x, long long frames) {
        if (memory_) buffer_.insert(buffer_.end(), x, x + frames * 2);
        else file_.write(reinterpret_cast<const char*>(x), frames * 8);
        frames_ += frames;
    }
    /// `frames` of silence, ready.
    bool create(long long frames) {
        frames_ = frames;
        if (memory_) { buffer_.assign(size_t(frames) * 2, 0.0f); return map(); }
        if (!open() || !file_.resize(frames * 8)) return false;
        return map();
    }
    bool map() {
        if (frames_ == 0) return false;
        if (memory_) { data_ = buffer_.data(); return true; }
        file_.flush();
        data_ = reinterpret_cast<float*>(file_.map(0, frames_ * 8));
        return data_ != nullptr;
    }
    float* data() { return data_; }
    long long frames() const { return frames_; }

private:
    bool memory_;
    QFile file_;
    std::vector<float> buffer_;
    float* data_ = nullptr;
    long long frames_ = 0;
};

/// 16-bit stereo WAV at 48 kHz, written as it comes; the header's lengths filled in at the end.
class WavOut {
public:
    explicit WavOut(const QString& path) : file_(path) {}
    bool open() {
        if (!file_.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        file_.write(header(0));
        return true;
    }
    void write(const float* x, long long frames) {
        pcm_.resize(size_t(frames) * 2);
        for (size_t i = 0; i < pcm_.size(); ++i) pcm_[i] = int16_t(std::lround(std::clamp(x[i], -1.0f, 1.0f) * 32767.0f));
        file_.write(reinterpret_cast<const char*>(pcm_.data()), qint64(pcm_.size() * 2));
        frames_ += frames;
    }
    bool close() {
        file_.seek(0);
        file_.write(header(frames_));
        file_.close();
        return file_.error() == QFileDevice::NoError;
    }

private:
    static QByteArray header(long long frames) {
        QByteArray d;
        auto u32 = [&](uint32_t v) { d.append(reinterpret_cast<const char*>(&v), 4); };
        auto u16 = [&](uint16_t v) { d.append(reinterpret_cast<const char*>(&v), 2); };
        const uint32_t bytes = uint32_t(frames * 4);
        d.append("RIFF"); u32(36 + bytes);
        d.append("WAVE");
        d.append("fmt "); u32(16); u16(1); u16(2); u32(kRate); u32(kRate * 4); u16(4); u16(16);
        d.append("data"); u32(bytes);
        return d;
    }
    QFile file_;
    std::vector<int16_t> pcm_;
    long long frames_ = 0;
};

/// An RBJ biquad, its state kept per channel (up to 4: the air's two-stage high-pass runs twice per channel).
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    std::array<std::array<double, 4>, 4> z{};
    double run(double x, int c) {
        auto& s = z[size_t(c)];
        const double y = b0 * x + b1 * s[0] + b2 * s[1] - a1 * s[2] - a2 * s[3];
        s[1] = s[0]; s[0] = x; s[3] = s[2]; s[2] = y;
        return y;
    }
    static Biquad make(double b0, double b1, double b2, double a0, double a1, double a2) {
        Biquad q;
        q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0; q.a1 = a1 / a0; q.a2 = a2 / a0;
        return q;
    }
    static Biquad highPass(double f, double q) {
        const double w = 2 * M_PI * f / kRate, cs = std::cos(w), alpha = std::sin(w) / (2 * q);
        return make((1 + cs) / 2, -(1 + cs), (1 + cs) / 2, 1 + alpha, -2 * cs, 1 - alpha);
    }
    /// AVAudioUnitEQ's parametric band: `octaves` wide.
    static Biquad peaking(double f, double octaves, double gainDB) {
        const double A = std::pow(10, gainDB / 40), w = 2 * M_PI * f / kRate, cs = std::cos(w), sn = std::sin(w);
        const double alpha = sn * std::sinh(std::log(2) / 2 * octaves * w / sn);
        return make(1 + alpha * A, -2 * cs, 1 - alpha * A, 1 + alpha / A, -2 * cs, 1 - alpha / A);
    }
    static Biquad highShelf(double f, double gainDB) {
        const double A = std::pow(10, gainDB / 40), w = 2 * M_PI * f / kRate, cs = std::cos(w), sn = std::sin(w);
        const double alpha = sn / 2 * std::sqrt(2.0), sa = 2 * std::sqrt(A) * alpha;
        return make(A * ((A + 1) + (A - 1) * cs + sa), -2 * A * ((A - 1) + (A + 1) * cs), A * ((A + 1) + (A - 1) * cs - sa),
                    (A + 1) - (A - 1) * cs + sa, 2 * ((A - 1) - (A + 1) * cs), (A + 1) - (A - 1) * cs - sa);
    }
    /// A band-pass about an octave wide, 0 dB at its centre.
    static Biquad bandPass(double f) {
        const double w = 2 * M_PI * f / kRate, cs = std::cos(w), alpha = std::sin(w) / (2 * 1.414);
        return make(alpha, 0, -alpha, 1 + alpha, -2 * cs, 1 - alpha);
    }
};

/// The analysis bands, octaves centred here (Hz).
constexpr std::array<double, 7> bandCentres{125, 250, 500, 1000, 2000, 4000, 8000};
/// A polished studio voice's balance across them (dB, against 1 kHz): fuller lows, an even middle, a little presence,
/// rolling off at the top. Matched only part of the way, and never by much.
constexpr std::array<double, 7> studioVoice{-1, 3, 3, 0, -3, -5, -11};

std::optional<double> loudness(const float* x, long long frames) {
    long long at = 0;
    auto r = LoudnessMeter::measure([&] {
        std::vector<float> v;
        if (at < frames) {
            const long long n = std::min<long long>(1 << 16, frames - at);
            v.assign(x + at * 2, x + (at + n) * 2);
            at += n;
        }
        return v;
    });
    if (!r) return std::nullopt;
    return r->lufs;
}

/// `x` turned by `db` with a peak limiter at −1 dBTP, so it can't clip, to `sink` (exactly as many frames, in time:
/// the limiter's delay taken off the front).
void scale(const float* x, long long frames, double db, const std::function<void(const float*, long long)>& sink) {
    const float gain = float(std::pow(10, db / 20));
    PeakLimiter limiter(-1);
    long long dropped = 0, given = 0;
    auto give = [&](std::vector<float>& data) {
        const long long n = (long long)data.size() / 2;
        const long long skip = std::min<long long>(n, std::max<long long>(0, limiter.latency() - dropped));
        dropped += skip;
        const long long take = std::min(n - skip, frames - given);
        if (take <= 0) return;
        sink(data.data() + skip * 2, take);
        given += take;
    };
    std::vector<float> data;
    for (long long at = 0; at < frames; at += 1 << 15) {
        const long long n = std::min<long long>(1 << 15, frames - at);
        data.resize(size_t(n) * 2);
        for (long long i = 0; i < n * 2; ++i) data[size_t(i)] = x[at * 2 + i] * gain;
        limiter.process(data);
        give(data);
    }
    auto rest = limiter.flush();
    give(rest);
    if (given < frames) {
        std::vector<float> zero(size_t(frames - given) * 2, 0.0f);
        sink(zero.data(), frames - given);
    }
}

/// The power above 10.5 kHz while the voice is quiet (the recording's hiss up there): the average over the quietest 15%
/// of the voice's 50 ms stretches, however quiet those are. Without real pauses that's quiet speech, which only makes
/// the estimate high, so less air goes in, never hiss.
double airInPauses(const float* original, const float* voice, long long frames) {
    Biquad hp = Biquad::highPass(10500, 0.7071);
    const long long window = kRate / 20;
    std::vector<std::pair<double, double>> stretches;
    double voicePower = 0, airPower = 0;
    long long filled = 0;
    for (long long i = 0; i < frames; ++i) {
        const double x = (original[i * 2] + original[i * 2 + 1]) * 0.5;
        const double y = hp.run(hp.run(x, 0), 1);
        const double s = (voice[i * 2] + voice[i * 2 + 1]) * 0.5;
        voicePower += s * s;
        airPower += y * y;
        if (++filled == window) {
            stretches.emplace_back(voicePower / double(window), airPower / double(window));
            voicePower = 0; airPower = 0; filled = 0;
        }
    }
    if (stretches.empty()) return 1e-12;
    std::sort(stretches.begin(), stretches.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const size_t n = std::max<size_t>(1, stretches.size() * 15 / 100);
    double sum = 0;
    for (size_t i = 0; i < n; ++i) sum += stretches[i].second;
    return sum / double(n);
}

} // namespace

QString folder() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/Editroom/Enhanced");
    QDir().mkpath(dir);
    return dir;
}

Stems stems(const QString& source) {
    const QString name = folder() + u'/' + WaveformReader::cacheName(source) + QStringLiteral("-v1");
    return {name + QStringLiteral("-voice.wav"), name + QStringLiteral("-rest.wav")};
}

bool ready(const Stems& s) { return QFileInfo::exists(s.voice) && QFileInfo::exists(s.rest); }

std::optional<double> length(const Stems& s) {
    if (!ready(s)) return std::nullopt;
    QFile f(s.voice);
    if (!f.open(QIODevice::ReadOnly) || f.size() < 44) return std::nullopt;
    const QByteArray h = f.read(44);
    uint32_t bytes;
    std::memcpy(&bytes, h.constData() + 40, 4);
    return double(bytes / 4) / kRate;
}

int offset(const float* voice, const float* original, long long frames, int reach) {
    const long long span = std::min<long long>(frames, kRate * 6);
    if (span <= (long long)reach * 4) return 0;
    const long long start = std::max<long long>(reach, frames / 2 - span / 2);
    auto mono = [&](const float* x, long long from, long long count) {
        std::vector<float> out(size_t(count), 0.0f);
        for (long long i = 0; i < count; ++i) {
            const long long at = from + i;
            if (at >= 0 && at < frames) out[size_t(i)] = (x[at * 2] + x[at * 2 + 1]) * 0.5f;
        }
        return out;
    };
    // The detail (differenced twice, which weights the highs): the low end's broad peak would let the lag be a few
    // samples out, and a few samples between the voice and everything else would be heard as an echo.
    auto detail = [](std::vector<float> d) {
        for (int pass = 0; pass < 2; ++pass) {
            for (size_t i = d.size() - 1; i > 0; --i) d[i] -= d[i - 1];
            d[0] = 0;
        }
        return d;
    };
    const auto orig = detail(mono(original, start, span));
    const auto shifted = detail(mono(voice, start - reach, span + 2LL * reach));
    double best = 0;
    int at = reach;
    for (int k = 0; k <= 2 * reach; ++k) {
        const float* s = shifted.data() + k;
        float sum = 0;
        for (long long j = 0; j < span; ++j) sum += s[j] * orig[size_t(j)];
        if (sum > best) { best = sum; at = k; }
    }
    return best > 0 ? at - reach : 0;
}

bool render(const QString& source, const Stems& to, const std::function<void(double)>& progress,
            const std::atomic<bool>* cancel, QString* error) {
    auto report = [&](double p) { if (progress) progress(std::clamp(p, 0.0, 1.0)); };
    auto check = [&] { if (cancel && cancel->load()) throw Failed{QStringLiteral("Cancelled.")}; };
    const QString dir = QFileInfo(to.voice).absolutePath();
    QDir().mkpath(dir);
    try {
        // 1. The file's sound, as floats at 48 kHz, lined up with the file's time (silence before a late start).
        auto dec = AudioDecoder::open(source, kRate);
        if (!dec) throw Failed{QStringLiteral("Couldn't read the sound.")};
        const long long expected = std::max<long long>(1, (long long)((dec->startTime() + dec->duration()) * kRate));
        // EDITROOM_ENHANCE_ON_DISK=1 puts even a short file's scratch on disk (tests).
        const bool memory = expected <= Scratch::inMemory && !qEnvironmentVariableIsSet("EDITROOM_ENHANCE_ON_DISK");
        Scratch original(dir, memory);
        if (!original.open()) throw Failed{QStringLiteral("Couldn't write the sound.")};
        {
            std::vector<float> buf(size_t(1 << 15) * 2, 0.0f);
            for (long long pad = std::llround(dec->startTime() * kRate); pad > 0;) {
                const long long n = std::min<long long>(pad, 1 << 15);
                original.append(buf.data(), n);
                pad -= n;
            }
            while (true) {
                buf.clear();
                const int n = dec->read(buf, 1 << 16);
                if (n == 0) break;
                original.append(buf.data(), n);
                report(0.1 * std::min(1.0, double(original.frames()) / double(expected)));
                check();
            }
        }
        const long long frames = original.frames();
        if (frames == 0 || !original.map()) throw Failed{QStringLiteral("Couldn't read the sound.")};
        const float* A = original.data();
        report(0.1);

        // 2. The voice on its own (RNNoise, each channel), put back in time: its one-frame delay taken off, then what's
        // left of any delay measured from the sound itself, as the Mac does after Apple's isolation.
        Scratch isolatedFile(dir, memory);
        if (!isolatedFile.create(frames)) throw Failed{QStringLiteral("Couldn't write the sound.")};
        float* B = isolatedFile.data();
        {
            const int F = rnnoise_get_frame_size();
            std::array<DenoiseState*, 2> st{rnnoise_create(nullptr), rnnoise_create(nullptr)};
            struct Free { std::array<DenoiseState*, 2>& s; ~Free() { for (auto* x : s) if (x) rnnoise_destroy(x); } } free{st};
            if (!st[0] || !st[1]) throw Failed{QStringLiteral("Couldn't process the sound.")};
            std::vector<float> in(static_cast<size_t>(F)), out(static_cast<size_t>(F));
            const long long delay = F;
            long long step = 0;
            for (long long at = 0; at < frames + delay; at += F, ++step) {
                for (int c = 0; c < 2; ++c) {
                    for (int i = 0; i < F; ++i) {
                        const long long x = at + i;
                        in[size_t(i)] = x < frames ? A[x * 2 + c] * 32768.0f : 0.0f;
                    }
                    rnnoise_process_frame(st[size_t(c)], out.data(), in.data());
                    for (int i = 0; i < F; ++i) {
                        const long long y = at + i - delay;
                        if (y >= 0 && y < frames) B[y * 2 + c] = out[size_t(i)] / 32768.0f;
                    }
                }
                if (step % 200 == 0) {
                    report(0.1 + 0.4 * double(at) / double(frames));
                    check();
                }
            }
            const int lag = offset(B, A, frames, kRate * 3 / 100);
            if (lag > 0) {
                std::memmove(B, B + lag * 2, size_t(frames - lag) * 8);
                std::fill(B + (frames - lag) * 2, B + frames * 2, 0.0f);
            } else if (lag < 0) {
                std::memmove(B - lag * 2, B, size_t(frames + lag) * 8);
                std::fill(B, B - lag * 2, 0.0f);
            }
        }
        check();

        // 3. Everything else (the original less the voice exactly as it came out), and how the voice's tone sits
        // against a studio voice's, from where it speaks.
        std::array<double, 7> voiceBands{};
        {
            WavOut rest(to.rest + QStringLiteral(".part"));
            if (!rest.open()) throw Failed{QStringLiteral("Couldn't write the sound.")};
            std::array<Biquad, 7> band;
            for (size_t k = 0; k < band.size(); ++k) band[k] = Biquad::bandPass(bandCentres[k]);
            std::array<double, 7> energy{};
            const long long n = 4096;
            std::vector<float> diff(static_cast<size_t>(n) * 2), mono(static_cast<size_t>(n));
            for (long long at = 0; at < frames; at += n) {
                const long long m = std::min(n, frames - at);
                double power = 0;
                for (long long i = 0; i < m; ++i) {
                    for (int c = 0; c < 2; ++c) diff[size_t(i * 2 + c)] = A[(at + i) * 2 + c] - B[(at + i) * 2 + c];
                    mono[size_t(i)] = (B[(at + i) * 2] + B[(at + i) * 2 + 1]) * 0.5f;
                    power += double(mono[size_t(i)]) * mono[size_t(i)];
                }
                rest.write(diff.data(), m);
                if (m != n || power / double(n) <= 1e-5) continue;
                for (size_t k = 0; k < band.size(); ++k)
                    for (long long i = 0; i < n; ++i) { const double y = band[k].run(mono[size_t(i)], 0); energy[k] += y * y; }
            }
            if (!rest.close()) throw Failed{QStringLiteral("Couldn't write the sound.")};
            const double ref = energy[3] > 0 ? energy[3] : 1;
            for (size_t k = 0; k < energy.size(); ++k) voiceBands[k] = energy[k] > 0 ? 10 * std::log10(energy[k] / ref) : 0;
        }
        check();
        report(0.55);

        // 4. The voice, gently polished (fixed, no control: pushing it further only made it sound worse on the Mac):
        // as loud as the original, equalised and lightly compressed, the air the isolation leaves out taken back from
        // the recording while the voice speaks, then as loud as the original again.
        auto finishVoice = [&](const float* x, double db) {
            WavOut voice(to.voice + QStringLiteral(".part"));
            if (!voice.open()) throw Failed{QStringLiteral("Couldn't write the sound.")};
            if (db == 0) voice.write(x, frames);
            else scale(x, frames, db, [&](const float* p, long long n) { voice.write(p, n); });
            if (!voice.close()) throw Failed{QStringLiteral("Couldn't write the sound.")};
        };
        const auto level = loudness(B, frames);
        if (!level) {
            // No voice in it to speak of: as it came out.
            finishVoice(B, 0);
        } else {
            const double target = loudness(A, frames).value_or(*level);
            Scratch polishedFile(dir, memory);
            if (!polishedFile.create(frames)) throw Failed{QStringLiteral("Couldn't write the sound.")};
            float* C = polishedFile.data();
            long long written = 0;
            scale(B, frames, target - *level, [&](const float* p, long long n) {
                std::memcpy(C + written * 2, p, size_t(n) * 8);
                written += n;
            });
            check();
            // AVAudioUnitEQ's shape at Enhance 100%: rumble and boom cut below about 100 Hz, and broad lifts through the
            // voice's body (500 Hz), clarity (1.4 kHz), presence (3.2 kHz) and highs. A voice that's already bright
            // (against a studio voice) gets less of the top, never more: up to 3 dB off, a quarter of how much brighter.
            std::vector<Biquad> eq{Biquad::highPass(100, 0.7071), Biquad::peaking(500, 1.0, 2.5), Biquad::peaking(1400, 1.2, 5.5),
                                   Biquad::peaking(3200, 1.0, 4), Biquad::highShelf(7000, 4)};
            double bright = 0;
            int brightBands = 0;
            for (size_t k = 0; k < bandCentres.size(); ++k)
                if (bandCentres[k] >= 2000) { bright += voiceBands[k] - studioVoice[k]; ++brightBands; }
            const double ease = std::clamp(bright / std::max(brightBands, 1) * 0.25, 0.0, 3.0);
            if (ease >= 0.1) eq.push_back(Biquad::highShelf(4000, -ease));
            // The dynamics processor: light (it keeps the voice's own life), only the loudest words gently, the room
            // between words eased down. Threshold 6 dB over the voice's loudness with 10 dB of headroom above it;
            // 2:1 expansion from 24 dB under it; 4 ms attack, 120 ms release.
            const double threshold = std::clamp(*level + 6, -40.0, 0.0), ratio = std::max(1.0, -threshold / 10);
            const double expandBelow = std::max(-80.0, *level - 24);
            const double attack = std::exp(-1 / (0.004 * kRate)), release = std::exp(-1 / (0.12 * kRate));
            double follow = 0;
            for (long long i = 0; i < frames; ++i) {
                double l = C[i * 2], r = C[i * 2 + 1];
                for (auto& q : eq) { l = q.run(l, 0); r = q.run(r, 1); }
                const double peak = std::max(std::abs(l), std::abs(r));
                follow = peak > follow ? peak + (follow - peak) * attack : peak + (follow - peak) * release;
                const double db = 20 * std::log10(follow + 1e-9);
                double g = 0;
                if (db > threshold) g = (threshold + (db - threshold) / ratio) - db;
                else if (db < expandBelow) g = std::max(-40.0, db - expandBelow);
                const double k = g == 0 ? 1.0 : std::pow(10, g / 20);
                C[i * 2] = float(l * k);
                C[i * 2 + 1] = float(r * k);
                if ((i & 0xFFFF) == 0) {
                    report(0.6 + 0.25 * double(i) / double(frames));
                    check();
                }
            }
            // The recording's own air (above about 10.5 kHz) added while the voice speaks: the gate follows the isolated
            // voice, opening over about 10 dB from 25 dB under its usual level, so hiss in the pauses stays out. Only
            // what's above the recording's own hiss up there is added: none at the hiss's level, all at 4 times its power.
            {
                const double hiss = airInPauses(A, B, frames);
                Biquad hp = Biquad::highPass(10500, 0.7071);
                const double att = std::exp(-1 / (0.005 * kRate)), rel = std::exp(-1 / (0.08 * kRate));
                const double smooth = std::exp(-1 / (0.05 * kRate));
                const double floor = *level - 25;
                double gateFollow = 0, airPower = 0;
                for (long long i = 0; i < frames; ++i) {
                    const double speak = std::max(std::abs(B[i * 2]), std::abs(B[i * 2 + 1]));
                    gateFollow = speak > gateFollow ? speak + (gateFollow - speak) * att : speak + (gateFollow - speak) * rel;
                    const double db = 20 * std::log10(gateFollow + 1e-9);
                    const double gate = std::clamp((db - floor) / 10, 0.0, 1.0);
                    const double airL = hp.run(hp.run(A[i * 2], 0), 2), airR = hp.run(hp.run(A[i * 2 + 1], 1), 3);
                    const double p = (airL * airL + airR * airR) / 2;
                    airPower = p + (airPower - p) * smooth;
                    const double clean = std::clamp((airPower / std::max(hiss, 1e-14) - 1) / 3, 0.0, 1.0);
                    const double open = gate * clean;
                    C[i * 2] += float(airL * open);
                    C[i * 2 + 1] += float(airR * open);
                }
            }
            check();
            report(0.9);
            const double polished = loudness(C, frames).value_or(*level);
            finishVoice(C, target - polished);
        }
        report(0.98);
        // Under their final names, the voice last, so a half-made pair is never taken as ready.
        for (const QString& path : {to.rest, to.voice}) {
            QFile::remove(path);
            if (!QFile::rename(path + QStringLiteral(".part"), path)) throw Failed{QStringLiteral("Couldn't write the sound.")};
        }
        report(1);
        return true;
    } catch (const Failed& f) {
        QFile::remove(to.rest + QStringLiteral(".part"));
        QFile::remove(to.voice + QStringLiteral(".part"));
        if (error) *error = f.message;
        return false;
    }
}

} // namespace er::AudioEnhancer
