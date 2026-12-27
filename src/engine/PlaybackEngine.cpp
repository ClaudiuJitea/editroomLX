#include "PlaybackEngine.h"
#include "media/PlaybackGate.h"
#include "rendering/CpuRenderer.h"
#include <chrono>
#include <cmath>
#include <cstring>

namespace er {

namespace {
/// The GPU every player shares (tabs), made once; and who uses it and its window surface.
std::mutex& gpuLock() { static std::mutex m; return m; }
std::shared_ptr<GpuRenderer> sharedGpu() {
    static std::mutex m;
    static std::weak_ptr<GpuRenderer> kept;
    std::lock_guard g(m);
    if (auto gpu = kept.lock()) return gpu;
    std::shared_ptr<GpuRenderer> gpu(GpuRenderer::create().release());
    kept = gpu;
    return gpu;
}
const PlaybackEngine*& surfaceOwner() { static const PlaybackEngine* owner = nullptr; return owner; }
} // namespace

PlaybackEngine::PlaybackEngine(MediaStore& media, SoundStore& sound, QObject* parent)
    : QObject(parent), media_(media), sound_(sound) {
    gpu_ = sharedGpu();
    thread_ = std::thread([this] { renderLoop(); });
}

void PlaybackEngine::unload() {
    pause();
    audio_.setPlan(AudioPlan{});
    {
        std::lock_guard g(lock_);
        plan_.reset();
        wanted_.reset();
        wantedScrub_ = false;
        duration_ = 0;
        project_ = Project();
        shownTime_ = -1;
        shownExact_ = false;
        target_ = 0;
    }
    presenting_ = false;
    wake_.notify_all();
}

PlaybackEngine::~PlaybackEngine() {
    {
        std::lock_guard g(lock_);
        stop_ = true;
        ++urgent_;
    }
    wake_.notify_all();
    thread_.join();
    setPlaying(false);
    std::lock_guard gl(gpuLock());
    if (surfaceOwner() == this) { if (gpu_) gpu_->setSurface(nullptr, 0, 0); surfaceOwner() = nullptr; }
}

bool PlaybackEngine::setPresentSurface(void* surface, int w, int h) {
    if (!gpu_) return false;
    std::lock_guard gl(gpuLock());
    // Letting go of a surface another tab's viewer has since taken leaves that one alone.
    if (!surface && surfaceOwner() != this) {
        hasSurface_ = false;
        presenting_ = false;
        return true;
    }
    const bool ok = gpu_->setSurface(surface, w, h);
    surfaceOwner() = surface && ok ? this : nullptr;
    // The part in view is this viewer's, not the last one's.
    if (surface && ok) gpu_->setPresentRegion(region_[0], region_[1], region_[2], region_[3]);
    hasSurface_ = surface && ok;
    if (!hasSurface_) presenting_ = false;
    return ok;
}

void PlaybackEngine::setHdrScreen(bool on) {
    if (!gpu_) return;
    {
        std::lock_guard gl(gpuLock());
        gpu_->setHdrScreen(on);
    }
    redraw();
}

void PlaybackEngine::setPresentRegion(double x0, double y0, double x1, double y1) {
    if (!gpu_) return;
    const std::array<double, 4> r{x0, y0, x1, y1};
    {
        std::lock_guard gl(gpuLock());
        if (surfaceOwner() != this) return;
        gpu_->setPresentRegion(x0, y0, x1, y1);
        if (r == region_) return;
        region_ = r;
    }
    // Paused, the frame showing is presented again with the new part in view (scrolled).
    if (presenting_) redraw();
}

void PlaybackEngine::setPresenting(bool on) {
    const bool want = on && hasSurface_;
    if (want == presenting_) return;
    presenting_ = want;
    redraw();
}

void PlaybackEngine::redraw() {
    if (playing_) return;   // the next frame comes anyway
    if (shownTime_ >= 0) seek(target_);
}

QString PlaybackEngine::rendererName() const { return gpu_ ? gpu_->info().device : QStringLiteral("CPU"); }

void PlaybackEngine::setPreviewSize(int w, int h) {
    std::lock_guard g(lock_);
    previewW_ = w;
    previewH_ = h;
}

void PlaybackEngine::rebuild(const Project& project, double playhead) {
    auto [w, h] = CompositionBuilder::previewSize(project);
    {
        std::lock_guard g(lock_);
        if (previewW_ > 0 && previewH_ > 0) { w = previewW_; h = previewH_; }
    }
    BuildOptions o;
    o.renderW = w;
    o.renderH = h;
    o.keepAllTracks = true;
    auto plan = CompositionBuilder::build(project, media_, o);
    const AudioPlan audio = AudioPlanBuilder::build(project, sound_.sources(false), true);
    audio_.setPlan(audio);
    audio_.setTrackLevels(project.trackLevels());
    {
        std::lock_guard g(lock_);
        plan_ = plan ? std::make_shared<const RenderPlan>(std::move(*plan)) : nullptr;
        duration_ = project.duration();
        fps_ = project.fps;
        project_ = project;
        if (!playing_) { target_ = playhead; wanted_ = clamp(playhead); wantedScrub_ = false; }
    }
    wake_.notify_all();
}

double PlaybackEngine::clamp(double t) const { return std::max(0.0, std::min(t, duration_ - 0.5 / fps_)); }

double PlaybackEngine::frameTolerance() const { return 0.5 / std::max(fps_, 1.0) + 1e-5; }

double PlaybackEngine::frameTime(double t) const {
    const auto fd = CompositionBuilder::frameDuration(fps_);
    return std::floor(t * fd.second / fd.first + 1e-6) * fd.first / fd.second;
}

void PlaybackEngine::seek(double t) {
    {
        std::lock_guard g(lock_);
        target_ = t;
        if (!playing_) {
            wanted_ = clamp(t);
            wantedScrub_ = false;
        } else if (!starting_) {
            audio_.seek(t);
        }
    }
    wake_.notify_all();
}

void PlaybackEngine::setScrubFrames(ScrubFrames frames, ScrubReady ready) {
    std::lock_guard g(lock_);
    scrubFrames_ = std::move(frames);
    scrubReady_ = std::move(ready);
}

void PlaybackEngine::setPlaying(bool on) {
    if (playing_.exchange(on) == on) return;
    if (on) PlaybackGate::beginPlayback(); else PlaybackGate::endPlayback();
}

bool PlaybackEngine::showScrubFrame(double t) {
    if (playing_) return false;
    {
        std::lock_guard g(lock_);
        if (!plan_ || !scrubFrames_ || !scrubReady_) return false;
        const double at = frameTime(clamp(t)) + PlanLayer::cutTolerance;
        for (const auto& L : plan_->layers)
            if (L.kind == PlanLayer::Kind::video && at >= L.start && at < L.end && !scrubReady_(L.asset, L.sourceTime(at), L.reversed)) return false;
        target_ = t;
        wanted_ = clamp(t);
        wantedScrub_ = true;
        // It's ready now: an exact frame still being decoded gives way.
        ++urgent_;
    }
    wake_.notify_all();
    return true;
}

void PlaybackEngine::play(std::optional<double> from) {
    {
        std::lock_guard g(lock_);
        const double start = std::clamp(from.value_or(target_), 0.0, std::max(0.0, duration_));
        // Starting the sound before the first frame is there would skip it.
        starting_ = plan_ && (wanted_ || !shownExact_ || std::abs(shownTime_ - clamp(start)) > frameTolerance());
        wanted_.reset();
        target_ = start;
        framesShown_ = 0;
        framesDropped_ = 0;
        ++urgent_;
        if (!starting_) audio_.play(start);
        setPlaying(true);
    }
    wake_.notify_all();
}

void PlaybackEngine::pause() {
    {
        std::lock_guard g(lock_);
        target_ = currentTime();
        setPlaying(false);
        starting_ = false;
        ++urgent_;
        audio_.pause();
    }
    wake_.notify_all();
}

double PlaybackEngine::currentTime() const { return playing_ && !starting_ ? audio_.currentTime() : double(target_); }

void PlaybackEngine::setLoopSpan(std::optional<Range> span) {
    audio_.setLoop(span ? std::optional<std::pair<double, double>>(std::make_pair(span->start, span->end)) : std::nullopt);
    std::lock_guard g(lock_);
    loop_ = span;
}

void PlaybackEngine::setTrackLevels(const std::map<Uuid, double>& levels) { audio_.setTrackLevels(levels); }

void PlaybackEngine::prepareAhead(const RenderPlan& plan, double t, const std::optional<Range>& loop, double rate) {
    const int limit = std::max(plan.canvasW, plan.canvasH);
    // Only the next one: several cuts within the same file would push each other's frames out.
    double next = t + 0.5 * rate;
    if (loop && loop->end > t) next = std::min(next, loop->end);
    bool cut = false;
    for (const auto& L : plan.layers)
        if (L.kind == PlanLayer::Kind::video && L.start > t && L.start < next) { next = L.start; cut = true; }
    // Going round comes before any other cut.
    const bool round = !cut && loop && loop->end > t && loop->end <= t + 0.5 * rate;
    if (!cut && !round) return;
    const double at = (cut ? next : loop->start) + PlanLayer::cutTolerance;
    for (const auto& L : plan.layers) {
        if (L.kind != PlanLayer::Kind::video || at < L.start || at >= L.end) continue;
        // One carrying on over the cut is being read already.
        if (cut && L.start <= t) continue;
        media_.prepare(L, L.sourceTime(at), limit);
    }
}

void PlaybackEngine::setScopes(bool on) {
    {
        std::lock_guard g(lock_);
        if (on == scopes_) return;
        scopes_ = on;
        scopeJob_.reset();
        scopeWaiting_ = false;
    }
    // Paused, the frame showing is composed again to be read.
    if (on) redraw();
}

int PlaybackEngine::readScopes(std::unique_lock<std::mutex>& g) {
    if (!scopes_ || !scopeWaiting_) return -1;
    const double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - scopeRead_).count();
    if (since < VideoScopes::interval) return int(std::ceil((VideoScopes::interval - since) * 1000));
    scopeWaiting_ = false;
    scopeRead_ = std::chrono::steady_clock::now();
    const auto job = scopeJob_;
    g.unlock();
    std::shared_ptr<const VideoScopes::Traces> traces;
    if (job) {
        std::vector<uint8_t> points;
        if (gpu_) {
            std::lock_guard gl(gpuLock());
            points = gpu_->scopePoints(*job);
        }
        if (points.empty()) points = CpuRenderer::scopePoints(*job);
        traces = VideoScopes::read(points, job->frame.hdr != ER_HDR_OFF);
    }
    QMetaObject::invokeMethod(this, [this, traces] { emit scopesRead(traces); }, Qt::QueuedConnection);
    g.lock();
    return -1;
}

void PlaybackEngine::renderLoop() {
    std::unique_lock g(lock_);
    double lastFrameTime = -1;
    while (!stop_) {
        if (!playing_ && !wanted_) {
            const int next = readScopes(g);
            if (stop_ || playing_ || wanted_) continue;
            wake_.wait_for(g, std::chrono::milliseconds(next < 0 ? 50 : std::clamp(next, 1, 50)));
            continue;
        }
        auto plan = plan_;
        double t, show;
        bool scrub = false;
        const bool running = playing_ && !starting_, starting = playing_ && starting_;
        const ScrubFrames scrubFrames = scrubFrames_;
        if (running) {
            // The frame for what's being heard.
            // (currentTime already allows for the output's delay, Bluetooth headphones included.)
            const double heard = audio_.currentTime();
            if (!loop_ && audio_.ended() && heard >= duration_ - 1e-6) {
                setPlaying(false);
                target_ = duration_;
                QMetaObject::invokeMethod(this, [this] { emit ended(); }, Qt::QueuedConnection);
                continue;
            }
            t = show = frameTime(clamp(heard));
            if (t == lastFrameTime) {
                readScopes(g);
                g.unlock();
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                g.lock();
                continue;
            }
        } else {
            t = starting ? clamp(target_) : *wanted_;
            show = frameTime(t);
            scrub = !starting && wantedScrub_;
            wanted_.reset();
        }
        const uint64_t asked = urgent_;
        g.unlock();
        QImage image;
        bool presented = false, dropped = false;
        std::shared_ptr<const FrameJob> composed;
        if (plan) {
            const int limit = std::max(plan->canvasW, plan->canvasH);
            // Every frame is the right one, waited for; but one nobody's waiting for any more gives way.
            FrameProvider provider = media_.provider(limit, playing_, [this, asked] { return urgent_ != asked; });
            // Scrubbing: videos from their made-ahead frames, so the picture keeps up with the mouse.
            if (scrub && scrubFrames) {
                provider = [scrubFrames, fallback = provider](int i, const PlanLayer& layer, double sourceTime) -> std::optional<VideoFrame> {
                    if (layer.kind == PlanLayer::Kind::video) if (auto f = scrubFrames(layer.asset, sourceTime, layer.reversed)) return f;
                    return fallback(i, layer, sourceTime);
                };
            }
            composed = std::make_shared<const FrameJob>(describeFrame(*plan, show, provider));
            const FrameJob& job = *composed;
            // Given up partway: some of its pictures are missing, so it isn't shown.
            dropped = !scrub && urgent_ != asked;
            if (!dropped) {
                std::unique_lock gl(gpuLock());
                // Straight into the viewer's window when it's presenting; else read back as an image.
                if (presenting_ && gpu_ && surfaceOwner() == this && gpu_->present(job)) {
                    presented = true;
                } else {
                    std::vector<uint8_t> px = gpu_ ? gpu_->render(job) : std::vector<uint8_t>();
                    gl.unlock();
                    if (px.empty()) px = CpuRenderer::render(job);
                    image = QImage(plan->outW, plan->outH, QImage::Format_RGBX8888);
                    for (int y = 0; y < plan->outH; ++y) std::memcpy(image.scanLine(y), px.data() + size_t(y) * plan->outW * 4, size_t(plan->outW) * 4);
                }
            }
        }
        g.lock();
        if (dropped) {
            // Paused with nothing else asked for: it's still what's to be shown.
            if (!playing_ && !wanted_) { wanted_ = clamp(target_); wantedScrub_ = false; }
            continue;
        }
        if (scopes_) {
            scopeJob_ = composed;
            scopeWaiting_ = true;
        }
        if (running && playing_ && !starting_) {
            const double now = audio_.currentTime(), rate = audio_.rate();
            if (now - t > 1.5 / fps_ * rate) ++framesDropped_;
            ++framesShown_;
            lastFrameTime = t;
            if (plan) {
                const auto loop = loop_;
                g.unlock();
                prepareAhead(*plan, t, loop, rate);
                g.lock();
            }
        } else if (starting && playing_ && starting_ && urgent_ == asked) {
            // The picture's there: the sound starts, and the two go on together.
            starting_ = false;
            ++framesShown_;
            lastFrameTime = show;
            audio_.play(target_);
        } else {
            lastFrameTime = -1;
        }
        shownTime_ = t;
        shownExact_ = !scrub;
        if (!image.isNull()) QMetaObject::invokeMethod(this, [this, image, t] { emit frameReady(image, t); }, Qt::QueuedConnection);
        else if (presented) QMetaObject::invokeMethod(this, [this, t] { emit framePresented(t); }, Qt::QueuedConnection);
    }
}

} // namespace er
