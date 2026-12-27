// PlaybackEngine (PlaybackEngine.swift): the player. The sound leads: the audio stream's clock says what
// time is being heard, and the render thread composes that frame (GPU, or CPU) for the viewer. A rebuild
// while playing swaps the plans at the playhead with no pause; seeks are exact and coalesce (only the newest is
// shown): never a nearby frame, which on a screen recording can put a different action under the playhead.
//
// With a window surface (the viewer's, given by setPresentSurface) and presenting on, frames go straight into
// its Vulkan swapchain, nothing read back (the Mac's Metal layer); otherwise they're read back as a QImage.
#pragma once
#include "Sound.h"
#include "VideoScopes.h"
#include "audio/AudioStream.h"
#include "rendering/GpuRenderer.h"
#include <QImage>
#include <QObject>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <condition_variable>
#include <thread>

namespace er {

class PlaybackEngine : public QObject {
    Q_OBJECT
public:
    PlaybackEngine(MediaStore& media, SoundStore& sound, QObject* parent = nullptr);
    ~PlaybackEngine() override;

    void rebuild(const Project& project, double playhead);
    void seek(double t);
    /// Where made-ahead scrub frames come from (ScrubCache): a video's frame at a time in its file.
    using ScrubFrames = std::function<std::optional<VideoFrame>(const Uuid& asset, double fileTime, bool backwards)>;
    using ScrubReady = std::function<bool(const Uuid& asset, double fileTime, bool backwards)>;
    void setScrubFrames(ScrubFrames frames, ScrubReady ready);
    /// The edit as it's drawn now (none when it's empty).
    std::shared_ptr<const RenderPlan> plan() const { std::lock_guard g(lock_); return plan_; }
    /// Shows the frame at `t` composed from made-ahead scrub frames, at once. False when not every video showing then
    /// has its frame yet (the caller seeks instead).
    bool showScrubFrame(double t);
    /// Plays from `from` (none: from where it is). The sound starts once the picture there is ready.
    void play(std::optional<double> from = std::nullopt);
    void pause();
    bool isPlaying() const { return playing_; }
    double currentTime() const;
    double duration() const { return duration_; }
    bool isEmpty() const { return duration_ <= 0; }
    void setLoopSpan(std::optional<Range> span);
    /// How fast the edit plays, for watching only. Set while paused; playing uses it from the next start.
    void setPlaybackRate(double rate) { audio_.setRate(rate); }
    double playbackRate() const { return audio_.rate(); }
    /// Allows for rounding and the half-frame clamp at the end of the edit.
    double frameTolerance() const;
    void setTrackLevels(const std::map<Uuid, double>& levels);
    /// The time of the frame showing now.
    double shownTime() const { return shownTime_; }
    QString rendererName() const;
    /// The preview's size (CompositionBuilder.previewSize), or another (full screen).
    void setPreviewSize(int w, int h);
    AudioStream& audio() { return audio_; }
    /// The VkInstance a window's surface is made on; none when frames can't be presented.
    void* presentInstance() const { return gpu_ ? gpu_->vkInstance() : nullptr; }
    /// The window surface (VkSurfaceKHR) and its size in device pixels; none to let it go (before it's destroyed).
    bool setPresentSurface(void* surface, int w, int h);
    /// The part of the frame the window shows (0…1): all of it, or what a zoomed viewer has in view.
    void setPresentRegion(double x0, double y0, double x1, double y1);
    /// Frames go to the surface (true) or come back as images (false).
    void setPresenting(bool on);
    bool presenting() const { return presenting_; }
    /// Whether the viewer's screen is in HDR mode (HdrScreens): an HDR project is then shown with the screen's
    /// headroom, as the Mac's EDR viewer.
    void setHdrScreen(bool on);
    /// The frame showing now, composed again (after the viewer switched between presenting and painting).
    void redraw();
    GpuRenderer* gpu() { return gpu_.get(); }
    /// Whether the frames shown are read for the video scopes too, at most 15 a second and always the last one.
    void setScopes(bool on);
    /// Its tab went behind another: playback stops, and the plan, its frames and the sound are let go. The next
    /// rebuild makes them again.
    void unload();
    /// Frames composed and frames the clock had already passed (dropped), since play().
    long long framesShown() const { return framesShown_; }
    long long framesDropped() const { return framesDropped_; }

signals:
    void frameReady(const QImage& frame, double time);
    /// A frame went straight to the window.
    void framePresented(double time);
    /// The video scopes' traces of the frame showing; none when there's nothing to show.
    void scopesRead(std::shared_ptr<const er::VideoScopes::Traces> traces);
    void ended();

private:
    void renderLoop();
    /// Reads the frame showing for the scopes, when one's waiting and it's time (`g` holds `lock_`). Returns the time to
    /// the next, in ms, or -1 with none waiting.
    int readScopes(std::unique_lock<std::mutex>& g);
    /// The time to show for `t`: never past the last frame (`lock_` held).
    double clamp(double t) const;
    /// The frame `t` is in, on the output's clock, as the export's are.
    double frameTime(double t) const;
    /// What's coming up within half a second: the frames after the next cuts, and the loop's start.
    void prepareAhead(const RenderPlan& plan, double t, const std::optional<Range>& loop, double rate);
    MediaStore& media_;
    SoundStore& sound_;
    AudioStream audio_;
    /// One GPU for every tab's player (only the tab in front renders); its window surface is the viewer in front's.
    std::shared_ptr<GpuRenderer> gpu_;
    mutable std::mutex lock_;
    std::condition_variable wake_;
    std::shared_ptr<const RenderPlan> plan_;
    std::optional<double> wanted_;   // a seek to show
    bool wantedScrub_ = false;
    /// Where the player is or is going (paused), or starts from (`starting_`).
    std::atomic<double> target_{0};
    /// Told to play, the picture at the start not ready yet: the sound waits for it.
    bool starting_ = false;
    /// Counts what can't wait for an exact frame being decoded: playing, pausing, a made-ahead frame to show.
    std::atomic<uint64_t> urgent_{0};
    /// The last frame shown was the exact one for `shownTime_`.
    bool shownExact_ = false;
    ScrubFrames scrubFrames_;
    ScrubReady scrubReady_;
    std::atomic<bool> playing_{false};
    /// Playing or not, said to the work going on in the background too (PlaybackGate).
    void setPlaying(bool on);
    std::atomic<bool> presenting_{false};
    bool hasSurface_ = false;
    std::atomic<double> shownTime_{-1};
    double duration_ = 0;
    double fps_ = 30;
    int previewW_ = 0, previewH_ = 0;
    std::optional<Range> loop_;
    std::array<double, 4> region_{0, 0, 1, 1};
    bool scopes_ = false;
    /// The frame showing, kept while the scopes want it, and whether they've read it yet.
    std::shared_ptr<const FrameJob> scopeJob_;
    bool scopeWaiting_ = false;
    std::chrono::steady_clock::time_point scopeRead_{};
    bool stop_ = false;
    std::atomic<long long> framesShown_{0}, framesDropped_{0};
    std::thread thread_;
    Project project_;
};

} // namespace er
