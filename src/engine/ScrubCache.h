// ScrubCache.swift: a seekable preview of each standard (Rec.709) video, so dragging the playhead, skimming, trimming
// and hovering in Media show a picture at once (exact seeks into long-GOP footage take tens of milliseconds each, so
// the viewer fell behind a quick drag). One entry per decoded picture, indexed by its presentation time: a screen
// recording can hold a single frame for seconds, and a constant frame rate made up here would show the next picture
// before it actually starts. As sharp as the viewer's own picture (up to 1920 pixels). The file's own pixels, not
// turned upright: the compositor turns them as it does the player's.
//
// Made a page (four seconds of source time) at a time, around where the edit is being worked on: a trim at minute 40 is
// ready without decoding the first 39 minutes. Each page is a file on disk (laid out as the Mac's: the frames, then
// each one's time and where it ends, then the count), mapped and read only as frames are needed. JPEG, or PNG for
// footage with transparency, as on the Mac.
#pragma once
#include "rendering/RenderPlan.h"
#include "rendering/VideoFrame.h"
#include "model/Types.h"
#include <QImage>
#include <QObject>
#include <QThreadPool>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>

class QFile;

namespace er {

class VideoDecoder;

class ScrubCache : public QObject {
    Q_OBJECT
public:
    /// The longest side: the preview's own size, so a scrub frame is as sharp as the exact one.
    static constexpr int maxSide = 1920;
    /// A page's length, in the source's time.
    static constexpr double span = 4.0;
    /// A decoded frame as RGB, no bigger than `side` on its long side (scene tags look at these too).
    static QImage image(const VideoFrame& frame, int side = maxSide);

    /// A page: the file, mapped (not read in), and where each frame starts, ends and is in time.
    struct Store {
        std::shared_ptr<QFile> file;
        const uchar* data = nullptr;
        std::vector<std::pair<qint64, qint64>> ranges;
        std::vector<double> times;
        /// Playing forwards includes a frame at its start. Backwards needs the one ending there, just like
        /// ChunkCache::frameBefore.
        int index(double time, bool backwards = false, double slack = 1e-6) const;
    };

    explicit ScrubCache(QObject* parent = nullptr);
    ~ScrubCache() override;

    /// A video its frames can be made for, as its file is now.
    void add(const Uuid& id, const QString& path, double duration);
    bool has(const Uuid& id) const;
    void forget(const Uuid& id);

    /// Warms the actual edit first, including source offsets, playback direction and speed: the half minute from `time`.
    void prepare(const RenderPlan& plan, double time);
    /// A jump outside the first stretch should prepare both directions even if no drag has started yet.
    void prioritize(const RenderPlan& plan, double time);
    bool isPreparing() const;

    /// The frame showing at a time in the file, if it's made (decoded here, any thread). When it isn't, and `prefetch`,
    /// what's around it is made next.
    std::optional<VideoFrame> frame(const Uuid& id, double time, bool backwards = false, bool prefetch = true);
    /// When the frame showing at a time starts, if it's made: unique across pages, for passing over a drag's repeats.
    std::optional<double> frameTime(const Uuid& id, double time, bool backwards = false);

    /// The folder the frames are kept in (XDG cache).
    static QString folder();
    /// Waits for the frames being made (tests).
    void waitForDone();
signals:
    /// A page is ready.
    void made(const QUuid& id);

private:
    struct Page {
        Uuid asset;
        int number = 0;
        bool operator<(const Page& o) const { return std::tie(asset, number) < std::tie(o.asset, o.number); }
        bool operator==(const Page& o) const { return asset == o.asset && number == o.number; }
    };
    struct Source { QString path; double duration = 0, slack = 1e-6; uint64_t generation = 0; };
    struct Found { Page page; std::shared_ptr<Store> store; int index = 0; };
    static std::shared_ptr<Store> load(const QString& path);
    static void trim();
    std::shared_ptr<Store> build(const Source& source, int page);
    // (All with `lock_` held.)
    void request(const Page& page, bool urgent = false);
    std::optional<std::pair<Page, double>> locate(const Uuid& id, double time, bool backwards, bool prefetch);
    std::optional<Found> lookup(const Uuid& id, double time, bool backwards, bool prefetch);
    void touch(const Page& page);
    void next();
    void finished(const Page& page, uint64_t generation, const std::shared_ptr<Store>& store);

    mutable std::mutex lock_;
    std::map<Uuid, Source> sources_;
    std::map<Page, std::shared_ptr<Store>> pages_;
    std::deque<Page> recent_, queue_;
    std::optional<Page> working_;
    std::set<Page> failed_;
    uint64_t generations_ = 0;
    /// The frame decoded last for each video, so a scrub resting on one place doesn't decode it again.
    std::map<Uuid, std::tuple<int, int, VideoFrame>> last_;
    std::atomic<bool> stop_{false};
    /// The page maker's decoder, kept open for the next page of the same file (its thread only).
    std::unique_ptr<VideoDecoder> decoder_;
    uint64_t decoding_ = 0;
    QThreadPool pool_;
};

} // namespace er
