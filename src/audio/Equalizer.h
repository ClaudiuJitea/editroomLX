// EqualizerFilter.swift: the equalizer's sound, the low cut and the three bands as four biquads in a row (RBJ
// cookbook), run over interleaved float samples. New settings are glided to sample by sample, so a change never
// clicks. Not safe across threads: each lane owns its own and uses it from one thread at a time.
#pragma once
#include "model/Effects.h"
#include <array>
#include <optional>
#include <vector>

namespace er {

class EqualizerFilter {
public:
    /// One filter's coefficients, divided by a0: b0, b1, b2, a1, a2.
    using Co = std::array<double, 5>;
    static Co flat() { return {1, 0, 0, 0, 0}; }
    static Co bell(double hz, double db, double q, double rate);
    static Co shelf(bool high, double hz, double db, double q, double rate);
    static Co highPass(double hz, double q, double rate);

    /// The settings to play. None, or one that's switched off or flat, leaves the sound alone.
    void set(const std::optional<Equalizer>& eq);
    /// Forgets what went through: for a jump to another place in the sound. Settings land at once after it.
    void reset();
    /// Filters `frames` frames of interleaved samples in place.
    void process(float* samples, int frames, int channels, double rate);
    /// The same for samples that start at timeline time `at`: each clip's stretch with its own settings (and none
    /// between them), gliding from one to the next.
    void process(float* samples, int frames, int channels, double rate, double at, const std::vector<EqualizerSpan>& spans);
    /// Nothing to do: the caller can leave the samples alone.
    bool passes() const { return passes_; }
    /// The magnitude response (dB) at `hz` of the settings now aimed at (for tests).
    double responseDB(double hz, double rate) const;

private:
    static constexpr int sections = 1 + Equalizer::bandCount;
    std::array<Co, sections> coefficients(double rate) const;
    void apply();

    int channels_ = 0;
    double rate_ = 0;
    std::optional<Equalizer> target_;
    std::array<Co, sections> now_{}, aim_{};
    /// Per channel and section: the two state values (transposed direct form II).
    std::vector<std::array<double, 2>> state_;
    bool jump_ = true;
    bool gliding_ = false;
    /// Frames still to filter after the equalizer went, while the filters glide back to nothing.
    int fading_ = 0;
    bool passes_ = true;
};

/// Limiter.swift: a true-peak detector (BS.1770's four-times look between samples) for stereo at 48 kHz.
class TruePeakDetector {
public:
    static constexpr int half = 8;
    /// Takes the next frame; returns the peak for the frame `half` frames back (the gap after it included).
    float push(float l, float r) { return pushAbove(l, r, -1.0f); }
    /// As push, but when the frame's peak can't come out above `floor` (the window's largest sample times the
    /// filters' largest gain doesn't reach it), gives that frame's own sample peak, which is no higher, without
    /// filtering. The meter (only the highest peak counts) and the limiter (only peaks over its ceiling count) get
    /// exactly what push would give them.
    float pushAbove(float l, float r, float floor);
    /// The highest of what push would give for each of these frames (interleaved stereo), worked out a block at a
    /// time across frames (the meter's way: it wants only the highest), leaving the window as push would.
    float highest(const float* stereo, size_t frames);
private:
    /// Each frame written twice, `2 * half` apart, so the last `2 * half` frames always lie in a row (no wrapping in
    /// the filter's loop: the meter runs this for every frame of an export's loudness passes).
    std::array<float, 4 * half> left_{}, right_{};
    int head_ = 0;
};

/// A look-ahead true-peak limiter for stereo at 48 kHz: it turns the sound down just enough, just before each peak
/// that would go over `ceiling`, and back up smoothly after. The sound comes out `latency()` frames late; `flush()`
/// gives the rest.
class PeakLimiter {
public:
    explicit PeakLimiter(double ceilingDB);
    int latency() const { return TruePeakDetector::half + ahead_; }
    /// Limits interleaved stereo in place (each frame coming out `latency()` frames later).
    void process(float* x, size_t frames);
    void process(std::vector<float>& x) { process(x.data(), x.size() / 2); }
    /// What's still inside: `latency()` frames, interleaved.
    std::vector<float> flush();
    float ceiling() const { return ceiling_; }
private:
    void step(float& l, float& r);
    float ceiling_;
    static constexpr int ahead_ = 240;
    double release_;
    TruePeakDetector detector_;
    std::vector<float> delayL_, delayR_;
    int delayHead_ = 0;
    std::vector<std::pair<long long, float>> window_;
    size_t windowStart_ = 0;
    long long frame_ = 0;
    std::vector<double> held_;
    int heldHead_ = 0;
    double heldSum_;
    double gain_ = 1.0;
};

} // namespace er
