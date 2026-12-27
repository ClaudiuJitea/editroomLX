// ChunkCache: ReverseFrames.swift, ported, and used for every video clip (forwards, backwards, HDR), since
// LX has no AVComposition. Frames are decoded in short stretches ("chunks": 0.5 s, fewer frames when big),
// the three used last are kept, the next one in the playing direction is read ahead, and an idle cache
// lets its frames go after ~2 s when another starts decoding.
//
// Unlike the Mac (a fresh AVAssetReader per chunk), one decoder per file carries on from where it
// stopped when the next chunk follows the last, so playing forwards never seeks.
#pragma once
#include "Decoder.h"
#include <QString>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

namespace er {

class ChunkCache : public std::enable_shared_from_this<ChunkCache> {
public:
    static std::shared_ptr<ChunkCache> create(const QString& path);
    ~ChunkCache();

    /// Asked now and then while waiting for a frame: true when it isn't wanted any more (something else is to be shown).
    using Cancelled = std::function<bool()>;
    /// The frame showing at file time `t`, for playing forwards: the last one starting at or before it. `ahead`: the
    /// stretch after it is decoded too (playing).
    std::optional<VideoFrame> frameAt(double t, int limit, bool ahead = true, const Cancelled& cancelled = {});
    /// The frame showing just before file time `t`, for playing backwards.
    std::optional<VideoFrame> frameBefore(double t, int limit, bool ahead = true, const Cancelled& cancelled = {});
    /// A frame for an export, which has to be the right one: why there's none, if the file couldn't be read (`failed`)
    /// or nothing came of it for `patience` seconds (`stuck`). None and `none` when it isn't wanted any more, or the
    /// file has no picture there.
    enum class Trouble { none, stuck, failed };
    std::optional<VideoFrame> exportFrame(double t, int limit, bool before, double patience, const Cancelled& cancelled, Trouble& trouble);
    /// Leaves the file's reader behind, perhaps stuck in a read that never comes back, and starts again with a new one.
    void restart();
    /// Has the stretch a frame is in decoded, for when it's needed soon (a cut or a loop's start coming up).
    void prepare(double t, int limit, bool before);
    void releaseAll();
    QString decodePath() const;
    const QString& path() const { return path_; }
    double fps() const { return fps_; }

private:
    explicit ChunkCache(const QString& path);
    struct Chunk {
        std::vector<VideoFrame> frames;
        bool done = false;
        /// The file couldn't be read, at `doneAt`.
        bool failed = false;
        qint64 doneAt = 0;
        /// Goes up with every frame decoded towards it.
        int steps = 0;
        int lastUsed = 0;
    };
    /// One reader of the file, and where it is.
    struct Reader {
        std::mutex lock;
        std::unique_ptr<VideoDecoder> decoder;
        double decodedTo = -1;
        std::optional<VideoFrame> lookahead;
    };
    /// How a frame is waited for: for playing, 3 s at most and whatever there is by then.
    struct Ask {
        const Cancelled& cancelled;
        double patience = 0;
        Trouble* trouble = nullptr;
    };
    std::optional<VideoFrame> find(double t, int limit, bool ahead, bool before, const Ask& ask);
    struct Key {
        int index, limit;
        bool operator<(const Key& o) const { return std::tie(index, limit) < std::tie(o.index, o.limit); }
    };
    double chunkLength(int limit) const;
    std::shared_ptr<Chunk> chunk(int k, int limit, double length);
    /// Waits for a stretch, as far as a frame after `until` (or all of it). False when cancelled, or in trouble.
    bool wait(const std::shared_ptr<Chunk>& c, double until, const Ask& ask);
    void decode(const std::shared_ptr<Chunk>& c, double start, double end);
    void releaseIfIdle(qint64 now);

    QString path_;
    double fps_ = 30;
    double slack_ = 1.1e-3;
    mutable std::mutex lock_;
    std::condition_variable ready_;
    std::map<Key, std::shared_ptr<Chunk>> chunks_;
    int clock_ = 0;
    /// How many stretches are kept: one more once a cut within the file has been got ready for.
    size_t keep_ = 3;
    qint64 lastTouched_ = 0;
    std::shared_ptr<Reader> reader_ = std::make_shared<Reader>();
    QString decodePath_;
};

} // namespace er
