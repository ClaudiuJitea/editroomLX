// Loudness.swift: integrated loudness (ITU-R BS.1770, LUFS), sample peak and true peak of a mix or a file,
// ported verbatim: K-weighting at 48 kHz, 100 ms steps, 400 ms blocks with 75% overlap, −70 LUFS absolute gate and a
// relative gate 10 LU below. A gain and a true-peak limiter can be applied as the sound is read, as an export with
// them would make it.
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace er::LoudnessMeter {
struct Result {
    double lufs = 0;
    double peakDB = -120;
    /// Including peaks between samples (dBTP).
    double truePeakDB = -120;
};

/// Sound fed a stretch at a time (interleaved stereo at 48 kHz), then measured.
class Meter {
public:
    explicit Meter(double gainDB = 0, std::optional<double> limitDB = std::nullopt);
    ~Meter();
    void push(const float* stereo, size_t frames);
    /// The limiter's last moments, and the result.
    std::optional<Result> finish();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

/// `stereo` is interleaved L/R at 48 kHz.
std::optional<Result> measure(const std::vector<float>& stereo, double gainDB = 0, std::optional<double> limitDB = std::nullopt);
/// Sound from `next` (a stretch at a time, empty when it's all been given).
std::optional<Result> measure(const std::function<std::vector<float>()>& next, double gainDB = 0, std::optional<double> limitDB = std::nullopt);
/// The highest true peak a loudness-targeted export may have: −1 dBTP, as streaming services ask, with room in a
/// compressed file for the encoder's own overshoot.
inline double ceiling(bool wav) { return wav ? -1.1 : -1.5; }
/// The export's loudness target as the Mac reaches it (as Premiere does): every track turned by the same amount, and
/// where that takes peaks over the ceiling, a true-peak limiter on the way out, the loudness it takes off made up in
/// a few rounds. `measureWith(gainDB, limitDB)` measures the mix with them. Gives the gain and the limiter's ceiling
/// (none: no limiter). `alwaysLimit`: the limiter is there anyway (an equalizer can lift peaks past full).
std::pair<double, std::optional<double>> targetGain(double target, double ceilingDB, bool alwaysLimit,
                                                    const std::function<std::optional<Result>(double, std::optional<double>)>& measureWith);
} // namespace er::LoudnessMeter
