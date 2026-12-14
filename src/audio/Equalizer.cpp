#include "Equalizer.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>

namespace er {

namespace {
/// Filters need their frequency under half the sample rate; this keeps it clear of that edge.
double angle(double hz, double rate) { return 2 * M_PI * std::min(hz, 0.45 * rate) / rate; }
} // namespace

EqualizerFilter::Co EqualizerFilter::bell(double hz, double db, double q, double rate) {
    const double a = std::pow(10.0, db / 40), w = angle(hz, rate), al = std::sin(w) / (2 * q), c = std::cos(w), a0 = 1 + al / a;
    return {(1 + al * a) / a0, -2 * c / a0, (1 - al * a) / a0, -2 * c / a0, (1 - al / a) / a0};
}

EqualizerFilter::Co EqualizerFilter::shelf(bool high, double hz, double db, double q, double rate) {
    const double a = std::pow(10.0, db / 40), w = angle(hz, rate), c = (high ? -1 : 1) * std::cos(w), s = 2 * std::sqrt(a) * std::sin(w) / (2 * q);
    const double a0 = (a + 1) + (a - 1) * c + s, k = high ? -1.0 : 1.0;
    return {a * ((a + 1) - (a - 1) * c + s) / a0, k * 2 * a * ((a - 1) - (a + 1) * c) / a0,
            a * ((a + 1) - (a - 1) * c - s) / a0, k * -2 * ((a - 1) + (a + 1) * c) / a0, ((a + 1) + (a - 1) * c - s) / a0};
}

EqualizerFilter::Co EqualizerFilter::highPass(double hz, double q, double rate) {
    const double w = angle(hz, rate), c = std::cos(w), al = std::sin(w) / (2 * q), a0 = 1 + al;
    return {(1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0, -2 * c / a0, (1 - al) / a0};
}

std::array<EqualizerFilter::Co, EqualizerFilter::sections> EqualizerFilter::coefficients(double rate) const {
    std::array<Co, sections> one;
    one.fill(flat());
    if (target_ && rate > 0) {
        if (target_->cutRumble) one[0] = highPass(Equalizer::rumbleHz, Equalizer::rumbleQ, rate);
        const auto b = target_->bands();
        for (int i = 0; i < Equalizer::bandCount; ++i) {
            if (std::abs(b[size_t(i)].db) <= 0.001) continue;
            one[size_t(i + 1)] = i == 1 ? bell(b[size_t(i)].hz, b[size_t(i)].db, b[size_t(i)].q, rate)
                                        : shelf(i == 2, b[size_t(i)].hz, b[size_t(i)].db, b[size_t(i)].q, rate);
        }
    }
    return one;
}

void EqualizerFilter::apply() {
    aim_ = coefficients(rate_);
    if (jump_) { now_ = aim_; gliding_ = false; }
    else gliding_ = now_ != aim_;
}

void EqualizerFilter::set(const std::optional<Equalizer>& eq) {
    const std::optional<Equalizer> live = eq && eq->active() ? eq : std::nullopt;
    const bool same = live.has_value() == target_.has_value() && (!live || live->same(*target_));
    if (same) return;
    if (!live && !jump_) fading_ = int(0.05 * std::max(rate_, 48000.0));
    target_ = live;
    apply();
    passes_ = !target_ && fading_ == 0;
}

void EqualizerFilter::reset() {
    for (auto& s : state_) s = {0, 0};
    jump_ = true;
    fading_ = 0;
    apply();
    passes_ = !target_;
}

void EqualizerFilter::process(float* x, int frames, int ch, double rate) {
    if (frames <= 0 || ch <= 0 || rate <= 0) return;
    if (ch != channels_ || rate != rate_) {
        channels_ = ch;
        rate_ = rate;
        jump_ = true;
        state_.assign(size_t(ch) * sections, {0, 0});
        apply();
    }
    jump_ = false;
    // About 10 ms to arrive (vDSP's targets, at 1/(0.003 · rate) of the way each sample).
    const double glide = 1 / (0.003 * rate);
    for (int f = 0; f < frames; ++f) {
        if (gliding_) {
            bool still = false;
            for (int s = 0; s < sections; ++s)
                for (int k = 0; k < 5; ++k) {
                    double& c = now_[size_t(s)][size_t(k)];
                    const double d = aim_[size_t(s)][size_t(k)] - c;
                    if (std::abs(d) > 1e-6) { c += d * glide; still = true; } else c = aim_[size_t(s)][size_t(k)];
                }
            gliding_ = still;
        }
        for (int c = 0; c < ch; ++c) {
            double v = x[size_t(f) * ch + c];
            for (int s = 0; s < sections; ++s) {
                const Co& k = now_[size_t(s)];
                auto& z = state_[size_t(c) * sections + s];
                const double y = k[0] * v + z[0];
                z[0] = k[1] * v - k[3] * y + z[1];
                z[1] = k[2] * v - k[4] * y;
                v = y;
            }
            x[size_t(f) * ch + c] = float(v);
        }
    }
    if (!target_) fading_ = std::max(0, fading_ - frames);
    passes_ = !target_ && fading_ == 0;
}

void EqualizerFilter::process(float* x, int frames, int ch, double rate, double at, const std::vector<EqualizerSpan>& spans) {
    int done = 0;
    while (done < frames) {
        const double now = at + double(done) / rate;
        const EqualizerSpan* span = nullptr;
        double next = std::numeric_limits<double>::infinity();
        for (const auto& s : spans) {
            if (!span && now >= s.start - 1e-9 && now < s.end) span = &s;
            if (s.start > now + 1e-9) next = std::min(next, s.start);
            if (s.end > now + 1e-9) next = std::min(next, s.end);
        }
        const int n = std::isfinite(next) ? std::min(frames - done, std::max(1, int(std::ceil((next - now) * rate)))) : frames - done;
        set(span ? std::optional<Equalizer>(span->eq) : std::nullopt);
        if (!passes_) process(x + size_t(done) * ch, n, ch, rate);
        done += n;
    }
}

double EqualizerFilter::responseDB(double hz, double rate) const {
    const auto co = coefficients(rate);
    const std::complex<double> z = std::polar(1.0, -2 * M_PI * hz / rate);
    std::complex<double> h = 1;
    for (const Co& k : co) h *= (k[0] + k[1] * z + k[2] * z * z) / (1.0 + k[3] * z + k[4] * z * z);
    return 20 * std::log10(std::abs(h));
}

// MARK: Limiter

namespace {
/// Interpolation coefficients for the three points in each gap: a Hann-windowed sinc, `2 * half` taps each.
const std::array<std::array<float, 2 * TruePeakDetector::half>, 3>& phases() {
    static const auto p = [] {
        std::array<std::array<float, 2 * TruePeakDetector::half>, 3> out{};
        const double at[3] = {0.25, 0.5, 0.75};
        const int half = TruePeakDetector::half;
        for (int i = 0; i < 3; ++i) {
            double c[2 * TruePeakDetector::half];
            double sum = 0;
            for (int j = -(half - 1), n = 0; j <= half; ++j, ++n) {
                const double x = at[i] - j;
                const double sinc = std::sin(M_PI * x) / (M_PI * x);
                const double w = 0.5 + 0.5 * std::cos(M_PI * x / (half + 0.5));
                c[n] = sinc * w;
                sum += c[n];
            }
            for (int n = 0; n < 2 * half; ++n) out[size_t(i)][size_t(n)] = float(c[n] / sum);
        }
        return out;
    }();
    return p;
}
} // namespace

float TruePeakDetector::pushAbove(float l, float r, float floor) {
    constexpr int n = 2 * half;
    left_[size_t(head_)] = left_[size_t(head_ + n)] = l;
    right_[size_t(head_)] = right_[size_t(head_ + n)] = r;
    head_ = (head_ + 1) % n;
    // The last n frames in a row, oldest first; the frame `half` back sits at half - 1.
    const float* wl = left_.data() + head_;
    const float* wr = right_.data() + head_;
    float peak = std::max(std::abs(wl[half - 1]), std::abs(wr[half - 1]));
    static const auto& filters = phases();
    // The most any phase can give: the window's largest sample times its coefficients' total size (a little over 1,
    // rounded up a hair against float rounding in the sums).
    static const float reach = [] {
        float most = 0;
        for (const auto& c : phases()) {
            float sum = 0;
            for (float v : c) sum += std::abs(v);
            most = std::max(most, sum);
        }
        return most * 1.0001f;
    }();
    if (floor >= 0) {
        float m = 0;
#pragma omp simd reduction(max : m)
        for (int j = 0; j < n; ++j) {
            const float a = std::abs(wl[j]), b = std::abs(wr[j]);
            m = m > a ? m : a;
            m = m > b ? m : b;
        }
        if (m * reach <= floor) return peak;
    }
    for (const auto& c : filters) {
        float a = 0, b = 0;
        for (int j = 0; j < n; ++j) {
            a += c[size_t(j)] * wl[j];
            b += c[size_t(j)] * wr[j];
        }
        peak = std::max({peak, std::abs(a), std::abs(b)});
    }
    return peak;
}

float TruePeakDetector::highest(const float* stereo, size_t frames) {
    constexpr int n = 2 * half;
    constexpr size_t block = 4096;
    float most = 0;
    // The window so far (the last n − 1 frames, as push keeps them), then the block, a channel at a time.
    std::vector<float> l(block + n - 1), r(block + n - 1);
    static const auto& filters = phases();
    for (size_t at = 0; at < frames; at += block) {
        const size_t m = std::min(block, frames - at);
        for (int j = 0; j < n - 1; ++j) {
            l[size_t(j)] = left_[size_t(head_ + 1 + j)];
            r[size_t(j)] = right_[size_t(head_ + 1 + j)];
        }
        for (size_t i = 0; i < m; ++i) {
            l[n - 1 + i] = stereo[(at + i) * 2];
            r[n - 1 + i] = stereo[(at + i) * 2 + 1];
        }
        // Output t is what push gives for frame at + t: the window l[t … t + n − 1]. Each sum runs over the taps in
        // the same order as push's, so the values are the same; the loop runs across frames, which vectorises.
        // (omp simd: GCC's -O2 won't vectorise these on its own; each output is its own sum, so lanes change nothing.)
        const float* lp = l.data();
        const float* rp = r.data();
#pragma omp simd reduction(max : most)
        for (size_t t = 0; t < m; ++t) {
            const float a = std::abs(lp[t + half - 1]), b = std::abs(rp[t + half - 1]);
            most = std::max(most, std::max(a, b));
        }
        for (const auto& c : filters) {
            const float* cp = c.data();
            for (const float* xs : {lp, rp}) {
#pragma omp simd reduction(max : most)
                for (size_t t = 0; t < m; ++t) {
                    float a = 0;
                    for (int j = 0; j < n; ++j) a += cp[j] * xs[t + size_t(j)];
                    most = std::max(most, std::abs(a));
                }
            }
        }
        // The window as push would leave it: the last n frames written twice, oldest at head 0.
        for (int j = 0; j < n; ++j) {
            const size_t k = m + size_t(j) - 1;
            left_[size_t(j)] = left_[size_t(j + n)] = l[k];
            right_[size_t(j)] = right_[size_t(j + n)] = r[k];
        }
        head_ = 0;
    }
    return most;
}

PeakLimiter::PeakLimiter(double ceilingDB)
    : ceiling_(float(std::pow(10.0, ceilingDB / 20))), release_(std::exp(-1 / (0.08 * 48000))),
      delayL_(size_t(TruePeakDetector::half + ahead_)), delayR_(size_t(TruePeakDetector::half + ahead_)),
      held_(size_t(ahead_), 1.0), heldSum_(double(ahead_)) {
    window_.reserve(1024);
}

void PeakLimiter::process(float* x, size_t frames) {
    for (size_t i = 0; i < frames; ++i) step(x[i * 2], x[i * 2 + 1]);
}

std::vector<float> PeakLimiter::flush() {
    std::vector<float> out(size_t(latency()) * 2, 0.0f);
    process(out);
    return out;
}

void PeakLimiter::step(float& l, float& r) {
    // The gain allowed for the frame `half` back.
    const float peak = detector_.pushAbove(l, r, ceiling_);
    const float allowed = peak > ceiling_ ? ceiling_ / peak : 1.0f;
    while (window_.size() > windowStart_ && window_.back().second >= allowed) window_.pop_back();
    window_.emplace_back(frame_, allowed);
    while (window_[windowStart_].first <= frame_ - (ahead_ + 1)) ++windowStart_;
    if (windowStart_ > 512) { window_.erase(window_.begin(), window_.begin() + long(windowStart_)); windowStart_ = 0; }
    ++frame_;
    // Holding the lowest gain over the look-ahead, then averaging it over the same length, means the gain has come
    // all the way down by the time each peak comes out, having got there smoothly.
    const double low = window_[windowStart_].second;
    heldSum_ += low - held_[size_t(heldHead_)];
    held_[size_t(heldHead_)] = low;
    heldHead_ = (heldHead_ + 1) % int(held_.size());
    const double target = std::min(1.0, heldSum_ / double(held_.size()));
    // Down at once (the average already eased it); back up gently.
    gain_ = target < gain_ ? target : target - (target - gain_) * release_;
    const float outL = delayL_[size_t(delayHead_)], outR = delayR_[size_t(delayHead_)];
    delayL_[size_t(delayHead_)] = l;
    delayR_[size_t(delayHead_)] = r;
    delayHead_ = (delayHead_ + 1) % int(delayL_.size());
    // A last guard against rounding: never past the ceiling on a sample.
    const float g = float(gain_);
    l = std::max(-ceiling_, std::min(ceiling_, outL * g));
    r = std::max(-ceiling_, std::min(ceiling_, outR * g));
}

} // namespace er
