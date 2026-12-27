#include "ChunkCache.h"
#include <QDateTime>
#include <QThreadPool>
#include <cmath>
#include <set>

namespace er {

namespace {
std::mutex registryLock;
std::set<ChunkCache*> registry;
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
} // namespace

std::shared_ptr<ChunkCache> ChunkCache::create(const QString& path) {
    std::shared_ptr<ChunkCache> c(new ChunkCache(path));
    std::lock_guard g(registryLock);
    registry.insert(c.get());
    return c;
}

ChunkCache::ChunkCache(const QString& path) : path_(path) {
    if (auto p = Probe::file(path); p && p->fps > 1) fps_ = p->fps;
    slack_ = VideoDecoder::slack(fps_);
}

ChunkCache::~ChunkCache() {
    {
        std::lock_guard g(registryLock);
        registry.erase(this);
    }
}

double ChunkCache::chunkLength(int limit) const {
    // A stretch is a set number of frames (fewer when they're big), so a 60 or 120 fps file doesn't hold
    // several times the memory of a 24 fps one.
    return limit > 2000 ? std::min(0.25, std::max(0.1, 8 / fps_)) : std::min(0.5, std::max(0.15, 16 / fps_));
}

void ChunkCache::releaseIfIdle(qint64 now) {
    std::lock_guard g(lock_);
    if (now - lastTouched_ > 2000) {
        for (auto it = chunks_.begin(); it != chunks_.end();) it = it->second->done ? chunks_.erase(it) : std::next(it);
    }
}

void ChunkCache::releaseAll() {
    std::lock_guard g(lock_);
    for (auto it = chunks_.begin(); it != chunks_.end();) it = it->second->done ? chunks_.erase(it) : std::next(it);
}

QString ChunkCache::decodePath() const {
    std::lock_guard g(lock_);
    return decodePath_;
}

std::shared_ptr<ChunkCache::Chunk> ChunkCache::chunk(int k, int limit, double length) {
    const Key key{k, limit};
    std::shared_ptr<Chunk> c;
    {
        std::lock_guard g(lock_);
        ++clock_;
        lastTouched_ = nowMs();
        // (One the file couldn't be read for is tried again after a moment, not kept.)
        if (auto it = chunks_.find(key); it != chunks_.end() && !(it->second->failed && it->second->done && lastTouched_ - it->second->doneAt > 500)) {
            it->second->lastUsed = clock_;
            return it->second;
        }
        c = std::make_shared<Chunk>();
        c->lastUsed = clock_;
        chunks_[key] = c;
        // Keep the three most recently used stretches: the one showing and those either side (and the next cut's).
        while (chunks_.size() > keep_) {
            auto oldest = chunks_.end();
            for (auto it = chunks_.begin(); it != chunks_.end(); ++it)
                if (!(it->first.index == k && it->first.limit == limit) && (oldest == chunks_.end() || it->second->lastUsed < oldest->second->lastUsed)) oldest = it;
            if (oldest == chunks_.end()) break;
            chunks_.erase(oldest);
        }
    }
    std::vector<ChunkCache*> others;
    {
        std::lock_guard g(registryLock);
        for (auto* r : registry) if (r != this) others.push_back(r);
    }
    const qint64 now = nowMs();
    for (auto* o : others) o->releaseIfIdle(now);
    auto self = shared_from_this();
    const double start = double(k) * length, end = double(k + 1) * length;
    // (Ahead of the waveforms, thumbnails and the like that share these threads.)
    QThreadPool::globalInstance()->start([self, c, start, end] { self->decode(c, start, end); }, 10);
    return c;
}

void ChunkCache::decode(const std::shared_ptr<Chunk>& c, double start, double end) {
    // Frames are there to be had as they're decoded: one asked for on its own doesn't wait for the rest.
    auto add = [&](const VideoFrame& f) {
        std::lock_guard g(lock_);
        c->frames.push_back(f);
        ready_.notify_all();
    };
    std::shared_ptr<Reader> reader;
    {
        std::lock_guard g(lock_);
        reader = reader_;
    }
    Reader& R = *reader;
    bool failed = false;
    {
        std::lock_guard d(R.lock);
        // Let go of while it waited its turn, and nobody's waiting for it: something else is wanted now.
        if (c.use_count() > 1) {
            if (!R.decoder) {
                R.decoder = VideoDecoder::open(path_);
                R.decodedTo = -1;
            }
            if (R.decoder) {
                // Carry on when this stretch follows what was decoded last; otherwise seek.
                const bool follows = R.decodedTo >= 0 && start >= R.decodedTo - 1e-6 && start - R.decodedTo < 1.0;
                if (!follows) { R.decoder->seek(start); R.lookahead.reset(); }
                std::optional<VideoFrame> before;
                auto nextFrame = [&]() -> std::optional<VideoFrame> {
                    if (R.lookahead) { auto f = R.lookahead; R.lookahead.reset(); return f; }
                    auto f = R.decoder->next();
                    std::lock_guard g(lock_);
                    ++c->steps;
                    return f;
                };
                R.decodedTo = -1;
                bool any = false;
                while (auto f = nextFrame()) {
                    if (f->time >= end - 1e-6) {
                        // The first frame of the next stretch: kept for it.
                        if (!any) add(before ? *before : *f);
                        R.lookahead = f;
                        R.decodedTo = end;
                        any = true;
                        break;
                    }
                    if (f->time < start - 1e-6) { before = f; continue; }
                    if (!any && before && f->time > start + 1e-6) add(*before);
                    add(*f);
                    any = true;
                }
                failed = R.decodedTo < 0 && R.decoder->readError();
                std::lock_guard g(lock_);
                decodePath_ = R.decoder->path();
            } else {
                failed = true;
            }
            // Opened afresh next time.
            if (failed) R.decoder.reset();
        }
    }
    std::lock_guard g(lock_);
    c->done = true;
    c->failed = failed;
    c->doneAt = nowMs();
    ready_.notify_all();
}

bool ChunkCache::wait(const std::shared_ptr<Chunk>& c, double until, const Ask& ask) {
    std::unique_lock g(lock_);
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto limit = now() + std::chrono::seconds(3);
    double waited = 0;
    int steps = c->steps;
    while (!c->done && (c->frames.empty() || c->frames.back().time <= until)) {
        if (ask.cancelled && ask.cancelled()) return false;
        if (!ask.trouble && now() > limit) break;
        const auto t0 = now();
        ready_.wait_for(g, std::chrono::milliseconds(ask.cancelled ? 4 : 100));
        if (!ask.trouble) continue;
        // A frame still on its way is only slow. Counted in small steps, so a computer that slept doesn't look stalled.
        if (c->steps != steps) { steps = c->steps; waited = 0; }
        else waited += std::min(0.5, std::chrono::duration<double>(now() - t0).count());
        if (waited >= ask.patience) { *ask.trouble = Trouble::stuck; return false; }
    }
    if (ask.trouble && c->failed && (c->frames.empty() || c->frames.back().time <= until)) { *ask.trouble = Trouble::failed; return false; }
    return true;
}

std::optional<VideoFrame> ChunkCache::find(double t, int limit, bool ahead, bool before, const Ask& ask) {
    const double len = chunkLength(limit);
    const double by = before ? t - slack_ : t + slack_;
    const int k = std::max(0, int(std::floor(by / len)));
    auto c = chunk(k, limit, len);
    if (!wait(c, by, ask)) return std::nullopt;
    // Playing forwards needs the stretch after this one next; backwards, the one before.
    if (ahead && !before) chunk(k + 1, limit, len);
    if (ahead && before && k > 0) chunk(k - 1, limit, len);
    {
        std::lock_guard g(lock_);
        for (auto it = c->frames.rbegin(); it != c->frames.rend(); ++it) if (before ? it->time < by : it->time <= by) return *it;
        if (k == 0) return c->frames.empty() ? std::nullopt : std::optional<VideoFrame>(c->frames.front());
    }
    auto prev = chunk(k - 1, limit, len);
    if (!wait(prev, 1e300, ask)) return std::nullopt;
    std::lock_guard g(lock_);
    if (!prev->frames.empty()) return prev->frames.back();
    if (!c->frames.empty()) return c->frames.front();
    return std::nullopt;
}

std::optional<VideoFrame> ChunkCache::frameAt(double t, int limit, bool ahead, const Cancelled& cancelled) {
    return find(t, limit, ahead, false, Ask{cancelled});
}

std::optional<VideoFrame> ChunkCache::frameBefore(double t, int limit, bool ahead, const Cancelled& cancelled) {
    return find(t, limit, ahead, true, Ask{cancelled});
}

std::optional<VideoFrame> ChunkCache::exportFrame(double t, int limit, bool before, double patience, const Cancelled& cancelled, Trouble& trouble) {
    trouble = Trouble::none;
    return find(t, limit, true, before, Ask{cancelled, patience, &trouble});
}

void ChunkCache::restart() {
    std::lock_guard g(lock_);
    reader_ = std::make_shared<Reader>();
    std::erase_if(chunks_, [](const auto& kv) { return !kv.second->done || kv.second->failed; });
}

void ChunkCache::prepare(double t, int limit, bool before) {
    const double len = chunkLength(limit);
    {
        std::lock_guard g(lock_);
        keep_ = 4;
    }
    chunk(std::max(0, int(std::floor((before ? t - slack_ : t + slack_) / len))), limit, len);
}

} // namespace er
