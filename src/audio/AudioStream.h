// AudioStream (AudioStream.swift): the player's sound. The audio clock is the master: the picture shows
// whatever time is being heard. Each track is its own lane, rendered ahead (0.2 s) on a feeder thread and
// mixed in the device callback with the lane's volume, so muting and soloing are heard at once. Looping
// wraps the feed at the loop's end, so it's gapless. Output through miniaudio (PipeWire/PulseAudio, ALSA).
#pragma once
#include "Mixer.h"
#include <atomic>
#include <functional>
#include <memory>

namespace er {

class AudioStream {
public:
    AudioStream();
    ~AudioStream();
    /// Whether an output device opened (headless machines have none: the clock then runs on its own).
    bool hasDevice() const;
    QString deviceName() const;

    void setPlan(const AudioPlan& plan);
    /// Each track's level: its gain, or 0 when muted or another is soloed (heard at once).
    void setTrackLevels(const std::map<Uuid, double>& levels);
    /// What's looped (nil: nothing). Playing, it takes effect from what's queued next.
    void setLoop(std::optional<std::pair<double, double>> span);
    /// How fast it plays, for watching only (Playback Speed; the pitch is kept). Used from the next start.
    void setRate(double rate);
    double rate() const;
    void play(double from);
    void pause();
    void seek(double t);
    bool isPlaying() const;
    /// The timeline time being heard now: what was handed to the output, less what's still on its way to the ears
    /// (`outputLatency`).
    double currentTime() const;
    /// Set when the feed reached the end of the timeline (not looping) and everything queued was heard.
    bool ended() const;
    /// Set once each time a loop went round; cleared by reading.
    bool takeWrap();
    /// How long sound handed over takes to be heard: the device's buffer plus the output's own delay.
    double outputLatency() const;
    /// The output's own delay as the sound server reports it (Bluetooth headphones: 0.15–0.3 s).
    double sinkLatency() const;
    /// Testing: how much sound is queued ahead of what's been handed over, in seconds.
    double queuedAhead() const;
    /// Testing: sees everything handed over (interleaved stereo), before the output does.
    void setTap(std::function<void(const float*, int frames)> tap);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace er
