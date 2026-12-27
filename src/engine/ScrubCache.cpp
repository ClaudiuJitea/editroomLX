#include "ScrubCache.h"
#include "audio/Waveform.h"
#include "media/Decoder.h"
#include "media/PlaybackGate.h"
#include "media/Stills.h"
#include "rendering/CpuRenderer.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QStandardPaths>
#include <QUuid>
#include <cmath>
#include <cstring>

extern "C" {
#include <libswscale/swscale.h>
}

namespace er {

namespace {

/// A decoded frame as Rec.709 RGB at its own orientation, no bigger than `maxSide`: the YUV-to-RGB step only
/// (standard video needs no colour conversion), as Core Image's unmanaged context gives the Mac's. An even number of
/// pixels each way, centred, as the player's canvas is: anything else could shift fine lines by a pixel when the exact
/// frame takes over.
QImage toRGB(const VideoFrame& frame, int side = ScrubCache::maxSide) {
    const int fw = frame.width, fh = frame.height;
    if (fw <= 0 || fh <= 0) return {};
    const double s = std::min(1.0, double(side) / std::max(fw, fh));
    const int w = std::max(2, int(std::round(fw * s / 2)) * 2), h = std::max(2, int(std::round(fh * s / 2)) * 2);
    // Transparent footage comes as RGBA and keeps its transparency.
    if (frame.format == ER_SRC_RGBA8 && frame.bytes()) {
        const QImage px(frame.bytes()->data() + frame.offset[0], fw, fh, frame.stride[0], QImage::Format_RGBA8888_Premultiplied);
        return w == fw && h == fh ? px.copy() : px.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    FrameJob job;
    job.frame.canvasW = job.frame.outW = w;
    job.frame.canvasH = job.frame.outH = h;
    job.frame.layerCount = 1;
    cm::ErSource src{};
    src.format = frame.format; src.width = frame.width; src.height = frame.height;
    src.offset0 = frame.offset[0]; src.offset1 = frame.offset[1]; src.offset2 = frame.offset[2];
    src.stride0 = frame.stride[0]; src.stride1 = frame.stride[1];
    src.matrix = frame.matrix; src.fullRange = frame.fullRange; src.orientation = 1;
    job.sources = {src};
    job.pictures = {frame};
    cm::ErLayer L{};
    L.kind = ER_LAYER_PICTURE;
    L.gradeCube = -1;
    L.colorCube = -1;
    L.keyCube = -1;
    L.adjustCube = -1;
    L.wipe = -1;
    L.scale = 1;
    L.opacity = 1;
    L.fitScale = float(std::min(double(w) / fw, double(h) / fh));
    job.layers = {L};
    const auto px = CpuRenderer::render(job);
    QImage img(w, h, QImage::Format_RGBX8888);
    for (int y = 0; y < h; ++y) std::memcpy(img.scanLine(y), px.data() + size_t(y) * w * 4, size_t(w) * 4);
    return img;
}

} // namespace

QImage ScrubCache::image(const VideoFrame& frame, int side) { return toRGB(frame, side); }

namespace {

/// swscale's converter, kept for the next frame of the same kind (its thread's own).
struct Scaler {
    SwsContext* sws = nullptr;
    ~Scaler() { if (sws) sws_freeContext(sws); }
};

/// The same as `toRGB` on one thread, in a few milliseconds: these are made in the background, and the compositor on
/// the CPU would take every core from the rest of the app for minutes. None for a kind of frame it isn't for.
QImage toRGBQuick(const VideoFrame& frame) {
    AVPixelFormat from;
    switch (frame.format) {
    case ER_SRC_NV12: from = AV_PIX_FMT_NV12; break;
    case ER_SRC_P010: from = AV_PIX_FMT_P010LE; break;
    case ER_SRC_YUV420P: from = AV_PIX_FMT_YUV420P; break;
    case ER_SRC_YUV420P10: from = AV_PIX_FMT_YUV420P10LE; break;
    default: return {};
    }
    const auto* bytes = frame.bytes();
    if (!bytes || frame.width <= 0 || frame.height <= 0) return {};
    const double s = std::min(1.0, double(ScrubCache::maxSide) / std::max(frame.width, frame.height));
    const int w = std::max(2, int(std::round(frame.width * s / 2)) * 2), h = std::max(2, int(std::round(frame.height * s / 2)) * 2);
    thread_local Scaler scaler;
    scaler.sws = sws_getCachedContext(scaler.sws, frame.width, frame.height, from, w, h, AV_PIX_FMT_RGB24,
                                      SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP, nullptr, nullptr, nullptr);
    if (!scaler.sws) return {};
    const int cs = frame.matrix == ER_MATRIX_601 ? SWS_CS_ITU601 : frame.matrix == ER_MATRIX_2020 ? SWS_CS_BT2020 : SWS_CS_ITU709;
    sws_setColorspaceDetails(scaler.sws, sws_getCoefficients(cs), frame.fullRange ? 1 : 0, sws_getCoefficients(SWS_CS_ITU709), 1, 0, 1 << 16, 1 << 16);
    QImage img(w, h, QImage::Format_RGB888);
    const uint8_t* planes[4] = {bytes->data() + frame.offset[0], bytes->data() + frame.offset[1], bytes->data() + frame.offset[2], nullptr};
    const int strides[4] = {frame.stride[0], frame.stride[1], frame.stride[2], 0};
    uint8_t* out[4] = {img.bits(), nullptr, nullptr, nullptr};
    const int outStride[4] = {int(img.bytesPerLine()), 0, 0, 0};
    if (sws_scale(scaler.sws, planes, strides, 0, frame.height, out, outStride) != h) return {};
    return img;
}

QByteArray encode(const VideoFrame& frame) {
    QImage img = toRGBQuick(frame);
    if (img.isNull()) img = toRGB(frame);
    if (img.isNull()) return {};
    QByteArray out;
    QBuffer b(&out);
    b.open(QIODevice::WriteOnly);
    const bool ok = img.hasAlphaChannel() ? img.convertToFormat(QImage::Format_ARGB32).save(&b, "PNG", 80)
                                          : img.convertToFormat(QImage::Format_RGB888).save(&b, "JPEG", 85);
    return ok ? out : QByteArray();
}

} // namespace

/// The last frame starting at or before `time` (backwards: before it).
int ScrubCache::Store::index(double time, bool backwards, double slack) const {
    const double t = time + (backwards ? -slack : slack);
    const auto it = std::upper_bound(times.begin(), times.end(), t);
    return std::max(0, int(it - times.begin()) - 1);
}

ScrubCache::ScrubCache(QObject* parent) : QObject(parent) {
    pool_.setMaxThreadCount(1);
    pool_.setThreadPriority(QThread::LowPriority);
}

ScrubCache::~ScrubCache() {
    {
        std::lock_guard g(lock_);
        queue_.clear();
        stop_ = true;
    }
    pool_.waitForDone();
}

QString ScrubCache::folder() {
    const QString d = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/Editroom/Scrub");
    QDir().mkpath(d);
    return d;
}

void ScrubCache::add(const Uuid& id, const QString& path, double duration) {
    forget(id);
    if (!std::isfinite(duration) || duration <= 0) return;
    const auto p = Probe::file(path);
    std::lock_guard g(lock_);
    sources_[id] = {path, duration, VideoDecoder::slack(p && p->fps > 1 ? p->fps : 30), ++generations_};
}

bool ScrubCache::has(const Uuid& id) const {
    std::lock_guard g(lock_);
    return sources_.count(id) > 0;
}

void ScrubCache::forget(const Uuid& id) {
    std::lock_guard g(lock_);
    sources_.erase(id);
    last_.erase(id);
    std::erase_if(pages_, [&](const auto& kv) { return kv.first.asset == id; });
    std::erase_if(recent_, [&](const Page& p) { return p.asset == id; });
    std::erase_if(queue_, [&](const Page& p) { return p.asset == id; });
    std::erase_if(failed_, [&](const Page& p) { return p.asset == id; });
}

void ScrubCache::request(const Page& page, bool urgent) {
    const auto source = sources_.find(page.asset);
    if (source == sources_.end() || page.number < 0 || page.number * span >= source->second.duration || pages_.count(page) ||
        working_ == page || failed_.count(page)) return;
    const auto at = std::find(queue_.begin(), queue_.end(), page);
    if (urgent) {
        if (at != queue_.end()) queue_.erase(at);
        queue_.push_front(page);
    } else if (at == queue_.end()) {
        queue_.push_back(page);
    }
    // A long drag can't leave minutes of obsolete work ahead of a new request.
    if (queue_.size() > 16) queue_.pop_back();
}

void ScrubCache::prepare(const RenderPlan& plan, double time) {
    std::lock_guard g(lock_);
    queue_.clear();
    for (const auto& L : plan.layers) {
        if (L.kind != PlanLayer::Kind::video || !(L.end > time) || !(L.start < time + 30) || !sources_.count(L.asset)) continue;
        const double a = L.sourceTime(std::max(time, L.start) + PlanLayer::cutTolerance);
        const double b = L.sourceTime(std::min(L.end, time + 30) + PlanLayer::cutTolerance);
        const int first = int(std::max(0.0, a) / span), last = int(std::max(0.0, b) / span), by = first <= last ? 1 : -1;
        for (int n = first, k = 0; k < 9 && (by > 0 ? n <= last : n >= last); n += by, ++k) request({L.asset, n});
    }
    next();
}

void ScrubCache::prioritize(const RenderPlan& plan, double time) {
    std::lock_guard g(lock_);
    const double at = time + PlanLayer::cutTolerance;
    for (const auto& L : plan.layers)
        if (L.kind == PlanLayer::Kind::video && L.start <= at && at < L.end) locate(L.asset, L.sourceTime(at), L.reversed, true);
}

bool ScrubCache::isPreparing() const {
    std::lock_guard g(lock_);
    return working_ || !queue_.empty();
}

std::optional<std::pair<ScrubCache::Page, double>> ScrubCache::locate(const Uuid& id, double time, bool backwards, bool prefetch) {
    const auto source = sources_.find(id);
    if (source == sources_.end() || !std::isfinite(time)) return std::nullopt;
    const double slack = source->second.slack;
    const double t = std::min(std::max(0.0, source->second.duration - 1e-6), std::max(0.0, time + (backwards ? -slack : slack)));
    const Page page{id, int(t / span)};
    if (prefetch && (recent_.empty() || !(recent_.back() == page))) {
        request({id, page.number + 1}, true);
        request({id, page.number - 1}, true);
        request(page, true);
        next();
    }
    return std::make_pair(page, t);
}

std::optional<ScrubCache::Found> ScrubCache::lookup(const Uuid& id, double time, bool backwards, bool prefetch) {
    const auto at = locate(id, time, backwards, prefetch);
    if (!at) return std::nullopt;
    const auto it = pages_.find(at->first);
    if (it == pages_.end() || it->second->times.empty() || it->second->times.front() > at->second) return std::nullopt;
    touch(at->first);
    return Found{at->first, it->second, it->second->index(time, backwards, sources_[id].slack)};
}

std::optional<double> ScrubCache::frameTime(const Uuid& id, double time, bool backwards) {
    std::lock_guard g(lock_);
    const auto f = lookup(id, time, backwards, true);
    return f ? std::optional<double>(f->store->times[size_t(f->index)]) : std::nullopt;
}

std::optional<VideoFrame> ScrubCache::frame(const Uuid& id, double time, bool backwards, bool prefetch) {
    std::optional<Found> f;
    {
        std::lock_guard g(lock_);
        f = lookup(id, time, backwards, prefetch);
        if (!f) return std::nullopt;
        if (auto it = last_.find(id); it != last_.end() && std::get<0>(it->second) == f->page.number && std::get<1>(it->second) == f->index)
            return std::get<2>(it->second);
    }
    const auto [a, b] = f->store->ranges[size_t(f->index)];
    QImage img;
    if (!img.loadFromData(f->store->data + a, int(b - a))) return std::nullopt;
    VideoFrame out = Stills::toFrame(img.convertToFormat(img.hasAlphaChannel() ? QImage::Format_RGBA8888_Premultiplied : QImage::Format_RGBA8888));
    out.time = f->store->times[size_t(f->index)];
    std::lock_guard g(lock_);
    if (sources_.count(id)) last_[id] = {f->page.number, f->index, out};
    return out;
}

void ScrubCache::touch(const Page& page) {
    if (!recent_.empty() && recent_.back() == page) return;
    std::erase(recent_, page);
    recent_.push_back(page);
    if (recent_.size() > 32) {
        pages_.erase(recent_.front());
        recent_.pop_front();
    }
}

void ScrubCache::next() {
    if (working_ || queue_.empty() || stop_) return;
    const Page page = queue_.front();
    queue_.pop_front();
    const Source source = sources_[page.asset];
    working_ = page;
    pool_.start([this, page, source] {
        PlaybackGate::waitUntilIdle(stop_);
        finished(page, source.generation, stop_ ? nullptr : build(source, page.number));
    });
}

void ScrubCache::finished(const Page& page, uint64_t generation, const std::shared_ptr<Store>& store) {
    bool ready = false;
    {
        std::lock_guard g(lock_);
        working_.reset();
        if (stop_) return;
        // (Not if the file has changed since: its frames are asked for again from the new one.)
        if (const auto it = sources_.find(page.asset); it != sources_.end() && it->second.generation == generation) {
            if (store) {
                pages_[page] = store;
                touch(page);
                ready = true;
            } else {
                failed_.insert(page);
            }
        }
        if (queue_.empty()) decoder_.reset();
        next();
    }
    if (ready) emit made(page.asset);
}

void ScrubCache::waitForDone() {
    while (isPreparing()) {
        pool_.waitForDone(10);
        QCoreApplication::processEvents();
    }
}

/// Reads four seconds of the file, keeping every picture with its time. The index follows the frames because how many
/// there are isn't known until they've been read.
std::shared_ptr<ScrubCache::Store> ScrubCache::build(const Source& source, int page) {
    const auto probe = Probe::file(source.path);
    if (!probe) return nullptr;
    const QString file = folder() + u'/' + WaveformReader::cacheName(source.path) + QStringLiteral("-p%1").arg(page) +
                         (probe->hasAlpha ? QStringLiteral(".scrubPTSalphalx") : QStringLiteral(".scrubPTSlx"));
    if (auto saved = load(file)) return saved;
    if (!decoder_ || decoding_ != source.generation) {
        decoder_ = VideoDecoder::open(source.path, VideoDecoder::Accel::software);
        decoding_ = source.generation;
    }
    if (!decoder_) return nullptr;
    const double start = page * span, end = std::min(start + span, source.duration);
    decoder_->seek(start);
    const QString partial = file + u'.' + QUuid::createUuid().toString(QUuid::Id128) + QStringLiteral(".part");
    QFile out(partial);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return nullptr;
    QByteArray index;
    quint64 offset = 0;
    bool good = true;
    auto put = [&](const VideoFrame& f) {
        // Playback has the processor to itself.
        if (PlaybackGate::isPlaying()) PlaybackGate::waitUntilIdle(stop_);
        const QByteArray encoded = stop_ ? QByteArray() : encode(f);
        offset += quint64(encoded.size());
        good = !encoded.isEmpty() && offset <= 512'000'000 && out.write(encoded) == encoded.size();
        const double t = f.time;
        index.append(reinterpret_cast<const char*>(&t), 8);
        index.append(reinterpret_cast<const char*>(&offset), 8);
    };
    std::optional<VideoFrame> before;
    double last = -1e300;
    while (good) {
        auto f = decoder_->next();
        if (!f || f->time >= end - 1e-6) break;
        if (stop_) good = false;
        if (f->time < last) continue;
        last = f->time;
        if (f->time < start - 1e-6) { before = std::move(f); continue; }
        // The picture already showing as the page starts.
        if (index.isEmpty() && before && f->time > start + 1e-6) put(*before);
        if (good) put(*f);
    }
    if (good && index.isEmpty() && before) put(*before);
    if (good && !index.isEmpty()) {
        const quint64 count = quint64(index.size() / 16);
        index.append(reinterpret_cast<const char*>(&count), 8);
        good = out.write(index) == index.size() && out.flush();
    } else {
        good = false;
    }
    out.close();
    if (good) {
        QFile::remove(file);
        good = QFile::rename(partial, file);
    }
    if (!good) { QFile::remove(partial); return nullptr; }
    auto saved = load(file);
    trim();
    return saved;
}

/// Keeps the folder under 6 GB: the files used longest ago go first (they're made again if needed).
void ScrubCache::trim() {
    struct F { QString path; QDateTime used; qint64 size; };
    std::vector<F> files;
    qint64 total = 0;
    // (Frames at a fixed rate, from before 1.7, aren't read any more; they go as the rest do.)
    for (const QFileInfo& fi : QDir(folder()).entryInfoList({QStringLiteral("*.scrub709lx"), QStringLiteral("*.scrubPTSlx"), QStringLiteral("*.scrubPTSalphalx")}, QDir::Files)) {
        files.push_back({fi.absoluteFilePath(), std::max(fi.lastRead(), fi.lastModified()), fi.size()});
        total += fi.size();
    }
    std::sort(files.begin(), files.end(), [](const F& a, const F& b) { return a.used < b.used; });
    for (const auto& f : files) {
        if (total <= 6'000'000'000LL) break;
        QFile::remove(f.path);
        total -= f.size;
    }
}

/// A saved page, mapped rather than read, with its frames' places and times.
std::shared_ptr<ScrubCache::Store> ScrubCache::load(const QString& path) {
    auto file = std::make_shared<QFile>(path);
    if (!file->open(QIODevice::ReadOnly) || file->size() <= 8) return nullptr;
    const qint64 size = file->size();
    const uchar* data = file->map(0, size);
    if (!data) return nullptr;
    auto word = [&](qint64 at) { quint64 v; std::memcpy(&v, data + at, 8); return v; };
    const quint64 count = word(size - 8);
    if (count == 0 || count > quint64((size - 8) / 16)) return nullptr;
    const qint64 table = size - 8 - qint64(count) * 16;
    auto s = std::make_shared<Store>();
    s->file = file;
    s->data = data;
    qint64 start = 0;
    for (qint64 at = table; at < size - 8; at += 16) {
        double time;
        std::memcpy(&time, data + at, 8);
        const quint64 end = word(at + 8);
        if (!std::isfinite(time) || (!s->times.empty() && time < s->times.back()) || end <= quint64(start) || end > quint64(table)) return nullptr;
        s->times.push_back(time);
        s->ranges.emplace_back(start, qint64(end));
        start = qint64(end);
    }
    return start == table ? s : nullptr;
}

} // namespace er
