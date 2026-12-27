// ExportFrames.swift, ported: an export's frames, in order, each described with its pictures while the one before it is
// drawn and encoded. A file sometimes stops being read partway through a long export: a drive that went to sleep or came
// unplugged, a network folder that never answers. So reading is done on threads of its own, and when no picture comes
// the reader is left behind and a new one carries on from the same frame. A reader that fails is replaced the same way.
// (On the Mac one AVAssetReader reads the whole timeline; here each file has its own reader, in its ChunkCache.)
#pragma once
#include "media/MediaStore.h"
#include "rendering/RenderPlan.h"
#include <atomic>
#include <functional>
#include <future>
#include <map>

namespace er {

class ExportFrames {
public:
    /// For the tests: the reader gets stuck, or fails, once the export has this many frames (`dead`: and so does every
    /// one after it; `hung`: a call that doesn't return, whatever it's told, until `released`).
    enum class Trouble { stuck, failed, dead, hung };
    static std::map<long long, Trouble> simulated;
    static std::atomic<bool> released;

    /// `restarted` is called each time a new reader takes over.
    ExportFrames(const RenderPlan& plan, MediaStore& media, int limit, std::pair<int, int> frameDuration, long long count,
                 const std::atomic<bool>& cancel, std::function<void()> restarted = {});
    ~ExportFrames();

    /// The next frame, or none at the end (or if `error` is set, or it was cancelled).
    std::optional<FrameJob> next();
    /// Why the frames ended early, if they did.
    const QString& error() const { return error_; }
    int restarts() const { return restarts_; }

private:
    struct Described {
        FrameJob job;
        ChunkCache::Trouble trouble = ChunkCache::Trouble::none;
        /// The file it was with.
        Uuid asset;
    };
    Described describe(long long k, double patience) const;

    /// How long to wait for a picture, in seconds, from each reader in a row that gives none. The last is as long as an
    /// export ever waited, so a slow disk that would have got there still does.
    static constexpr double patience_[3] = {10, 20, 90};
    /// Restarts in one export before giving up, however many frames came between them.
    static constexpr int mostRestarts_ = 30;

    const RenderPlan& plan_;
    int limit_;
    std::pair<int, int> frameDuration_;
    long long count_;
    const std::atomic<bool>& cancel_;
    std::function<void()> restarted_;
    std::map<Uuid, std::shared_ptr<ChunkCache>> files_;
    std::future<Described> ahead_;
    long long given_ = 0;
    int fruitless_ = 0, restarts_ = 0;
    std::map<long long, Trouble> trouble_ = simulated;
    QString error_;
};

} // namespace er
