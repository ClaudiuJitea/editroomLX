#include "ExportFrames.h"
#include <QFileInfo>
#include <QLoggingCategory>
#include <chrono>
#include <thread>

Q_LOGGING_CATEGORY(lcFrames, "editroom.export.frames")

namespace er {

std::map<long long, ExportFrames::Trouble> ExportFrames::simulated;
std::atomic<bool> ExportFrames::released{false};

ExportFrames::ExportFrames(const RenderPlan& plan, MediaStore& media, int limit, std::pair<int, int> frameDuration, long long count,
                           const std::atomic<bool>& cancel, std::function<void()> restarted)
    : plan_(plan), limit_(limit), frameDuration_(frameDuration), count_(count), cancel_(cancel), restarted_(std::move(restarted)) {
    // Kept from the start: a file taken out of the project while it's exported is still in the export.
    for (const auto& l : plan.layers)
        if (l.kind == PlanLayer::Kind::video && !files_.count(l.asset)) files_[l.asset] = media.frames(l.asset);
}

ExportFrames::~ExportFrames() {
    if (ahead_.valid()) ahead_.wait();
}

ExportFrames::Described ExportFrames::describe(long long k, double patience) const {
    Described d;
    const auto cancelled = [this] { return cancel_.load(); };
    d.job = describeFrame(plan_, double(k) * frameDuration_.first / frameDuration_.second,
                          [&](int, const PlanLayer& layer, double t) -> std::optional<VideoFrame> {
        auto f = files_.find(layer.asset);
        if (f == files_.end() || !f->second || d.trouble != ChunkCache::Trouble::none) return std::nullopt;
        auto frame = f->second->exportFrame(t, limit_, layer.reversed, patience, cancelled, d.trouble);
        if (d.trouble != ChunkCache::Trouble::none) d.asset = layer.asset;
        return frame;
    });
    return d;
}

std::optional<FrameJob> ExportFrames::next() {
    while (given_ < count_ && !cancel_) {
        const double patience = patience_[std::min(fruitless_, 2)];
        Described d = ahead_.valid() ? ahead_.get() : describe(given_, patience);
        if (cancel_) return std::nullopt;
        if (auto t = trouble_.find(given_); t != trouble_.end()) {
            if (t->second == Trouble::hung) while (!released) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            d.trouble = t->second == Trouble::failed ? ChunkCache::Trouble::failed : ChunkCache::Trouble::stuck;
            if (t->second != Trouble::dead) trouble_.erase(t);
        }
        if (d.trouble == ChunkCache::Trouble::none) {
            ++given_;
            fruitless_ = 0;
            // The next frame is described (its pictures decoded) while this one is drawn and encoded.
            if (given_ < count_) ahead_ = std::async(std::launch::async, [this, k = given_] { return describe(k, patience_[0]); });
            return std::move(d.job);
        }
        const auto file = files_.find(d.asset);
        const QString name = file != files_.end() && file->second ? QFileInfo(file->second->path()).fileName() : QString();
        const QString why = d.trouble == ChunkCache::Trouble::stuck
            ? QStringLiteral("Export stalled — Linux stopped reading the video. Try exporting again, at a lower resolution or in a shorter segment.")
            : name.isEmpty() ? QStringLiteral("Export failed unexpectedly.") : QStringLiteral("Export failed: “%1” can't be read.").arg(name);
        ++fruitless_;
        ++restarts_;
        if (fruitless_ >= 3 || restarts_ > mostRestarts_) {
            error_ = why;
            return std::nullopt;
        }
        qCInfo(lcFrames) << "Frames stopped at" << given_ << why << "carrying on with a new reader";
        for (auto& [id, f] : files_) if (f && (d.asset == id || d.asset == Uuid())) f->restart();
        if (restarted_) restarted_();
    }
    return std::nullopt;
}

} // namespace er
