#include "Loudness.h"
#include "Equalizer.h"
#include <algorithm>
#include <cmath>

namespace er::LoudnessMeter {

namespace {
struct Biquad {
    double b0, b1, b2, a1, a2;
    double z1 = 0, z2 = 0;
    double run(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};
// K-weighting at 48 kHz: a high shelf, then a high-pass.
Biquad shelf() { return {1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585}; }
Biquad highPass() { return {1, -2, 1, -1.99004745483398, 0.99007225036621}; }
double lufs(double power) { return -0.691 + 10 * std::log10(std::max(power, 1e-12)); }
double db(float v) { return v > 0 ? 20 * std::log10(double(v)) : -120; }
} // namespace

struct Meter::Impl {
    Biquad l0 = shelf(), l1 = highPass(), r0 = shelf(), r1 = highPass();
    static constexpr int step = 4800;
    std::vector<double> steps;
    double acc = 0;
    int count = 0;
    float peak = 0, truePeak = 0;
    TruePeakDetector detector;
    std::optional<PeakLimiter> limiter;
    float gain = 1;
    std::vector<float> scratch;

    void take(const float* data, size_t frames) {
        truePeak = std::max(truePeak, detector.highest(data, frames));
        for (size_t i = 0; i < frames; ++i) {
            const float l = data[i * 2], r = data[i * 2 + 1];
            peak = std::max({peak, std::abs(l), std::abs(r)});
            const double x = l1.run(l0.run(double(l)));
            const double y = r1.run(r0.run(double(r)));
            acc += x * x + y * y;
            if (++count == step) {
                steps.push_back(acc / step);
                acc = 0;
                count = 0;
            }
        }
    }
};

Meter::Meter(double gainDB, std::optional<double> limitDB) : d(std::make_unique<Impl>()) {
    d->gain = float(std::pow(10.0, gainDB / 20));
    if (limitDB) d->limiter.emplace(*limitDB);
}
Meter::~Meter() = default;

void Meter::push(const float* stereo, size_t frames) {
    if (d->gain == 1 && !d->limiter) { d->take(stereo, frames); return; }
    d->scratch.assign(stereo, stereo + frames * 2);
    if (d->gain != 1) for (float& v : d->scratch) v *= d->gain;
    if (d->limiter) d->limiter->process(d->scratch.data(), frames);
    d->take(d->scratch.data(), frames);
}

std::optional<Result> Meter::finish() {
    // The limiter's last moments, and the detector's.
    std::vector<float> tail = d->limiter ? d->limiter->flush() : std::vector<float>();
    tail.resize(tail.size() + TruePeakDetector::half * 2, 0.0f);
    d->take(tail.data(), tail.size() / 2);
    const auto& steps = d->steps;
    if (steps.size() < 4) return std::nullopt;
    std::vector<double> blocks;
    for (size_t k = 0; k + 4 <= steps.size(); ++k) blocks.push_back((steps[k] + steps[k + 1] + steps[k + 2] + steps[k + 3]) / 4);
    std::vector<double> absolute;
    for (double b : blocks) if (lufs(b) > -70) absolute.push_back(b);
    if (absolute.empty()) return std::nullopt;
    double sum = 0;
    for (double b : absolute) sum += b;
    const double relativeGate = lufs(sum / absolute.size()) - 10;
    double gsum = 0;
    int gn = 0;
    for (double b : absolute) if (lufs(b) > relativeGate) { gsum += b; ++gn; }
    if (gn == 0) return std::nullopt;
    return Result{lufs(gsum / gn), db(d->peak), db(std::max(d->truePeak, d->peak))};
}

std::optional<Result> measure(const std::vector<float>& data, double gainDB, std::optional<double> limitDB) {
    Meter m(gainDB, limitDB);
    m.push(data.data(), data.size() / 2);
    return m.finish();
}

std::optional<Result> measure(const std::function<std::vector<float>()>& next, double gainDB, std::optional<double> limitDB) {
    Meter m(gainDB, limitDB);
    while (true) {
        const auto block = next();
        if (block.empty()) break;
        m.push(block.data(), block.size() / 2);
    }
    return m.finish();
}

std::pair<double, std::optional<double>> targetGain(double target, double ceilingDB, bool alwaysLimit,
                                                    const std::function<std::optional<Result>(double, std::optional<double>)>& measureWith) {
    double gain = 0;
    std::optional<double> limit = alwaysLimit ? std::optional<double>(ceilingDB) : std::nullopt;
    if (auto first = measureWith(0, std::nullopt)) {
        gain = std::min(target - first->lufs, 40.0);
        if (first->truePeakDB + gain > ceilingDB || limit) {
            limit = ceilingDB;
            // Where the loud moments carry much of the loudness, limiting them takes some off, and making that up
            // gives the limiter more to do: a few rounds settle it (one, for most mixes).
            for (int i = 0; i < 4; ++i) {
                auto limited = measureWith(gain, ceilingDB);
                if (!limited) break;
                const double shortBy = target - limited->lufs;
                gain = std::min(gain + shortBy, 40.0);
                if (std::abs(shortBy) < 0.1) break;
            }
        }
    }
    return {gain, limit};
}

} // namespace er::LoudnessMeter
