// AudioEnhancer (AudioEnhancer.swift): a file's sound split for Voice Isolation, made once and kept on disk: the
// voice on its own, gently polished, and everything else (the sound with the voice taken out). An isolated clip plays
// a mix of the two, so its slider changes nothing but the mix. Both line up with the file's own time.
//
// The Mac takes the voice out with Apple's AUSoundIsolation; Linux has none, so RNNoise 0.2 (Xiph, BSD; vendored in
// third_party/rnnoise) does it here. The rest of the recipe is the Mac's: lined up with the original by measuring,
// everything else as the original less the voice, the voice levelled, equalised, lightly compressed, given back the
// recording's air while it speaks, and as loud as the original. Apple's EQ and dynamics units are biquads and a
// compressor/expander written out here.
#pragma once
#include <QString>
#include <atomic>
#include <functional>
#include <optional>

namespace er::AudioEnhancer {

struct Stems {
    /// The voice on its own, with a fixed, gentle polish.
    QString voice;
    /// Everything else.
    QString rest;
};

QString folder();
/// Named from the file (as reversed sound is) and the recipe's version, so a better recipe makes them again.
Stems stems(const QString& source);
bool ready(const Stems& s);
/// Their length in seconds (16-bit stereo WAV at 48 kHz), if they're made.
std::optional<double> length(const Stems& s);

/// Makes the two (blocking). `progress` goes 0...1. Fails (with the message in `error`) if the sound can't be read
/// or `cancel` is set.
bool render(const QString& source, const Stems& to, const std::function<void(double)>& progress = {},
            const std::atomic<bool>* cancel = nullptr, QString* error = nullptr);

/// How many frames `voice` runs behind `original` (negative: ahead), up to `reach` either way: where the two line up
/// best, weighting the highs, over a few seconds from the middle. Both interleaved stereo at 48 kHz. (For tests.)
int offset(const float* voice, const float* original, long long frames, int reach);

} // namespace er::AudioEnhancer
