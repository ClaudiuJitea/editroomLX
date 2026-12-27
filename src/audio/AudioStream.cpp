#include "AudioStream.h"
#include <QString>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <cmath>
#include <mutex>
#include <signalsmith-stretch.h>
#include <thread>
#include <vector>

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include <miniaudio.h>

namespace er {

namespace {
constexpr int kRate = 48000;
/// How far ahead of what's heard the sound is queued: enough to ride out a busy moment, little enough
/// that a change is heard soon after it's made.
constexpr double kAhead = 0.2;
/// How much of what's queued still plays when the edit changes, while the new sound is made.
constexpr double kSplice = 0.08;
constexpr int kBlock = 1024;

/// How much later than it's handed over the output plays sound: a few tens of ms for the speakers, around
/// 0.15–0.3 s for Bluetooth headphones, which take the sound that long to send (AirPods: about 171 ms). Read from
/// the sound server (PipeWire, or PulseAudio) as a stream's `sink_usec` ("the time a sample takes to be played on
/// the sink"), on a short silent probe stream through libpulse (LGPL, loaded when it's there; nothing is linked).
/// 0 when it can't be read.
double measureSinkLatency() {
    if (const QByteArray forced = qgetenv("EDITROOM_SINK_LATENCY"); !forced.isEmpty()) return forced.toDouble();
    static void* lib = dlopen("libpulse.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return 0;
    auto sym = [](const char* n) { return dlsym(lib, n); };
    using P = void*;
    struct SampleSpec { int format; uint32_t rate; uint8_t channels; };
    static auto loopNew = reinterpret_cast<P (*)()>(sym("pa_threaded_mainloop_new"));
    static auto loopApi = reinterpret_cast<P (*)(P)>(sym("pa_threaded_mainloop_get_api"));
    static auto loopStart = reinterpret_cast<int (*)(P)>(sym("pa_threaded_mainloop_start"));
    static auto loopStop = reinterpret_cast<void (*)(P)>(sym("pa_threaded_mainloop_stop"));
    static auto loopFree = reinterpret_cast<void (*)(P)>(sym("pa_threaded_mainloop_free"));
    static auto loopLock = reinterpret_cast<void (*)(P)>(sym("pa_threaded_mainloop_lock"));
    static auto loopUnlock = reinterpret_cast<void (*)(P)>(sym("pa_threaded_mainloop_unlock"));
    static auto ctxNew = reinterpret_cast<P (*)(P, const char*)>(sym("pa_context_new"));
    static auto ctxConnect = reinterpret_cast<int (*)(P, const char*, int, P)>(sym("pa_context_connect"));
    static auto ctxState = reinterpret_cast<int (*)(P)>(sym("pa_context_get_state"));
    static auto ctxDisconnect = reinterpret_cast<void (*)(P)>(sym("pa_context_disconnect"));
    static auto ctxUnref = reinterpret_cast<void (*)(P)>(sym("pa_context_unref"));
    static auto streamNew = reinterpret_cast<P (*)(P, const char*, const SampleSpec*, P)>(sym("pa_stream_new"));
    static auto streamConnect = reinterpret_cast<int (*)(P, const char*, P, int, P, P)>(sym("pa_stream_connect_playback"));
    static auto streamState = reinterpret_cast<int (*)(P)>(sym("pa_stream_get_state"));
    static auto streamWrite = reinterpret_cast<int (*)(P, const void*, size_t, P, int64_t, int)>(sym("pa_stream_write"));
    static auto streamTiming = reinterpret_cast<const uint8_t* (*)(P)>(sym("pa_stream_get_timing_info"));
    static auto streamDisconnect = reinterpret_cast<int (*)(P)>(sym("pa_stream_disconnect"));
    static auto streamUnref = reinterpret_cast<void (*)(P)>(sym("pa_stream_unref"));
    if (!loopNew || !loopApi || !loopStart || !loopStop || !loopFree || !loopLock || !loopUnlock || !ctxNew || !ctxConnect || !ctxState ||
        !ctxDisconnect || !ctxUnref || !streamNew || !streamConnect || !streamState || !streamWrite || !streamTiming || !streamDisconnect || !streamUnref)
        return 0;
    P loop = loopNew();
    if (!loop) return 0;
    P ctx = ctxNew(loopApi(loop), "Editroom");
    double result = 0;
    P stream = nullptr;
    // Polled for a state, at most a second: true once it's `ready`, false if it failed.
    auto waitFor = [&](auto state, P obj, int ready, int failed, int terminated) {
        for (int i = 0; i < 100; ++i) {
            loopLock(loop);
            const int st = state(obj);
            loopUnlock(loop);
            if (st == ready) return true;
            if (st == failed || st == terminated) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    };
    if (ctx && ctxConnect(ctx, nullptr, 0, nullptr) >= 0 && loopStart(loop) >= 0 && waitFor(ctxState, ctx, 4 /* READY */, 5, 6)) {
        const SampleSpec spec{5 /* FLOAT32LE */, uint32_t(kRate), 2};
        loopLock(loop);
        stream = streamNew(ctx, "latency probe", &spec, nullptr);
        // Interpolated and automatically updated timing, so `sink_usec` is filled in.
        if (stream) streamConnect(stream, nullptr, nullptr, 0x2 | 0x8, nullptr, nullptr);
        loopUnlock(loop);
        if (stream && waitFor(streamState, stream, 2 /* READY */, 3, 4)) {
            // A tenth of a second of silence, so the stream runs and the server times the output.
            const std::vector<float> silence(size_t(kRate / 10) * 2, 0.0f);
            loopLock(loop);
            streamWrite(stream, silence.data(), silence.size() * sizeof(float), nullptr, 0, 0);
            loopUnlock(loop);
            // Read for a little while and keep the largest: the first readings come before the output has timed it.
            for (int i = 0; i < 6; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
                loopLock(loop);
                // pa_timing_info: struct timeval timestamp (16 bytes), int synchronized_clocks (+4 padding), then
                // pa_usec_t sink_usec at byte 24 (unchanged since PulseAudio 0.9).
                if (const uint8_t* ti = streamTiming(stream)) {
                    uint64_t usec = 0;
                    std::memcpy(&usec, ti + 24, sizeof usec);
                    result = std::max(result, double(usec) / 1e6);
                }
                loopUnlock(loop);
            }
        }
    }
    loopLock(loop);
    if (stream) { streamDisconnect(stream); streamUnref(stream); }
    if (ctx) { ctxDisconnect(ctx); ctxUnref(ctx); }
    loopUnlock(loop);
    loopStop(loop);
    loopFree(loop);
    return std::clamp(result, 0.0, 1.0);
}

double steadyNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Block {
    double time = 0;             // timeline time of the first frame
    int frames = 0;
    double speed = 1;            // seconds of the timeline played in one second
    std::vector<std::vector<float>> lanes; // interleaved stereo per lane
    std::vector<Uuid> laneTracks;
    bool end = false;            // the timeline's end (nothing after)
    bool wrap = false;           // the first block after a loop went round
    double until() const { return time + double(frames) * speed / kRate; }
};

/// Where each stretch of what's handed over starts, for telling which timeline time is being heard.
struct Stretch {
    int64_t at = 0;              // frames handed over before it
    double time = 0;
    double speed = 1;
};
} // namespace

struct AudioStream::Impl {
    ma_device device{};
    bool deviceOK = false;
    QString deviceName;
    /// Only the feeder's thread touches the mixer: a new plan waits in `nextPlan` until the feeder takes it up, so
    /// neither the interface nor the output ever waits for sound being made.
    Mixer mixer{kRate};
    std::optional<AudioPlan> nextPlan;
    std::mutex lock;
    std::condition_variable wake;
    std::deque<Block> queue;
    size_t readPos = 0; // frames of queue.front() already played
    std::map<Uuid, float> laneVolume;
    std::atomic<bool> playing{false};
    /// Counts every change to what's to be played: a block made for how things were is thrown away.
    uint64_t generation = 0;
    /// The output's own delay (Bluetooth headphones), from the sound server.
    std::atomic<double> sinkLatency{0};
    std::thread prober;
    std::condition_variable probeWake;
    std::mutex probeLock;
    bool probeNow = true;
    std::atomic<bool> endedFlag{false};
    std::atomic<bool> wrapped{false};
    double feedTime = 0;
    std::optional<std::pair<double, double>> loop;
    double duration = 0;
    double speed = 1;
    std::atomic<bool> stop{false};
    std::thread feeder;
    // Without a device: the clock runs on the system clock.
    std::chrono::steady_clock::time_point started;
    int64_t consumedFrames = 0;
    std::vector<float> scratch;
    std::function<void(const float*, int)> tap;

    /// What's been handed over, for `currentTime`.
    struct Clock {
        std::vector<Stretch> stretches;
        int64_t handed = 0;      // frames of sound since playing started
        double until = 0;        // the timeline time they end at
        double at = 0;           // when the last ones were handed over (steady clock)
        double endedAt = -1;     // when everything up to the end was
        double resting = 0;      // the time while not playing
    } clock;
    mutable std::mutex clockLock;

    /// Playing faster or slower than normal: each lane's sound stretched, its pitch kept.
    struct Shift {
        std::vector<std::unique_ptr<signalsmith::stretch::SignalsmithStretch<float>>> lanes;
        uint64_t generation = 0;
        bool ready = false;
        int64_t readAt = 0;      // the timeline frame read next (ahead of what comes out)
        double debt = 0;         // fractional input frames owed
        std::vector<float> in, l, r, outL, outR;
    } shift;

    void callback(float* out, ma_uint32 frames) {
        std::memset(out, 0, size_t(frames) * 2 * sizeof(float));
        if (!playing) return;
        {
            // Held for moments only (never while sound's being made), so this doesn't wait.
            std::lock_guard g(lock);
            consume(out, frames);
        }
        wake.notify_all();
    }

    /// Plays `frames` from the queue into `out` (lock held).
    void consume(float* out, ma_uint32 frames) {
        ma_uint32 done = 0;
        std::lock_guard cg(clockLock);
        while (done < frames && !queue.empty()) {
            Block& b = queue.front();
            if (readPos == 0) {
                if (b.wrap) wrapped = true;
                if (clock.stretches.empty() || b.wrap || std::abs(b.time - clock.until) > 1e-6 || clock.stretches.back().speed != b.speed) {
                    clock.stretches.push_back({clock.handed, b.time, b.speed});
                    // Those long since heard are let go.
                    while (clock.stretches.size() > 2 && clock.stretches[1].at < clock.handed - 3 * kRate) clock.stretches.erase(clock.stretches.begin());
                }
            }
            const ma_uint32 n = std::min<ma_uint32>(frames - done, ma_uint32(b.frames - int(readPos)));
            for (size_t l = 0; l < b.lanes.size(); ++l) {
                auto it = laneVolume.find(b.laneTracks[l]);
                const float v = it == laneVolume.end() ? 1.0f : it->second;
                if (v == 0) continue;
                const float* src = b.lanes[l].data() + readPos * 2;
                for (ma_uint32 i = 0; i < n * 2; ++i) out[done * 2 + i] += src[i] * v;
            }
            readPos += n;
            done += n;
            clock.handed += n;
            clock.until = b.time + double(readPos) * b.speed / kRate;
            if (readPos >= size_t(b.frames)) {
                if (b.end) { clock.endedAt = steadyNow(); endedFlag = true; }
                queue.pop_front();
                readPos = 0;
            }
        }
        clock.at = steadyNow();
        if (tap) tap(out, int(frames));
    }

    static void dataCallback(ma_device* dev, void* out, const void*, ma_uint32 frames) {
        static_cast<Impl*>(dev->pUserData)->callback(static_cast<float*>(out), frames);
    }

    double latency() const {
        const double sink = sinkLatency;
        if (!deviceOK) return sink;
        return double(device.playback.internalPeriodSizeInFrames * device.playback.internalPeriods) / kRate + sink;
    }

    /// What's heard now: what was handed over, less what's still on its way (the device's buffer and the output's own
    /// delay), never before where the sound last started.
    double now() const {
        const double lag = latency();
        std::lock_guard g(clockLock);
        if (!playing) return clock.resting;
        if (clock.stretches.empty()) return clock.resting;
        // Between one hand-over and the next the clock runs on, as the sound does; the end's plays out on it.
        double pos = double(clock.handed) - lag * kRate;
        const double since = std::max(0.0, steadyNow() - (clock.endedAt >= 0 ? clock.endedAt : clock.at)) * kRate;
        pos = std::min(double(clock.handed), pos + (clock.endedAt >= 0 ? since : std::min(since, 0.05 * kRate)));
        const Stretch* s = &clock.stretches.front();
        for (const auto& x : clock.stretches) if (double(x.at) <= pos) s = &x;
        double t = s->time + std::max(0.0, pos - double(s->at)) * s->speed / kRate;
        if (s == &clock.stretches.back()) t = std::min(t, std::max(clock.until, s->time));
        return t;
    }

    double queuedSeconds() const {
        double s = 0;
        for (const auto& b : queue) s += double(b.frames) / kRate;
        return s - double(readPos) / kRate;
    }

    /// The loop, within the edit (nil: nothing to go round).
    std::optional<std::pair<double, double>> span() const {
        if (!loop) return std::nullopt;
        const double end = std::min(loop->second, duration);
        if (!(end - loop->first > 1.0 / kRate)) return std::nullopt;
        return std::make_pair(loop->first, end);
    }

    /// The edit or the loop changed while playing (lock held): `keep` seconds of what's queued stand, as far as they
    /// still belong, and what follows them is made anew.
    void revise(double keep) {
        ++generation;
        if (!playing) return;
        const auto round = span();
        std::deque<Block> kept;
        {
            std::lock_guard g(clockLock);
            feedTime = clock.stretches.empty() ? clock.resting : clock.until;
        }
        int64_t left = int64_t(keep * kRate);
        bool first = true;
        for (auto& b : queue) {
            const int from = first ? int(readPos) : 0;
            if (b.wrap && from == 0) break;
            const double limit = round && b.time < round->second ? round->second : duration;
            if (round && b.time >= round->second) break;
            const int most = int(std::min<int64_t>(b.frames, int64_t(std::ceil((limit - b.time) * kRate / b.speed - 1e-6))));
            const int until = int(std::min<int64_t>(most, from + left));
            if (until <= from) break;
            const bool whole = until == b.frames;
            left -= until - from;
            b.frames = until;
            b.end = false;
            feedTime = b.until();
            kept.push_back(std::move(b));
            first = false;
            if (!whole) break;
        }
        if (first) readPos = 0;
        if (!round && !kept.empty() && feedTime >= duration - 1e-9) kept.back().end = true;
        queue = std::move(kept);
    }

    /// Without a device, the queue is played out on the system clock, as the device would (lock held).
    void playOut() {
        const int64_t due = int64_t(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() * kRate);
        if (due <= consumedFrames) return;
        scratch.assign(size_t(due - consumedFrames) * 2, 0.0f);
        consume(scratch.data(), ma_uint32(due - consumedFrames));
        consumedFrames = due;
    }

    /// `frames` of a lane's sound at normal speed from timeline frame `at`, going round `round` (feeder only).
    void readLane(size_t lane, int64_t at, int frames, const std::optional<std::pair<double, double>>& round, double length, std::vector<float>& out) {
        out.clear();
        const int64_t start = round ? std::llround(round->first * kRate) : 0, end = std::llround((round ? round->second : length) * kRate);
        while (int(out.size() / 2) < frames) {
            const int want = frames - int(out.size() / 2);
            if (at >= end) {
                if (!round || end <= start) { out.resize(size_t(frames) * 2, 0.0f); return; }
                at = start + (at - start) % (end - start);
            }
            const int n = int(std::min<int64_t>(want, end - at));
            mixer.renderLane(lane, double(at) / kRate, n, out);
            at += n;
        }
    }

    /// One block from `t`, at `rate` times normal speed (feeder only, no lock held).
    void make(Block& b, double t, double rate, uint64_t gen, const std::optional<std::pair<double, double>>& round, double length) {
        const auto& lanes = mixer.plan().lanes;
        b.lanes.resize(lanes.size());
        for (size_t l = 0; l < lanes.size(); ++l) b.laneTracks.push_back(lanes[l].track);
        if (rate == 1) {
            shift.ready = false;
            for (size_t l = 0; l < lanes.size(); ++l) mixer.renderLane(l, t, b.frames, b.lanes[l]);
            return;
        }
        auto split = [this](std::vector<float>& in) {
            const size_t n = in.size() / 2;
            shift.l.resize(n);
            shift.r.resize(n);
            for (size_t i = 0; i < n; ++i) { shift.l[i] = in[i * 2]; shift.r[i] = in[i * 2 + 1]; }
        };
        if (!shift.ready || shift.generation != gen || shift.lanes.size() != lanes.size()) {
            shift.lanes.resize(lanes.size());
            shift.readAt = std::llround(t * kRate);
            shift.debt = 0;
            int ahead = 0;
            for (size_t l = 0; l < lanes.size(); ++l) {
                auto& s = shift.lanes[l];
                if (!s) {
                    s = std::make_unique<signalsmith::stretch::SignalsmithStretch<float>>();
                    s->presetDefault(2, float(kRate));
                }
                s->reset();
                // Pre-roll, so the first samples out are those at `t`.
                ahead = s->outputSeekLength(float(rate));
                readLane(l, shift.readAt, ahead, round, length, shift.in);
                split(shift.in);
                float* ins[2] = {shift.l.data(), shift.r.data()};
                s->outputSeek(ins, ahead);
            }
            shift.readAt += ahead;
            shift.ready = true;
            shift.generation = gen;
        }
        shift.debt += b.frames * rate;
        const int want = int(std::floor(shift.debt));
        shift.debt -= want;
        for (size_t l = 0; l < lanes.size(); ++l) {
            readLane(l, shift.readAt, want, round, length, shift.in);
            split(shift.in);
            shift.outL.assign(size_t(b.frames), 0.0f);
            shift.outR.assign(size_t(b.frames), 0.0f);
            float* ins[2] = {shift.l.data(), shift.r.data()};
            float* outs[2] = {shift.outL.data(), shift.outR.data()};
            shift.lanes[l]->process(ins, want, outs, b.frames);
            b.lanes[l].resize(size_t(b.frames) * 2);
            for (size_t i = 0; i < size_t(b.frames); ++i) { b.lanes[l][i * 2] = shift.outL[i]; b.lanes[l][i * 2 + 1] = shift.outR[i]; }
        }
        shift.readAt += want;
        if (round) {
            const int64_t start = std::llround(round->first * kRate), end = std::llround(round->second * kRate);
            if (shift.readAt >= end && end > start) shift.readAt = start + (shift.readAt - start) % (end - start);
        }
    }

    void feed() {
        std::unique_lock g(lock);
        while (!stop) {
            if (nextPlan) {
                const AudioPlan plan = std::move(*nextPlan);
                nextPlan.reset();
                g.unlock();
                mixer.setPlan(plan);
                g.lock();
                continue;
            }
            if (!deviceOK && playing) playOut();
            const auto round = span();
            const bool done = !round && feedTime >= duration - 1e-9;
            // Everything's been handed over (or an edit left nothing after what's being heard): that's the end.
            if (playing && done && queue.empty() && !endedFlag) {
                std::lock_guard cg(clockLock);
                clock.endedAt = steadyNow();
                endedFlag = true;
            }
            if (!playing || done || queuedSeconds() >= kAhead) {
                wake.wait_for(g, std::chrono::milliseconds(10));
                continue;
            }
            // One block, rendered outside the lock.
            double t = feedTime;
            bool wrap = false;
            if (round && t >= round->second - 1.0 / kRate) {
                // At the loop's end: on round to its start. From further on (a loop set behind what's playing), round
                // by as many whole loops as it takes, at once.
                const double length = round->second - round->first;
                t = std::max(round->first, t - length * std::max(1.0, std::floor((t - round->first) / length + 1e-9)));
                wrap = true;
            }
            const double rate = speed, length = duration, limit = round ? round->second : duration;
            Block b;
            b.time = t;
            b.speed = rate;
            b.frames = std::max(1, int(std::min<double>(kBlock, std::ceil((limit - t) * kRate / rate - 1e-6))));
            b.wrap = wrap;
            const uint64_t gen = generation;
            g.unlock();
            make(b, t, rate, gen, round, length);
            g.lock();
            // Paused, moved or edited meanwhile: this isn't what comes next any more.
            if (gen != generation) continue;
            feedTime = b.until();
            b.end = !round && feedTime >= duration - 1e-9;
            queue.push_back(std::move(b));
        }
    }
};

AudioStream::AudioStream() : d(std::make_unique<Impl>()) {
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = kRate;
    cfg.dataCallback = &Impl::dataCallback;
    cfg.pUserData = d.get();
    cfg.periodSizeInMilliseconds = 10;
    if (qgetenv("EDITROOM_AUDIO") != "none" && ma_device_init(nullptr, &cfg, &d->device) == MA_SUCCESS) {
        d->deviceOK = ma_device_start(&d->device) == MA_SUCCESS;
        d->deviceName = QString::fromUtf8(d->device.playback.name);
    }
    d->feeder = std::thread([this] { d->feed(); });
    // The output's delay: read at the start, when playback starts, and every few seconds while playing (headphones
    // connected or taken off midway). Only through the sound server, which is where miniaudio plays.
    const bool server = d->deviceOK && d->device.pContext && d->device.pContext->backend == ma_backend_pulseaudio;
    if (server || qEnvironmentVariableIsSet("EDITROOM_SINK_LATENCY")) {
        d->prober = std::thread([this] {
            std::unique_lock g(d->probeLock);
            while (!d->stop) {
                d->probeWake.wait_for(g, std::chrono::seconds(4), [this] { return d->stop || d->probeNow || d->playing; });
                if (d->stop) break;
                const bool asked = d->probeNow;
                d->probeNow = false;
                if (!asked && !d->playing) continue;
                g.unlock();
                d->sinkLatency = measureSinkLatency();
                g.lock();
                if (!asked) d->probeWake.wait_for(g, std::chrono::seconds(4), [this] { return d->stop || d->probeNow; });
            }
        });
    }
}

AudioStream::~AudioStream() {
    {
        std::lock_guard g(d->lock);
        d->stop = true;
    }
    d->wake.notify_all();
    {
        std::lock_guard p(d->probeLock);
        d->probeWake.notify_all();
    }
    d->feeder.join();
    if (d->prober.joinable()) d->prober.join();
    if (d->deviceOK) ma_device_uninit(&d->device);
}

bool AudioStream::hasDevice() const { return d->deviceOK; }
QString AudioStream::deviceName() const { return d->deviceName; }

void AudioStream::setPlan(const AudioPlan& plan) {
    {
        std::lock_guard g(d->lock);
        d->nextPlan = plan;
        d->duration = plan.duration;
        // What's queued was made from the old plan: the next moment of it plays while the new one is taken up, so an
        // edit is heard as soon as it's made, with no pause.
        d->revise(kSplice);
    }
    d->wake.notify_all();
}

void AudioStream::setTrackLevels(const std::map<Uuid, double>& levels) {
    std::lock_guard g(d->lock);
    for (const auto& [id, v] : levels) d->laneVolume[id] = float(v);
}

void AudioStream::setLoop(std::optional<std::pair<double, double>> span) {
    {
        std::lock_guard g(d->lock);
        if (d->loop == span) return;
        d->loop = span;
        d->revise(kAhead * 2);
    }
    d->wake.notify_all();
}

void AudioStream::setRate(double rate) {
    std::lock_guard g(d->lock);
    d->speed = std::clamp(rate, 0.1, 8.0);
}

double AudioStream::rate() const {
    std::lock_guard g(d->lock);
    return d->speed;
}

void AudioStream::play(double from) {
    {
        std::lock_guard g(d->lock);
        ++d->generation;
        d->queue.clear();
        d->readPos = 0;
        d->feedTime = from;
        d->endedFlag = false;
        d->wrapped = false;
        d->started = std::chrono::steady_clock::now();
        d->consumedFrames = 0;
        {
            std::lock_guard cg(d->clockLock);
            d->clock = {};
            d->clock.until = d->clock.resting = from;
        }
        d->playing = true;
    }
    d->wake.notify_all();
    {
        // The output may have changed since (headphones on): read its delay again.
        std::lock_guard p(d->probeLock);
        d->probeNow = true;
    }
    d->probeWake.notify_all();
}

void AudioStream::pause() {
    const double t = d->now();
    std::lock_guard g(d->lock);
    ++d->generation;
    d->playing = false;
    d->queue.clear();
    d->readPos = 0;
    std::lock_guard cg(d->clockLock);
    d->clock.resting = t;
}

void AudioStream::seek(double t) {
    if (d->playing) return play(t);
    std::lock_guard cg(d->clockLock);
    d->clock.resting = t;
}

bool AudioStream::isPlaying() const { return d->playing; }
double AudioStream::currentTime() const { return d->now(); }
bool AudioStream::ended() const { return d->endedFlag; }
bool AudioStream::takeWrap() { return d->wrapped.exchange(false); }
double AudioStream::outputLatency() const { return d->latency(); }
double AudioStream::sinkLatency() const { return d->sinkLatency; }
void AudioStream::setTap(std::function<void(const float*, int)> tap) {
    std::lock_guard g(d->lock);
    d->tap = std::move(tap);
}
double AudioStream::queuedAhead() const {
    std::lock_guard g(d->lock);
    return d->queuedSeconds();
}

} // namespace er
