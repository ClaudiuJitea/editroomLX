// SourcePreview.swift (SourcePreviewState): a source picture over the edit in the main viewer: a Media item being
// hovered over, or the frame at a trimmed edge ("In"/"Out"), labelled with its name and time. It never takes the
// player's output away from a playing or skimmed edit. Two readers at most: the latest asked-for time is fetched when
// one of them is done, and a late frame never flashes after the pointer has stopped.
#pragma once
#include "media/MediaStore.h"
#include <QImage>
#include <QObject>
#include <QThreadPool>
#include <array>
#include <atomic>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace er {

class VideoDecoder;

/// Sparse frames from wide sweeps across a Media thumbnail (ScrubStrips.swift). Remembers the exact positions the
/// pointer visited instead of sampling a fixed number of pictures across the file. Any thread.
class ScrubStrips {
public:
    static constexpr qint64 totalCostLimit = 48 * 1024 * 1024;
    static constexpr size_t countLimit = 320;
    QImage image(const QString& source, double time);
    void remember(const QImage& frame, const QString& source, double time);
private:
    std::mutex lock_;
    QString source_;
    struct Kept { qint64 key; QByteArray data; };
    std::list<Kept> frames_;   // the most recently used last
    qint64 cost_ = 0;
};

class SourcePreview : public QObject {
    Q_OBJECT
public:
    struct Current {
        MediaAsset asset;
        double time = 0;
        /// None while the viewer underneath is showing the frame itself.
        QImage image;
        /// "In" or "Out" while a clip's edge is being trimmed.
        QString note;
    };
    using Thumbnail = std::function<void(const QImage&)>;
    using Reply = std::function<void(const QImage&)>;

    explicit SourcePreview(MediaStore& media, QObject* parent = nullptr);
    /// Waits for frames being decoded (their workers use this object's decoders).
    ~SourcePreview() override;
    const std::optional<Current>& current() const { return current_; }
    /// A trim over a playing edit has ended: the picture stays until the player's next frame, then `clear`.
    bool waitingForTimelineFrame() const { return waitingForTimelineFrame_; }

    /// Hover-scrubbing a Media item: the same picture and its own source time go to the tile (`thumbnail`) and the
    /// viewer together.
    void hover(const MediaAsset& asset, double time, const Uuid& owner, Thumbnail thumbnail);
    /// The pointer left a tile (`owner`), or something else is to be shown than what's hovered over (none: whichever).
    void endHover(const std::optional<Uuid>& owner = std::nullopt);
    /// An edge being trimmed (with its note), or a shot flashed up by Magic: the same coalesced file reads.
    void show(const MediaAsset& asset, double time, const QString& note = {}, bool backwards = false);
    /// A trim's picture covers the player's. Pending reads are cancelled at once, but an old picture isn't uncovered
    /// while playback catches up.
    void endTrim(bool playing);
    void clear();

    /// A frame already at hand for a video (its made-ahead scrub frame), as it's shown. On a worker.
    std::function<std::optional<QImage>(const Uuid& asset, double time, bool backwards, bool prefetch)> quick;
    /// Reads a picture and answers on the main thread; replaced by tests to answer out of order.
    std::function<void(const MediaAsset& asset, double time, int reader, Reply reply)> read;
signals:
    void changed();
private:
    struct Request {
        int sequence = 0;
        MediaAsset asset;
        double time = 0;
        QString note;
        Thumbnail thumbnail;
        bool prefetch = false, backwards = false;
    };
    void fetch(const Request& request);
    void complete(const Request& request, int slot, const QImage& image);
    void present(const Request& request, const QImage& image);
    void endFetch();
    void readFile(const Request& request, int slot, Reply reply);

    MediaStore& media_;
    std::optional<Current> current_;
    bool waitingForTimelineFrame_ = false;
    std::optional<Uuid> hoverOwner_;
    std::optional<Request> latest_;
    int sequence_ = 0, completed_ = 0, direction_ = 0;
    /// What each reader is reading (0: nothing).
    std::array<int, 2> readers_{0, 0};
    std::optional<std::pair<Request, QImage>> pending_;
    ScrubStrips strips_;
    /// A reader's own decoder, kept open for the file it read last. Its worker holds the lock.
    struct Reader {
        std::mutex lock;
        std::atomic<int> wanted{0};
        QString path;
        std::shared_ptr<VideoDecoder> decoder;
    };
    std::array<Reader, 2> files_;
    QThreadPool pool_;
};

} // namespace er
